#include "hardware.hpp"
#include <powrprof.h>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <set>

namespace revolite {

namespace {

// Windows Power GUIDs
// SUB_PROCESSOR: 54533251-82be-4824-96c1-47b60b740d00
const GUID kGuidSubProcessor = { 0x54533251, 0x82be, 0x4824, { 0x96, 0xc1, 0x47, 0xb6, 0x0b, 0x74, 0x0d, 0x00 } };
// PROCFREQMAX: 75b0ae3f-bce0-45a7-8c89-c9611c25e100
const GUID kGuidProcFreqMax  = { 0x75b0ae3f, 0xbce0, 0x45a7, { 0x8c, 0x89, 0xc9, 0x61, 0x1c, 0x25, 0xe1, 0x00 } };
// PERFBOOSTMODE: be337238-0d82-4146-a960-4f3749d470c7
const GUID kGuidPerfBoost    = { 0xbe337238, 0x0d82, 0x4146, { 0xa9, 0x60, 0x4f, 0x37, 0x49, 0xd4, 0x70, 0xc7 } };
// PERFEPP: 36687f9e-e3a5-4dbf-b1dc-15eb381c6863
const GUID kGuidPerfEpp      = { 0x36687f9e, 0xe3a5, 0x4dbf, { 0xb1, 0xdc, 0x15, 0xeb, 0x38, 0x1c, 0x68, 0x63 } };

uint64_t FileTimeToU64(const FILETIME& ft) noexcept {
    return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

struct PdhFmtCounterValue {
    DWORD  CStatus;
    double doubleValue;
};
constexpr DWORD kPdhFmtDouble = 0x00000200u;

bool FindInternalLaptopDisplay(std::wstring& outDeviceName, DEVMODEW& outCurMode, std::set<int>& outRates) noexcept {
    outDeviceName.clear();
    outRates.clear();

    std::wstring fallbackDev;
    DEVMODEW fallbackDm = {};
    std::set<int> fallbackRates;

    for (DWORD idx = 0; idx < 8; ++idx) {
        DISPLAY_DEVICEW dd = {};
        dd.cb = sizeof(dd);
        if (!EnumDisplayDevicesW(nullptr, idx, &dd, 0)) break;
        if ((dd.StateFlags & DISPLAY_DEVICE_ACTIVE) == 0) continue;

        DEVMODEW cur = {};
        cur.dmSize = sizeof(cur);
        if (!EnumDisplaySettingsExW(dd.DeviceName, ENUM_CURRENT_SETTINGS, &cur, 0)) continue;

        std::set<int> rates;
        for (DWORD m = 0; ; ++m) {
            DEVMODEW dm = {};
            dm.dmSize = sizeof(dm);
            if (!EnumDisplaySettingsExW(dd.DeviceName, m, &dm, 0)) break;
            if (dm.dmPelsWidth == cur.dmPelsWidth &&
                dm.dmPelsHeight == cur.dmPelsHeight &&
                dm.dmBitsPerPel == cur.dmBitsPerPel &&
                dm.dmDisplayFrequency >= 30) {
                rates.insert(static_cast<int>(dm.dmDisplayFrequency));
            }
        }

        DISPLAY_DEVICEW mon = {};
        mon.cb = sizeof(mon);
        EnumDisplayDevicesW(dd.DeviceName, 0, &mon, 0);
        std::wstring monId = mon.DeviceID;

        // Prefer BOE internal eDP panel or panel advertising both 40Hz & 165Hz
        bool isInternalPanel = (monId.find(L"BOE") != std::wstring::npos) ||
                               (rates.count(40) > 0 && rates.count(165) > 0);
        if (isInternalPanel) {
            outDeviceName = dd.DeviceName;
            outCurMode    = cur;
            outRates      = rates;
            return true;
        }
        if (fallbackDev.empty() && (dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE)) {
            fallbackDev   = dd.DeviceName;
            fallbackDm    = cur;
            fallbackRates = rates;
        }
    }

    if (!fallbackDev.empty()) {
        outDeviceName = fallbackDev;
        outCurMode    = fallbackDm;
        outRates      = fallbackRates;
        return true;
    }
    return false;
}

} // namespace

// ============================================================================
// 3. CpuSystemMonitor Implementation (Zero Ring-0 Driver, On-Demand PDH)
// ============================================================================
CpuSystemMonitor::~CpuSystemMonitor() {
    Close();
}

bool CpuSystemMonitor::Open() {
    if (open_) return true;

    FILETIME ftIdle = {}, ftKern = {}, ftUser = {};
    if (GetSystemTimes(&ftIdle, &ftKern, &ftUser)) {
        prevIdle_   = FileTimeToU64(ftIdle);
        prevKernel_ = FileTimeToU64(ftKern);
        prevUser_   = FileTimeToU64(ftUser);
    }

    hPdh_ = LoadLibraryW(L"pdh.dll");
    if (hPdh_) {
        fnPdhOpenQuery_  = reinterpret_cast<void*>(GetProcAddress(hPdh_, "PdhOpenQueryW"));
        fnPdhAddEngCtr_  = reinterpret_cast<void*>(GetProcAddress(hPdh_, "PdhAddEnglishCounterW"));
        fnPdhCollect_    = reinterpret_cast<void*>(GetProcAddress(hPdh_, "PdhCollectQueryData"));
        fnPdhGetFmtVal_  = reinterpret_cast<void*>(GetProcAddress(hPdh_, "PdhGetFormattedCounterValue"));
        fnPdhCloseQuery_ = reinterpret_cast<void*>(GetProcAddress(hPdh_, "PdhCloseQuery"));

        if (fnPdhOpenQuery_ && fnPdhAddEngCtr_ && fnPdhCollect_) {
            using OpenFn = LONG (WINAPI*)(LPCWSTR, DWORD_PTR, void**);
            using AddFn  = LONG (WINAPI*)(void*, LPCWSTR, DWORD_PTR, void**);
            using ColFn  = LONG (WINAPI*)(void*);
            if (reinterpret_cast<OpenFn>(fnPdhOpenQuery_)(nullptr, 0, &hQuery_) == ERROR_SUCCESS && hQuery_) {
                reinterpret_cast<AddFn>(fnPdhAddEngCtr_)(hQuery_, L"\\Processor Information(_Total)\\% Processor Performance", 0, &hCtrPerfPct_);
                reinterpret_cast<AddFn>(fnPdhAddEngCtr_)(hQuery_, L"\\Energy Meter(RAPL_Package0_PKG)\\Power", 0, &hCtrRaplMw_);
                reinterpret_cast<ColFn>(fnPdhCollect_)(hQuery_);
            }
        }
    }
    open_ = true;
    return true;
}

void CpuSystemMonitor::Close() noexcept {
    if (hQuery_ && fnPdhCloseQuery_) {
        using CloseFn = LONG (WINAPI*)(void*);
        reinterpret_cast<CloseFn>(fnPdhCloseQuery_)(hQuery_);
    }
    hQuery_ = hCtrPerfPct_ = hCtrRaplMw_ = nullptr;
    fnPdhOpenQuery_ = fnPdhAddEngCtr_ = fnPdhCollect_ = fnPdhGetFmtVal_ = fnPdhCloseQuery_ = nullptr;
    if (hPdh_) {
        FreeLibrary(hPdh_);
        hPdh_ = nullptr;
    }
    open_ = false;
}

void CpuSystemMonitor::Sample(LiveTelemetry& out) noexcept {
    if (!open_) Open();

    // 1. Memory usage
    MEMORYSTATUSEX ms = {};
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms)) {
        out.ramTotalGb  = ms.ullTotalPhys / (1024.0 * 1024.0 * 1024.0);
        out.ramUsedGb   = (ms.ullTotalPhys - ms.ullAvailPhys) / (1024.0 * 1024.0 * 1024.0);
        out.ramUsagePct = static_cast<int>(ms.dwMemoryLoad);
    }

    // 2. CPU Total Utilization % via GetSystemTimes delta
    FILETIME ftIdle = {}, ftKern = {}, ftUser = {};
    if (GetSystemTimes(&ftIdle, &ftKern, &ftUser)) {
        uint64_t idle = FileTimeToU64(ftIdle);
        uint64_t kern = FileTimeToU64(ftKern);
        uint64_t user = FileTimeToU64(ftUser);
        uint64_t dIdle = idle - prevIdle_;
        uint64_t dTot  = (kern - prevKernel_) + (user - prevUser_);
        prevIdle_   = idle;
        prevKernel_ = kern;
        prevUser_   = user;
        if (dTot > 0 && dTot >= dIdle) {
            out.cpuUsagePct = std::clamp(static_cast<int>(((dTot - dIdle) * 100ull) / dTot), 0, 100);
        }
    }

    // 3. True APERF/MPERF Boost Clock MHz & Intel RAPL Package Power W
    if (hQuery_ && fnPdhCollect_ && fnPdhGetFmtVal_) {
        using ColFn = LONG (WINAPI*)(void*);
        using GetFn = LONG (WINAPI*)(void*, DWORD, LPDWORD, PdhFmtCounterValue*);
        if (reinterpret_cast<ColFn>(fnPdhCollect_)(hQuery_) == ERROR_SUCCESS) {
            if (hCtrPerfPct_) {
                PdhFmtCounterValue val = {};
                if (reinterpret_cast<GetFn>(fnPdhGetFmtVal_)(hCtrPerfPct_, kPdhFmtDouble, nullptr, &val) == ERROR_SUCCESS &&
                    val.doubleValue > 1.0) {
                    out.cpuFreqMhz = static_cast<int>(std::lround(kNominalCpuBaseMhz * (val.doubleValue / 100.0)));
                }
            }
            if (hCtrRaplMw_) {
                PdhFmtCounterValue val = {};
                if (reinterpret_cast<GetFn>(fnPdhGetFmtVal_)(hCtrRaplMw_, kPdhFmtDouble, nullptr, &val) == ERROR_SUCCESS &&
                    val.doubleValue >= 0.0) {
                    out.cpuPkgPowerW = val.doubleValue / 1000.0;
                }
            }
        }
    }
    if (out.cpuFreqMhz <= 0) out.cpuFreqMhz = kNominalCpuBaseMhz;
}

// ============================================================================
// 4. WindowsPpmController Implementation (powrprof.dll Native)
// ============================================================================
bool WindowsPpmController::ReadCurrentPolicy(LiveTelemetry& out) noexcept {
    GUID* pActive = nullptr;
    if (PowerGetActiveScheme(nullptr, &pActive) != ERROR_SUCCESS || !pActive) {
        out.ppmReadable = false;
        return false;
    }

    DWORD maxMhz = 0, boost = 2, epp = 0;
    if (out.acOnline) {
        PowerReadACValueIndex(nullptr, pActive, &kGuidSubProcessor, &kGuidProcFreqMax, &maxMhz);
        PowerReadACValueIndex(nullptr, pActive, &kGuidSubProcessor, &kGuidPerfBoost,   &boost);
        PowerReadACValueIndex(nullptr, pActive, &kGuidSubProcessor, &kGuidPerfEpp,     &epp);
    } else {
        PowerReadDCValueIndex(nullptr, pActive, &kGuidSubProcessor, &kGuidProcFreqMax, &maxMhz);
        PowerReadDCValueIndex(nullptr, pActive, &kGuidSubProcessor, &kGuidPerfBoost,   &boost);
        PowerReadDCValueIndex(nullptr, pActive, &kGuidSubProcessor, &kGuidPerfEpp,     &epp);
    }
    LocalFree(pActive);

    out.ppmReadable   = true;
    out.ppmMaxFreqMhz = static_cast<int>(maxMhz);
    out.ppmBoostMode  = static_cast<int>(boost);
    out.ppmEppPercent = std::clamp(static_cast<int>(epp), 0, 100);
    return true;
}

bool WindowsPpmController::ApplyPolicy(int maxFreqMhz, int boostMode, int eppPercent, std::wstring& logMsg) {
    GUID* pActive = nullptr;
    if (PowerGetActiveScheme(nullptr, &pActive) != ERROR_SUCCESS || !pActive) {
        logMsg = L"读取当前 Windows 电源计划失败";
        return false;
    }

    const DWORD freqVal  = (maxFreqMhz <= 0) ? 0u : static_cast<DWORD>(std::clamp(maxFreqMhz, limits::kCpuMaxFreqMin, limits::kCpuMaxFreqMax));
    const DWORD boostVal = static_cast<DWORD>(std::clamp(boostMode, limits::kCpuBoostModeMin, limits::kCpuBoostModeMax));
    const DWORD eppVal   = static_cast<DWORD>(std::clamp(eppPercent, limits::kCpuEppMin, limits::kCpuEppMax));

    // Apply to both AC and DC of the active scheme so behavior is consistent
    PowerWriteACValueIndex(nullptr, pActive, &kGuidSubProcessor, &kGuidProcFreqMax, freqVal);
    PowerWriteDCValueIndex(nullptr, pActive, &kGuidSubProcessor, &kGuidProcFreqMax, freqVal);
    PowerWriteACValueIndex(nullptr, pActive, &kGuidSubProcessor, &kGuidPerfBoost,   boostVal);
    PowerWriteDCValueIndex(nullptr, pActive, &kGuidSubProcessor, &kGuidPerfBoost,   boostVal);
    PowerWriteACValueIndex(nullptr, pActive, &kGuidSubProcessor, &kGuidPerfEpp,     eppVal);
    PowerWriteDCValueIndex(nullptr, pActive, &kGuidSubProcessor, &kGuidPerfEpp,     eppVal);

    DWORD st = PowerSetActiveScheme(nullptr, pActive);
    LocalFree(pActive);
    if (st != ERROR_SUCCESS) {
        logMsg = L"激活处理器电源策略失败";
        return false;
    }

    wchar_t buf[160];
    if (freqVal == 0) swprintf(buf, 160, L"PPM: 不限频 / 睿频=%lu / EPP=%lu%%", boostVal, eppVal);
    else swprintf(buf, 160, L"PPM: 限频%luMHz / 睿频=%lu / EPP=%lu%%", freqVal, boostVal, eppVal);
    logMsg = buf;
    return true;
}

// ============================================================================
// 5. DisplayRefreshController Implementation (165Hz <-> 40Hz)
// ============================================================================
void DisplayRefreshController::ReadInternalPanelState(LiveTelemetry& out) noexcept {
    std::wstring dev;
    DEVMODEW cur = {};
    std::set<int> rates;
    if (FindInternalLaptopDisplay(dev, cur, rates)) {
        out.internalDisplayHz = static_cast<int>(cur.dmDisplayFrequency);
        out.supports40Hz      = rates.count(40) > 0;
        out.supports165Hz     = rates.count(165) > 0;
    }
}

bool DisplayRefreshController::SetInternalRefreshRate(int targetHz, bool persistRegistry, std::wstring& logMsg) noexcept {
    std::wstring dev;
    DEVMODEW cur = {};
    std::set<int> rates;
    if (!FindInternalLaptopDisplay(dev, cur, rates)) {
        logMsg = L"未找到可用内屏显示设备";
        return false;
    }
    if (rates.count(targetHz) == 0) {
        wchar_t b[128];
        swprintf(b, 128, L"当前内屏不支持 %d Hz 刷新率", targetHz);
        logMsg = b;
        return false;
    }
    if (static_cast<int>(cur.dmDisplayFrequency) == targetHz) {
        wchar_t b[96];
        swprintf(b, 96, L"内屏当前已处于 %d Hz", targetHz);
        logMsg = b;
        return true;
    }

    cur.dmDisplayFrequency = static_cast<DWORD>(targetHz);
    cur.dmFields           = DM_DISPLAYFREQUENCY;
    DWORD flags = persistRegistry ? CDS_UPDATEREGISTRY : 0u;
    LONG res = ChangeDisplaySettingsExW(dev.c_str(), &cur, nullptr, flags, nullptr);
    if (res != DISP_CHANGE_SUCCESSFUL) {
        wchar_t b[128];
        swprintf(b, 128, L"切换内屏刷新率失败 (代码=%ld)", res);
        logMsg = b;
        return false;
    }

    wchar_t b[96];
    swprintf(b, 96, L"已将笔记本内屏切换至 %d Hz", targetHz);
    logMsg = b;
    return true;
}

} // namespace revolite
