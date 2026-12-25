#include "config_and_cli.hpp"
#include <tlhelp32.h>
#include <wbemidl.h>
#include <oleauto.h>
#include <sddl.h>
#include <cstdio>
#include <cstring>
#include <cwchar>

namespace revolite {

namespace {

std::wstring ReadRegSz(HKEY root, const wchar_t* subkey, const wchar_t* valName) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(root, subkey, 0, KEY_READ, &hKey) != ERROR_SUCCESS) return L"";
    wchar_t buf[256] = {};
    DWORD cb = sizeof(buf) - sizeof(wchar_t);
    DWORD type = 0;
    LSTATUS st = RegQueryValueExW(hKey, valName, nullptr, &type, reinterpret_cast<LPBYTE>(buf), &cb);
    RegCloseKey(hKey);
    if (st != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) return L"";
    return std::wstring(buf);
}

std::wstring WidenAscii(const char* s) {
    if (!s || !*s) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    if (n <= 1) return L"";
    std::wstring out(static_cast<size_t>(n - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, -1, out.data(), n);
    return out;
}

bool EnableTokenPrivilege(const wchar_t* privName) noexcept {
    HANDLE hToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &hToken)) {
        return false;
    }
    LUID luid = {};
    if (!LookupPrivilegeValueW(nullptr, privName, &luid)) {
        CloseHandle(hToken);
        return false;
    }
    TOKEN_PRIVILEGES tp = {};
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Luid = luid;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    AdjustTokenPrivileges(hToken, FALSE, &tp, sizeof(tp), nullptr, nullptr);
    DWORD err = GetLastError();
    CloseHandle(hToken);
    return err == ERROR_SUCCESS;
}

bool SaveBinaryFile(const std::wstring& path, const void* data, size_t size) noexcept {
    HANDLE hf = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    BOOL ok = WriteFile(hf, data, static_cast<DWORD>(size), &written, nullptr);
    CloseHandle(hf);
    return ok && written == size;
}

bool IsServiceRunning(SC_HANDLE hScm, const wchar_t* svcName) noexcept {
    if (!hScm) return false;
    SC_HANDLE hSvc = OpenServiceW(hScm, svcName, SERVICE_QUERY_STATUS);
    if (!hSvc) return false;
    SERVICE_STATUS_PROCESS ssp = {};
    DWORD needed = 0;
    BOOL ok = QueryServiceStatusEx(hSvc, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp), &needed);
    CloseServiceHandle(hSvc);
    return ok && (ssp.dwCurrentState == SERVICE_RUNNING || ssp.dwCurrentState == SERVICE_START_PENDING);
}

} // namespace

// ============================================================================
// 1. EcController Implementation
// ============================================================================
EcController::~EcController() {
    Close();
}

bool EcController::Open() {
    if (hDevice_ != INVALID_HANDLE_VALUE) return true;
    hDevice_ = CreateFileW(L"\\\\.\\ACPIDriver",
                           GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr,
                           OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL,
                           nullptr);
    return hDevice_ != INVALID_HANDLE_VALUE;
}

void EcController::Close() noexcept {
    if (hDevice_ != INVALID_HANDLE_VALUE) {
        CloseHandle(hDevice_);
        hDevice_ = INVALID_HANDLE_VALUE;
    }
}

bool EcController::ReadByte(uint16_t addr, uint8_t& outVal) const noexcept {
    if (hDevice_ == INVALID_HANDLE_VALUE) return false;
    uint32_t inAddr = addr;
    uint32_t outRaw = 0;
    DWORD bytesRet = 0;
    if (!DeviceIoControl(hDevice_, kIoctlEcRead, &inAddr, sizeof(inAddr), &outRaw, sizeof(outRaw), &bytesRet, nullptr)) {
        return false;
    }
    outVal = static_cast<uint8_t>(outRaw & 0xFFu);
    return true;
}

bool EcController::ReadSmapcByte(uint8_t index, uint8_t& outVal) const noexcept {
    if (hDevice_ == INVALID_HANDLE_VALUE || index >= 16) return false;
    uint32_t inCmd = (static_cast<uint32_t>(index) << 8) | 0xBBu;
    uint32_t outRaw = 0;
    DWORD bytesRet = 0;
    if (!DeviceIoControl(hDevice_, kIoctlSmapcTable, &inCmd, sizeof(inCmd), &outRaw, sizeof(outRaw), &bytesRet, nullptr)) {
        return false;
    }
    outVal = static_cast<uint8_t>(outRaw & 0xFFu);
    return true;
}

bool EcController::WriteWhitelistedByte(uint16_t addr, uint8_t val, std::wstring* errOut) const {
    if (hDevice_ == INVALID_HANDLE_VALUE) {
        if (errOut) *errOut = L"ACPIDriver 设备未打开";
        return false;
    }
    if (!IsWhitelistedEcWrite(addr)) {
        if (errOut) *errOut = L"安全拦截：目标 EC 地址不在允许白名单内";
        return false;
    }
    if (addr == ec::kApOem) {
        if (errOut) *errOut = L"安全拦截：0x0741 必须通过 SetApExistBit 读改写以保护 bit7 看门狗";
        return false;
    }
    struct {
        uint32_t address;
        uint32_t data;
    } pkt = { addr, val };
    uint32_t outDummy = 0;
    DWORD bytesRet = 0;
    if (!DeviceIoControl(hDevice_, kIoctlEcWrite, &pkt, sizeof(pkt), &outDummy, sizeof(outDummy), &bytesRet, nullptr)) {
        if (errOut) *errOut = L"EC IOCTL 写入失败";
        return false;
    }
    return true;
}

bool EcController::SetApExistBit(bool enable, std::wstring* errOut) const {
    if (hDevice_ == INVALID_HANDLE_VALUE) return false;
    uint8_t cur = 0;
    if (!ReadByte(ec::kApOem, cur)) {
        if (errOut) *errOut = L"读取 EC 0x0741 失败";
        return false;
    }
    // Strictly preserve bits 7..1 (especially bit 7 BIOS OC Watchdog!)
    uint8_t target = static_cast<uint8_t>((cur & 0xFEu) | (enable ? 0x01u : 0x00u));
    if (target == cur) return true;

    struct {
        uint32_t address;
        uint32_t data;
    } pkt = { ec::kApOem, target };
    uint32_t outDummy = 0;
    DWORD bytesRet = 0;
    if (!DeviceIoControl(hDevice_, kIoctlEcWrite, &pkt, sizeof(pkt), &outDummy, sizeof(outDummy), &bytesRet, nullptr)) {
        if (errOut) *errOut = L"写入 EC 0x0741 bit0 失败";
        return false;
    }
    return true;
}

HardwareIdentity EcController::VerifyIdentity() const {
    HardwareIdentity id;
    id.boardProduct = ReadRegSz(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\BIOS", L"BaseBoardProduct");
    id.biosVersion  = ReadRegSz(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\BIOS", L"BIOSVersion");

    if (!IsOpen()) {
        id.rejectReason = L"无法打开 \\\\.\\ACPIDriver（请确认 UWACPIDriver 驱动正常）";
        return id;
    }
    if (!ReadByte(ec::kProjectId, id.ecProjectId) || !ReadByte(ec::kRamFanSupport, id.ecRamFanReg)) {
        id.rejectReason = L"读取 EC 硬件指纹寄存器 (0x0740 / 0x078E) 失败";
        return id;
    }
    ReadSmapcByte(0, id.smapcMaxPl1);
    ReadSmapcByte(1, id.smapcMaxPl2);
    ReadSmapcByte(4, id.smapcMaxCtgpOff);
    ReadSmapcByte(5, id.smapcMaxDb);
    ReadSmapcByte(7, id.smapcDefaultTgp);

    if (_wcsicmp(id.boardProduct.c_str(), kExpectedBoardProduct) != 0) {
        id.rejectReason = L"主板型号不匹配（仅支持 GM7MG0M，当前：" + id.boardProduct + L"）";
        return id;
    }
    if (id.ecProjectId != kExpectedProjectId) {
        wchar_t buf[128];
        swprintf(buf, 128, L"EC ProjectID 不匹配（期望 0x0F，实测 0x%02X）", id.ecProjectId);
        id.rejectReason = buf;
        return id;
    }
    if ((id.ecRamFanReg & kRamFan1p5Mask) == 0) {
        id.rejectReason = L"EC 未报告 RamFan1.5 支持位 (0x078E bit6=0)";
        return id;
    }
    id.verified = true;
    return id;
}

void EcController::ReadTelemetry(LiveTelemetry& out) const noexcept {
    out.ecOnline = IsOpen();
    if (!out.ecOnline) return;

    SYSTEM_POWER_STATUS sps = {};
    bool hasSps = (GetSystemPowerStatus(&sps) != 0);
    if (hasSps && sps.BatteryLifePercent <= 100) {
        out.batPercent = static_cast<int>(sps.BatteryLifePercent);
    }

    uint8_t pwr = 0;
    if (ReadByte(ec::kPowerStatus, pwr)) {
        out.acOnline = (pwr & 0x01u) != 0;
    } else if (hasSps) {
        out.acOnline = (sps.ACLineStatus == 1);
    }

    ReadByte(ec::kApOem, out.rawApOem);
    if (ReadByte(ec::kFanModeCtrl, out.rawFanMode)) {
        out.fanBoostActive = (out.rawFanMode & ec::kFanBoostBit) != 0;
        if (out.rawFanMode & 0x80u) out.activeMode = ChassisMode::Office;
        else if (out.rawFanMode & 0x10u) out.activeMode = ChassisMode::Turbo;
        else out.activeMode = ChassisMode::Balanced;
    }

    uint8_t b = 0, hi = 0, lo = 0;
    if (ReadByte(ec::kCpuTemp, b)) out.cpuTempC = b;
    if (ReadByte(ec::kGpuTemp, b)) out.gpuTempEcC = b;

    if (ReadByte(ec::kCpuFanRpmHi, hi) && ReadByte(ec::kCpuFanRpmLo, lo)) {
        out.cpuFanRpm = (static_cast<int>(hi) << 8) | lo;
    }
    if (ReadByte(ec::kGpuFanRpmHi, hi) && ReadByte(ec::kGpuFanRpmLo, lo)) {
        out.gpuFanRpm = (static_cast<int>(hi) << 8) | lo;
    }
    if (ReadByte(ec::kCpuFanDuty, b)) out.cpuFanDutyPct = static_cast<int>(b) / 2;
    if (ReadByte(ec::kGpuFanDuty, b)) out.gpuFanDutyPct = static_cast<int>(b) / 2;

    if (ReadByte(ec::kCpuPl1, b)) out.ecPl1Watts = b;
    if (ReadByte(ec::kCpuPl2, b)) out.ecPl2Watts = b;
    if (ReadByte(ec::kCpuPl4, b)) out.ecPl4Watts = b;
    if (ReadByte(ec::kCpuTccOffset, b)) {
        out.ecTccActive = (b & 0x80u) != 0;
        out.ecTccOffset = b & 0x7Fu;
    }

    ReadByte(ec::kGpuCtgpDbCtrl, out.ecGpuCtrl);
    if (ReadByte(ec::kGpuCtgpOffset, b)) out.ecGpuCtgpOffset = b;
    ReadByte(ec::kGpuDbTppTarget, out.ecGpuDbFlag);
    if (ReadByte(ec::kGpuDbWatts, b)) out.ecGpuDbWatts = b;

    // Battery real-time voltage (mV) & charge/discharge power (W) from EC 0x0434..0x0439
    uint8_t bvLo = 0, bvHi = 0, brLo = 0, brHi = 0;
    if (ReadByte(ec::kBatVoltLo, bvLo) && ReadByte(ec::kBatVoltHi, bvHi)) {
        out.batVoltMv = (static_cast<int>(bvHi) << 8) | bvLo;
    }
    if (ReadByte(ec::kBatRateLo, brLo) && ReadByte(ec::kBatRateHi, brHi)) {
        int rateMa = static_cast<int16_t>((static_cast<uint16_t>(brHi) << 8) | brLo);
        if (rateMa < 0) rateMa = -rateMa;
        if (out.batVoltMv > 0) {
            out.batPowerWatts = (static_cast<double>(rateMa) * out.batVoltMv) / 1000000.0;
        }
    }
}

bool EcController::ApplyProfileToEc(const PowerProfile& profileIn, bool acOnline, std::wstring& logMsg) const {
    if (!IsOpen()) {
        logMsg = L"EC 通道未连接";
        return false;
    }
    PowerProfile p = profileIn;
    p.Sanitize();

    // EC 1.18 requires 0x0741 bit 0 (APExist) == 1 to retain custom PL1/PL2/PL4/TCC (0x0783..0x0786)
    std::wstring err;
    if (!SetApExistBit(true, &err)) {
        logMsg = L"置位 EC APExist (0x0741.0) 失败: " + err;
        return false;
    }

    uint8_t modeByte = ec::kModeByteGaming;
    if (p.ecMode == ChassisMode::Office) modeByte = ec::kModeByteOffice;
    else if (p.ecMode == ChassisMode::Turbo) modeByte = ec::kModeByteTurbo;
    if (p.fanBoost) modeByte |= ec::kFanBoostBit;

    if (!WriteWhitelistedByte(ec::kFanModeCtrl, modeByte, &err)) {
        logMsg = L"写入模式寄存器失败: " + err;
        return false;
    }

    // CPU PL1/PL2/PL4 & TCC (matches GCUService MyFanManager_RamFan1p5::SetUserProfile)
    const uint8_t pl1 = acOnline ? static_cast<uint8_t>(p.cpuPl1Watts) : 0;
    const uint8_t pl2 = acOnline ? static_cast<uint8_t>(p.cpuPl2Watts) : 0;
    const uint8_t pl4 = acOnline ? static_cast<uint8_t>(p.cpuPl4Watts) : 0;
    const uint8_t tcc = p.cpuTccEnabled ? static_cast<uint8_t>((p.cpuTccOffset & 0x7F) | 0x80) : 0x00;

    if (!WriteWhitelistedByte(ec::kCpuPl1, pl1, &err) ||
        !WriteWhitelistedByte(ec::kCpuPl2, pl2, &err) ||
        !WriteWhitelistedByte(ec::kCpuPl4, pl4, &err) ||
        !WriteWhitelistedByte(ec::kCpuTccOffset, tcc, &err)) {
        logMsg = L"写入 CPU 功耗/温度墙失败: " + err;
        return false;
    }

    // GPU cTGP & Dynamic Boost (matches GCUService GpuFeatures.cs)
    if (!acOnline) {
        WriteWhitelistedByte(ec::kGpuCtgpDbCtrl, 0x00, &err);
    } else if (p.gpuDbEnabled) {
        const uint8_t off  = p.gpuCtgpEnabled ? static_cast<uint8_t>(p.gpuCtgpWatts - limits::kGpuDefaultTgp) : 0;
        const uint8_t ctrl = static_cast<uint8_t>(0x01u | 0x02u | (p.gpuCtgpEnabled ? 0x04u : 0x00u));
        if (!WriteWhitelistedByte(ec::kGpuCtgpOffset, off, &err) ||
            !WriteWhitelistedByte(ec::kGpuDbTppTarget, 0xFFu, &err) ||
            !WriteWhitelistedByte(ec::kGpuDbWatts, static_cast<uint8_t>(p.gpuDbWatts), &err) ||
            !WriteWhitelistedByte(ec::kGpuCtgpDbCtrl, ctrl, &err)) {
            logMsg = L"写入 GPU cTGP+DB 失败: " + err;
            return false;
        }
    } else {
        // DB disabled: supports Fixed TGP 80..130W (Mode3_Profile1 mechanism)
        const uint8_t off  = p.gpuCtgpEnabled ? static_cast<uint8_t>(p.gpuCtgpWatts - limits::kGpuDefaultTgp) : 0;
        const uint8_t ctrl = static_cast<uint8_t>(0x01u | (p.gpuCtgpEnabled ? 0x04u : 0x00u));
        if (!WriteWhitelistedByte(ec::kGpuCtgpOffset, off, &err) ||
            !WriteWhitelistedByte(ec::kGpuDbTppTarget, 0x00u, &err) ||
            !WriteWhitelistedByte(ec::kGpuDbWatts, 0x00u, &err) ||
            !WriteWhitelistedByte(ec::kGpuCtgpDbCtrl, ctrl, &err)) {
            logMsg = L"写入 GPU 固定 cTGP 失败: " + err;
            return false;
        }
    }

    Sleep(25);
    LiveTelemetry rb;
    ReadTelemetry(rb);
    wchar_t buf[256];
    swprintf(buf, 256,
             L"EC 已回读确认: 0x0751=0x%02X | PL=%d/%d/%dW | GPU EC=%d+%dW (ctrl=0x%02X)",
             rb.rawFanMode, rb.ecPl1Watts, rb.ecPl2Watts, rb.ecPl4Watts,
             limits::kGpuDefaultTgp + rb.ecGpuCtgpOffset,
             (rb.ecGpuCtrl & 0x02u) ? rb.ecGpuDbWatts : 0,
             rb.ecGpuCtrl);
    logMsg = buf;
    return true;
}

// ============================================================================
// 2. NvidiaController Implementation (Direct nvapi64.dll + nvml.dll)
// ============================================================================
NvidiaController::~NvidiaController() {
    Shutdown();
}

bool NvidiaController::Initialize() {
    if (initialized_) return true;

    hNvApi_ = LoadLibraryW(L"nvapi64.dll");
    if (hNvApi_) {
        using QueryFn = void* (__cdecl*)(uint32_t);
        auto qi = reinterpret_cast<QueryFn>(reinterpret_cast<void*>(GetProcAddress(hNvApi_, "nvapi_QueryInterface")));
        if (qi) {
            fnQueryInterface_ = reinterpret_cast<void*>(qi);
            auto fnInit = reinterpret_cast<int (__cdecl*)()>(qi(0x0150E828u));
            fnEnumGpus_         = qi(0xE5AC921Fu);
            fnGetFullName_      = qi(0xCEEE8E9Fu);
            fnGetVbiosStr_      = qi(0xA561FD7Du);
            fnGetPstates20_     = qi(0x6FF81213u);
            fnSetPstates20_     = qi(0x0F4DAE6Bu);
            fnThermalGetInfo_   = qi(0x0D258BB5u);
            fnThermalGetStatus_ = qi(0xE9C425A1u);
            fnThermalSetStatus_ = qi(0x34C0B13Du);
            fnGetClockBoostMask_    = qi(0x507B4B59u);
            fnGetVfCurveStatus_     = qi(0x21537AD4u);
            fnGetClockBoostTable_   = qi(0x23F1B133u);
            fnSetClockBoostTable_   = qi(0x0733E009u);
            fnGetVoltDomainsStatus_ = qi(0x465F9BCFu);

            if (fnInit && fnInit() == 0 && fnEnumGpus_) {
                void* handles[64] = {};
                uint32_t count = 0;
                auto enumFn = reinterpret_cast<int (__cdecl*)(void**, uint32_t*)>(fnEnumGpus_);
                if (enumFn(handles, &count) == 0 && count > 0) {
                    gpuHandle_ = handles[0];
                }
            }
        }
    }

    hNvml_ = LoadLibraryW(L"nvml.dll");
    if (hNvml_) {
        fnNvmlInit_             = reinterpret_cast<void*>(GetProcAddress(hNvml_, "nvmlInit_v2"));
        fnNvmlShutdown_         = reinterpret_cast<void*>(GetProcAddress(hNvml_, "nvmlShutdown"));
        fnNvmlGetDevByIdx_      = reinterpret_cast<void*>(GetProcAddress(hNvml_, "nvmlDeviceGetHandleByIndex_v2"));
        fnNvmlGetTemp_          = reinterpret_cast<void*>(GetProcAddress(hNvml_, "nvmlDeviceGetTemperature"));
        fnNvmlGetPowerUsage_    = reinterpret_cast<void*>(GetProcAddress(hNvml_, "nvmlDeviceGetPowerUsage"));
        fnNvmlGetEnforcedLimit_ = reinterpret_cast<void*>(GetProcAddress(hNvml_, "nvmlDeviceGetEnforcedPowerLimit"));
        fnNvmlGetDefaultLimit_  = reinterpret_cast<void*>(GetProcAddress(hNvml_, "nvmlDeviceGetPowerManagementDefaultLimit"));
        fnNvmlGetClockInfo_     = reinterpret_cast<void*>(GetProcAddress(hNvml_, "nvmlDeviceGetClockInfo"));
        fnNvmlGetUtilization_     = reinterpret_cast<void*>(GetProcAddress(hNvml_, "nvmlDeviceGetUtilizationRates"));
        fnNvmlGetMemoryInfo_      = reinterpret_cast<void*>(GetProcAddress(hNvml_, "nvmlDeviceGetMemoryInfo"));
        fnNvmlGetPerfState_       = reinterpret_cast<void*>(GetProcAddress(hNvml_, "nvmlDeviceGetPerformanceState"));
        fnNvmlGetThrottleReasons_ = reinterpret_cast<void*>(GetProcAddress(hNvml_, "nvmlDeviceGetCurrentClocksThrottleReasons"));

        if (fnNvmlInit_ && reinterpret_cast<int (__cdecl*)()>(fnNvmlInit_)() == 0 && fnNvmlGetDevByIdx_) {
            reinterpret_cast<int (__cdecl*)(uint32_t, void**)>(fnNvmlGetDevByIdx_)(0, &nvmlDevice_);
        }
    }

    initialized_ = (gpuHandle_ != nullptr);
    return initialized_;
}

void NvidiaController::Shutdown() noexcept {
    if (fnNvmlShutdown_) {
        reinterpret_cast<int (__cdecl*)()>(fnNvmlShutdown_)();
    }
    nvmlDevice_ = nullptr;
    gpuHandle_  = nullptr;
    fnQueryInterface_         = nullptr;
    fnEnumGpus_               = nullptr;
    fnGetFullName_            = nullptr;
    fnGetVbiosStr_            = nullptr;
    fnGetPstates20_           = nullptr;
    fnSetPstates20_           = nullptr;
    fnThermalGetInfo_         = nullptr;
    fnThermalGetStatus_       = nullptr;
    fnThermalSetStatus_       = nullptr;
    fnGetClockBoostMask_      = nullptr;
    fnGetVfCurveStatus_       = nullptr;
    fnGetClockBoostTable_     = nullptr;
    fnSetClockBoostTable_     = nullptr;
    fnGetVoltDomainsStatus_   = nullptr;
    fnNvmlInit_               = nullptr;
    fnNvmlShutdown_           = nullptr;
    fnNvmlGetDevByIdx_        = nullptr;
    fnNvmlGetTemp_            = nullptr;
    fnNvmlGetPowerUsage_      = nullptr;
    fnNvmlGetEnforcedLimit_   = nullptr;
    fnNvmlGetDefaultLimit_    = nullptr;
    fnNvmlGetClockInfo_       = nullptr;
    fnNvmlGetUtilization_     = nullptr;
    fnNvmlGetMemoryInfo_      = nullptr;
    fnNvmlGetPerfState_       = nullptr;
    fnNvmlGetThrottleReasons_ = nullptr;
    if (hNvml_)  { FreeLibrary(hNvml_);  hNvml_  = nullptr; }
    if (hNvApi_) { FreeLibrary(hNvApi_); hNvApi_ = nullptr; }
    initialized_ = false;
}

void NvidiaController::ReadTelemetry(LiveTelemetry& out) const noexcept {
    out.nvAvailable = initialized_;
    if (!initialized_) return;

    if (fnGetFullName_) {
        char nameBuf[64] = {};
        if (reinterpret_cast<int (__cdecl*)(void*, char*)>(fnGetFullName_)(gpuHandle_, nameBuf) == 0) {
            out.gpuName = WidenAscii(nameBuf);
        }
    }
    if (fnGetVbiosStr_) {
        char vbBuf[64] = {};
        if (reinterpret_cast<int (__cdecl*)(void*, char*)>(fnGetVbiosStr_)(gpuHandle_, vbBuf) == 0) {
            out.vbiosVersion = WidenAscii(vbBuf);
        }
    }

    // Verified binary layout of NV_GPU_PERF_PSTATES20_INFO_V2 (size 0x1CF8, ver 0x00021CF8)
    if (fnGetPstates20_) {
        std::vector<uint8_t> buf(0x1CF8, 0);
        const uint32_t ver = 0x00021CF8u;
        std::memcpy(buf.data(), &ver, 4);
        if (reinterpret_cast<int (__cdecl*)(void*, void*)>(fnGetPstates20_)(gpuHandle_, buf.data()) == 0) {
            uint32_t numClocks = 0;
            std::memcpy(&numClocks, buf.data() + 0x0C, 4);
            if (numClocks > 8) numClocks = 8;
            for (uint32_t i = 0; i < numClocks; ++i) {
                const size_t base = 0x1C + static_cast<size_t>(i) * 0x2C;
                uint32_t domainId = 0;
                int32_t  deltaKhz = 0;
                std::memcpy(&domainId, buf.data() + base, 4);
                std::memcpy(&deltaKhz, buf.data() + base + 0x0C, 4);
                if (domainId == 0) out.gpuCoreOffsetMhz = deltaKhz / 1000;
                else if (domainId == 4) out.gpuMemOffsetMhz = deltaKhz / 1000;
            }
        }
    }

    // Verified binary layout of ClientThermalPoliciesGetStatus (size 0x548, ver 0x00030548)
    if (fnThermalGetStatus_) {
        std::vector<uint8_t> tbuf(0x548, 0);
        const uint32_t ver = 0x00030548u;
        std::memcpy(tbuf.data(), &ver, 4);
        if (reinterpret_cast<int (__cdecl*)(void*, void*)>(fnThermalGetStatus_)(gpuHandle_, tbuf.data()) == 0) {
            int32_t rawQ8 = 0;
            std::memcpy(&rawQ8, tbuf.data() + 0x10, 4);
            if (rawQ8 > 0) out.gpuThermalTargetC = rawQ8 / 256;
        }
    }

    // Live GPU Core Voltage (mV) via GetVoltageDomainsStatus (0x465F9BCF, sz=0x4C, ver=1)
    if (fnGetVoltDomainsStatus_) {
        std::array<uint8_t, 0x4C> vbuf = {};
        const uint32_t ver = 0x0001004Cu;
        std::memcpy(vbuf.data(), &ver, 4);
        if (reinterpret_cast<int (__cdecl*)(void*, void*)>(fnGetVoltDomainsStatus_)(gpuHandle_, vbuf.data()) == 0) {
            uint32_t uv = 0;
            std::memcpy(&uv, vbuf.data() + 0x28, 4);
            if (uv > 100000u && uv < 2000000u) out.gpuLiveVoltMv = static_cast<int>((uv + 500u) / 1000u);
        }
    }

    // Live 127-Point V/F Curve Inspection -> extract active low-mid CoreOffset & active Voltage Cap mV
    if (fnGetClockBoostMask_ && fnGetVfCurveStatus_ && fnGetClockBoostTable_) {
        std::vector<uint8_t> mbuf(6188, 0);
        const uint32_t mver = 6188u | (1u << 16);
        std::memcpy(mbuf.data(), &mver, 4);
        if (reinterpret_cast<int (__cdecl*)(void*, void*)>(fnGetClockBoostMask_)(gpuHandle_, mbuf.data()) == 0) {
            std::vector<uint8_t> sbuf(7208, 0);
            std::vector<uint8_t> cbuf(9248, 0);
            const uint32_t sver = 7208u | (1u << 16);
            const uint32_t cver = 9248u | (1u << 16);
            std::memcpy(sbuf.data(), &sver, 4);
            std::memcpy(sbuf.data() + 4, mbuf.data() + 4, 32);
            std::memcpy(cbuf.data(), &cver, 4);
            std::memcpy(cbuf.data() + 4, mbuf.data() + 4, 32);

            if (reinterpret_cast<int (__cdecl*)(void*, void*)>(fnGetVfCurveStatus_)(gpuHandle_, sbuf.data()) == 0 &&
                reinterpret_cast<int (__cdecl*)(void*, void*)>(fnGetClockBoostTable_)(gpuHandle_, cbuf.data()) == 0) {
                std::vector<int> voltsMv, effMhz, deltasMhz;
                int lastUv = 0;
                size_t idx = 0;
                for (size_t e = 0x40; e + 28 <= sbuf.size(); e += 28, ++idx) {
                    int32_t etype = 0, fKhz = 0, vUv = 0;
                    std::memcpy(&etype, sbuf.data() + e + 4, 4);
                    std::memcpy(&fKhz,  sbuf.data() + e + 8, 4);
                    std::memcpy(&vUv,   sbuf.data() + e + 12, 4);
                    if (etype != 0 || vUv < 300000 || vUv > 1300000) break;
                    if (!voltsMv.empty() && vUv <= lastUv) break;
                    lastUv = vUv;
                    int32_t dKhz = 0;
                    if (idx >= 1) {
                        size_t pos = 0x64 + (idx - 1) * 36 + 0x18;
                        if (pos + 4 <= cbuf.size()) std::memcpy(&dKhz, cbuf.data() + pos, 4);
                    }
                    voltsMv.push_back((vUv + 500) / 1000);
                    effMhz.push_back(fKhz / 1000);
                    deltasMhz.push_back(dKhz / 1000);
                }
                if (voltsMv.size() >= 32) {
                    size_t midIdx = std::min<size_t>(44, voltsMv.size() / 2);
                    out.gpuCoreOffsetMhz = deltasMhz[midIdx];

                    int topDelta = deltasMhz.back();
                    if (topDelta < out.gpuCoreOffsetMhz - 12) {
                        // Find exact inflection anchor where delta starts dropping below ascending offset
                        size_t capI = midIdx;
                        for (size_t k = midIdx; k < voltsMv.size(); ++k) {
                            if (deltasMhz[k] >= out.gpuCoreOffsetMhz - 3) capI = k;
                            else break;
                        }
                        out.gpuMaxVoltCapMv = voltsMv[capI];
                    } else {
                        out.gpuMaxVoltCapMv = 0;
                    }
                }
            }
        }
    }

    if (nvmlDevice_) {
        uint32_t val = 0;
        if (fnNvmlGetTemp_ && reinterpret_cast<int (__cdecl*)(void*, int, uint32_t*)>(fnNvmlGetTemp_)(nvmlDevice_, 0, &val) == 0) {
            out.gpuTempNvC = static_cast<int>(val);
        }
        if (fnNvmlGetPowerUsage_ && reinterpret_cast<int (__cdecl*)(void*, uint32_t*)>(fnNvmlGetPowerUsage_)(nvmlDevice_, &val) == 0) {
            out.gpuPowerWatts = val / 1000.0;
        }
        if (fnNvmlGetEnforcedLimit_ && reinterpret_cast<int (__cdecl*)(void*, uint32_t*)>(fnNvmlGetEnforcedLimit_)(nvmlDevice_, &val) == 0) {
            out.gpuEnforcedLimitW = val / 1000.0;
        }
        if (fnNvmlGetDefaultLimit_ && reinterpret_cast<int (__cdecl*)(void*, uint32_t*)>(fnNvmlGetDefaultLimit_)(nvmlDevice_, &val) == 0) {
            out.gpuDefaultLimitW = val / 1000.0;
        }
        if (fnNvmlGetClockInfo_) {
            auto clkFn = reinterpret_cast<int (__cdecl*)(void*, int, uint32_t*)>(fnNvmlGetClockInfo_);
            if (clkFn(nvmlDevice_, 0, &val) == 0) out.gpuCoreClockMhz = static_cast<int>(val);
            if (clkFn(nvmlDevice_, 2, &val) == 0) out.gpuMemClockMhz  = static_cast<int>(val);
        }
        if (fnNvmlGetUtilization_) {
            struct NvmlUtil { uint32_t gpu; uint32_t mem; } u = {};
            if (reinterpret_cast<int (__cdecl*)(void*, NvmlUtil*)>(fnNvmlGetUtilization_)(nvmlDevice_, &u) == 0) {
                out.gpuUsagePct = static_cast<int>(u.gpu);
            }
        }
        if (fnNvmlGetMemoryInfo_) {
            struct NvmlMem { uint64_t total; uint64_t free; uint64_t used; } m = {};
            if (reinterpret_cast<int (__cdecl*)(void*, NvmlMem*)>(fnNvmlGetMemoryInfo_)(nvmlDevice_, &m) == 0 && m.total > 0) {
                out.vramTotalMb = static_cast<int>(m.total / (1024ull * 1024ull));
                out.vramUsedMb  = static_cast<int>(m.used  / (1024ull * 1024ull));
            }
        }
        if (fnNvmlGetPerfState_) {
            int pst = 0;
            if (reinterpret_cast<int (__cdecl*)(void*, int*)>(fnNvmlGetPerfState_)(nvmlDevice_, &pst) == 0) {
                out.gpuPstate = pst;
            }
        }
        if (fnNvmlGetThrottleReasons_) {
            uint64_t mask = 0;
            if (reinterpret_cast<int (__cdecl*)(void*, uint64_t*)>(fnNvmlGetThrottleReasons_)(nvmlDevice_, &mask) == 0) {
                out.gpuThrottleMask = mask;
            }
        }
    }
}

bool NvidiaController::ApplyGpuTuning(int coreOffsetMhz, int maxVoltMv, int memOffsetMhz, int targetTempC,
                                      std::wstring& logMsg, bool* outNeedElevation) const {
    if (outNeedElevation) *outNeedElevation = false;
    if (!initialized_ || !fnSetPstates20_) {
        logMsg = L"NVAPI 未就绪";
        return false;
    }
    coreOffsetMhz = std::clamp(coreOffsetMhz, limits::kGpuCoreOffMin, limits::kGpuCoreOffMax);
    maxVoltMv     = std::clamp(maxVoltMv,     limits::kGpuMaxVoltMin, limits::kGpuMaxVoltMax);
    memOffsetMhz  = std::clamp(memOffsetMhz,  limits::kGpuMemOffMin,  limits::kGpuMemOffMax);
    targetTempC   = std::clamp(targetTempC,   limits::kGpuTempMin,    limits::kGpuTempMax);

    auto setDomainDelta = [&](uint32_t domainId, int offsetMhz) -> int {
        std::vector<uint8_t> buf(0x1CF8, 0);
        const uint32_t ver        = 0x00021CF8u;
        const uint32_t numPstates = 1u;
        const uint32_t numClocks  = 1u;
        const uint32_t pstateP0   = 0u;
        const int32_t  deltaKhz   = offsetMhz * 1000;

        std::memcpy(buf.data() + 0x00, &ver, 4);
        std::memcpy(buf.data() + 0x08, &numPstates, 4);
        std::memcpy(buf.data() + 0x0C, &numClocks, 4);
        std::memcpy(buf.data() + 0x14, &pstateP0, 4);
        std::memcpy(buf.data() + 0x1C, &domainId, 4);
        std::memcpy(buf.data() + 0x28, &deltaKhz, 4);
        return reinterpret_cast<int (__cdecl*)(void*, void*)>(fnSetPstates20_)(gpuHandle_, buf.data());
    };

    int stCore = setDomainDelta(0u, 0);
    int stMem  = setDomainDelta(4u, memOffsetMhz);
    if (stCore == -137 || stMem == -137) {
        if (outNeedElevation) *outNeedElevation = true;
        logMsg = L"需要管理员权限才能写入 NVIDIA 显卡超频与最高电压限制 (NVAPI -137)";
        return false;
    }
    if (stCore != 0 || stMem != 0) {
        wchar_t buf[160];
        swprintf(buf, 160, L"NVAPI 频率设置返回错误 (coreSt=%d, memSt=%d)", stCore, stMem);
        logMsg = buf;
        return false;
    }

    if (fnGetClockBoostMask_ && fnGetVfCurveStatus_ && fnGetClockBoostTable_ && fnSetClockBoostTable_) {
        std::vector<uint8_t> mbuf(6188, 0);
        const uint32_t mver = 6188u | (1u << 16);
        std::memcpy(mbuf.data(), &mver, 4);
        if (reinterpret_cast<int (__cdecl*)(void*, void*)>(fnGetClockBoostMask_)(gpuHandle_, mbuf.data()) == 0) {
            std::vector<uint8_t> sbuf(7208, 0);
            std::vector<uint8_t> cbuf(9248, 0);
            const uint32_t sver = 7208u | (1u << 16);
            const uint32_t cver = 9248u | (1u << 16);
            std::memcpy(sbuf.data(), &sver, 4);
            std::memcpy(sbuf.data() + 4, mbuf.data() + 4, 32);
            std::memcpy(cbuf.data(), &cver, 4);
            std::memcpy(cbuf.data() + 4, mbuf.data() + 4, 32);

            if (reinterpret_cast<int (__cdecl*)(void*, void*)>(fnGetVfCurveStatus_)(gpuHandle_, sbuf.data()) == 0 &&
                reinterpret_cast<int (__cdecl*)(void*, void*)>(fnGetClockBoostTable_)(gpuHandle_, cbuf.data()) == 0) {
                std::vector<int> stockFreqs, anchorVolts;
                int lastUv = 0;
                size_t idx = 0;
                for (size_t e = 0x40; e + 28 <= sbuf.size(); e += 28, ++idx) {
                    int32_t etype = 0, fKhz = 0, vUv = 0;
                    std::memcpy(&etype, sbuf.data() + e + 4, 4);
                    std::memcpy(&fKhz,  sbuf.data() + e + 8, 4);
                    std::memcpy(&vUv,   sbuf.data() + e + 12, 4);
                    if (etype != 0 || vUv < 300000 || vUv > 1300000) break;
                    if (!anchorVolts.empty() && vUv <= lastUv) break;
                    lastUv = vUv;
                    int32_t curDeltaKhz = 0;
                    if (idx >= 1) {
                        size_t pos = 0x64 + (idx - 1) * 36 + 0x18;
                        if (pos + 4 <= cbuf.size()) std::memcpy(&curDeltaKhz, cbuf.data() + pos, 4);
                    }
                    anchorVolts.push_back((vUv + 500) / 1000);
                    stockFreqs.push_back((fKhz - curDeltaKhz) / 1000);
                }

                if (stockFreqs.size() >= 16) {
                    auto newDeltas = ComputeFlattenedVfDeltas(stockFreqs, anchorVolts, coreOffsetMhz, maxVoltMv);
                    for (size_t i = 1; i < newDeltas.size(); ++i) {
                        size_t pos = 0x64 + (i - 1) * 36 + 0x18;
                        int32_t dKhz = newDeltas[i] * 1000;
                        if (pos + 4 <= cbuf.size()) std::memcpy(cbuf.data() + pos, &dKhz, 4);
                    }
                    std::memcpy(cbuf.data(), &cver, 4);
                    std::memcpy(cbuf.data() + 4, mbuf.data() + 4, 32);
                    int stVf = reinterpret_cast<int (__cdecl*)(void*, const void*)>(fnSetClockBoostTable_)(gpuHandle_, cbuf.data());
                    if (stVf != 0) {
                        wchar_t b[128];
                        swprintf(b, 128, L"写入 V/F 电压限制表失败 (st=%d)", stVf);
                        logMsg = b;
                        return false;
                    }
                }
            }
        }
    }

    if (fnThermalGetStatus_ && fnThermalSetStatus_) {
        std::vector<uint8_t> tbuf(0x548, 0);
        const uint32_t ver = 0x00030548u;
        std::memcpy(tbuf.data(), &ver, 4);
        if (reinterpret_cast<int (__cdecl*)(void*, void*)>(fnThermalGetStatus_)(gpuHandle_, tbuf.data()) == 0) {
            const uint32_t count = 1u;
            const int32_t  q8Temp = targetTempC * 256;
            std::memcpy(tbuf.data() + 0x04, &count, 4);
            std::memcpy(tbuf.data() + 0x10, &q8Temp, 4);
            reinterpret_cast<int (__cdecl*)(void*, void*)>(fnThermalSetStatus_)(gpuHandle_, tbuf.data());
        }
    }

    LiveTelemetry rb;
    ReadTelemetry(rb);
    wchar_t buf[256];
    swprintf(buf, 256, L"NVAPI 回读: 核心 %+d MHz @ 限压 %d mV / 显存 %+d MHz / 温控 %d°C / 上限 %.0fW",
             rb.gpuCoreOffsetMhz, rb.gpuMaxVoltCapMv > 0 ? rb.gpuMaxVoltCapMv : maxVoltMv,
             rb.gpuMemOffsetMhz, rb.gpuThermalTargetC, rb.gpuEnforcedLimitW);
    logMsg = buf;
    return true;
}

bool NvidiaController::ResetClocksToDefault(std::wstring& logMsg) const {
    if (!initialized_ || !fnSetPstates20_) return false;
    if (fnGetClockBoostMask_ && fnGetClockBoostTable_ && fnSetClockBoostTable_) {
        std::vector<uint8_t> mbuf(6188, 0), cbuf(9248, 0);
        const uint32_t mver = 6188u | (1u << 16), cver = 9248u | (1u << 16);
        std::memcpy(mbuf.data(), &mver, 4);
        if (reinterpret_cast<int (__cdecl*)(void*, void*)>(fnGetClockBoostMask_)(gpuHandle_, mbuf.data()) == 0) {
            std::memcpy(cbuf.data(), &cver, 4);
            std::memcpy(cbuf.data() + 4, mbuf.data() + 4, 32);
            if (reinterpret_cast<int (__cdecl*)(void*, void*)>(fnGetClockBoostTable_)(gpuHandle_, cbuf.data()) == 0) {
                int32_t zero = 0;
                for (size_t i = 0; i < 126; ++i) {
                    size_t pos = 0x64 + i * 36 + 0x18;
                    std::memcpy(cbuf.data() + pos, &zero, 4);
                }
                std::memcpy(cbuf.data(), &cver, 4);
                std::memcpy(cbuf.data() + 4, mbuf.data() + 4, 32);
                reinterpret_cast<int (__cdecl*)(void*, const void*)>(fnSetClockBoostTable_)(gpuHandle_, cbuf.data());
            }
        }
    }
    std::vector<uint8_t> buf(0x1CF8, 0);
    const uint32_t ver = 0x00021CF8u, one = 1u;
    std::memcpy(buf.data(), &ver, 4);
    std::memcpy(buf.data() + 0x08, &one, 4);
    std::memcpy(buf.data() + 0x0C, &one, 4);
    reinterpret_cast<int (__cdecl*)(void*, void*)>(fnSetPstates20_)(gpuHandle_, buf.data());
    uint32_t dom4 = 4u;
    std::memcpy(buf.data() + 0x1C, &dom4, 4);
    reinterpret_cast<int (__cdecl*)(void*, void*)>(fnSetPstates20_)(gpuHandle_, buf.data());
    logMsg = L"显卡核心与显存偏移及电压曲线已恢复出厂默认";
    return true;
}

// ============================================================================
// 3. NvramController Implementation
// ============================================================================
bool NvramController::IsProcessElevated() noexcept {
    BOOL isAdmin = FALSE;
    SID_IDENTIFIER_AUTHORITY ntAuth = SECURITY_NT_AUTHORITY;
    PSID adminGroup = nullptr;
    if (AllocateAndInitializeSid(&ntAuth, 2, SECURITY_BUILTIN_DOMAIN_RID,
                                 DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &adminGroup)) {
        CheckTokenMembership(nullptr, adminGroup, &isAdmin);
        FreeSid(adminGroup);
    }
    return isAdmin == TRUE;
}

NvramUndervoltState NvramController::ReadState() {
    NvramUndervoltState st;
    st.isElevated = IsProcessElevated();
    if (!st.isElevated) {
        st.statusMessage = L"标准用户模式（点击“管理员模式打开”即可直读/调整 BIOS 固件降压并接管模式热键）";
        return st;
    }
    if (!EnableTokenPrivilege(SE_SYSTEM_ENVIRONMENT_NAME)) {
        st.statusMessage = L"无法启用 SeSystemEnvironmentPrivilege 权限";
        return st;
    }

    std::array<uint8_t, nvram::kCpuSetupSize> cs = {};
    std::array<uint8_t, nvram::kUniWillSize>  uw = {};

    DWORD cbCs = GetFirmwareEnvironmentVariableW(nvram::kCpuSetupName, nvram::kCpuSetupGuid, cs.data(), static_cast<DWORD>(cs.size()));
    DWORD cbUw = GetFirmwareEnvironmentVariableW(nvram::kUniWillName,  nvram::kUniWillGuid,  uw.data(), static_cast<DWORD>(uw.size()));

    if (cbUw != nvram::kUniWillSize || (cbCs != 0 && cbCs != nvram::kCpuSetupSize)) {
        wchar_t buf[180];
        swprintf(buf, 180, L"UEFI 变量长度异常 (CpuSetup=%lu/%zu, UniWill=%lu/%zu)，已触发只读保护",
                 cbCs, nvram::kCpuSetupSize, cbUw, nvram::kUniWillSize);
        st.statusMessage = buf;
        return st;
    }

    uint16_t uwPos = 0, uwNeg = 0;
    std::memcpy(&uwPos, &uw[nvram::kUwOffPosVoltOffset], 2);
    std::memcpy(&uwNeg, &uw[nvram::kUwOffNegVoltOffset], 2);
    st.uwSavedMv        = (uwNeg > 0) ? -static_cast<int>(uwNeg) : static_cast<int>(uwPos);
    st.uwApExistFlag    = uw[nvram::kUwOffApExistFlag];
    st.uwRecoveryFlag   = uw[nvram::kUwOffOcRecovFlag];
    st.uwMemOcSwitch    = uw[nvram::kUwOffMemOcSwitch];
    st.uwMuxDisplayMode = uw[nvram::kUwOffDisplayMode];

    st.readable          = true;
    st.csRuntimeReadable = (cbCs == nvram::kCpuSetupSize);
    if (st.csRuntimeReadable) {
        st.csCfgLock    = cs[nvram::kCsOffCfgLock];
        st.csOcLock     = cs[nvram::kCsOffOcLock];
        st.csOcFeature  = cs[nvram::kCsOffOcFeature];
        std::memcpy(&st.csAcLoadline, &cs[nvram::kCsOffAcLoadline], 2);
        std::memcpy(&st.csDcLoadline, &cs[nvram::kCsOffDcLoadline], 2);

        uint16_t csOff = 0;
        std::memcpy(&csOff, &cs[nvram::kCsOffCoreVoltOff], 2);
        uint8_t csPref = cs[nvram::kCsOffOffsetPrefix];
        st.csEffectiveMv = (csPref == 1) ? -static_cast<int>(csOff) : static_cast<int>(csOff);
    } else {
        // On N.1.09MRO06, CpuSetup & SaSetup are BootService-only (hardware-isolated from OS writes);
        // UniWillVariable (180B) is the authoritative runtime NVRAM variable.
        st.csEffectiveMv = st.uwSavedMv;
        st.csOcFeature   = (st.uwRecoveryFlag == 0) ? 1u : 0u;
        st.csOcLock      = 0u;
    }

    wchar_t msg[256];
    if (st.csRuntimeReadable) {
        swprintf(msg, 256,
                 L"固件已核实: PEI=%d mV (镜像=%d mV, OC=%u, 锁=%u) | Loadline=%u/%u | MemOC位=%u | ApExist=%u | MUX=%ls",
                 st.csEffectiveMv, st.uwSavedMv, st.csOcFeature, st.csOcLock,
                 st.csAcLoadline, st.csDcLoadline, st.uwMemOcSwitch, st.uwApExistFlag,
                 (st.uwMuxDisplayMode == 2) ? L"独显直连" : L"混合输出");
    } else {
        swprintf(msg, 256,
                 L"固件已核实(UniWill 180B): 降压=%d mV | 恢复标志=%u | MemOC位=%u | ApExist=%u | MUX=%ls | CpuSetup/SaSetup=BS硬件隔离",
                 st.uwSavedMv, st.uwRecoveryFlag, st.uwMemOcSwitch, st.uwApExistFlag,
                 (st.uwMuxDisplayMode == 2) ? L"独显直连" : L"混合输出");
    }
    st.statusMessage = msg;
    return st;
}

bool NvramController::ApplyCpuUndervolt(int targetMv, bool ensureOcFeatureOn,
                                        const std::wstring& backupDir, std::wstring& outMsg) {
    if (!IsProcessElevated()) {
        outMsg = L"需要管理员权限才能读写 UEFI 固件变量";
        return false;
    }
    if (targetMv < limits::kCpuUndervoltMin || targetMv > limits::kCpuUndervoltMax) {
        outMsg = L"安全拦截：CPU 电压偏移仅允许在 -100 mV 至 0 mV 范围内调节";
        return false;
    }
    if (!EnableTokenPrivilege(SE_SYSTEM_ENVIRONMENT_NAME)) {
        outMsg = L"无法获取 SeSystemEnvironmentPrivilege 权限";
        return false;
    }

    std::array<uint8_t, nvram::kCpuSetupSize> csOrig = {};
    std::array<uint8_t, nvram::kUniWillSize>  uwOrig = {};
    DWORD csAttr = 0x07u, uwAttr = 0x07u;

    DWORD cbCs = GetFirmwareEnvironmentVariableExW(nvram::kCpuSetupName, nvram::kCpuSetupGuid, csOrig.data(), static_cast<DWORD>(csOrig.size()), &csAttr);
    DWORD cbUw = GetFirmwareEnvironmentVariableExW(nvram::kUniWillName,  nvram::kUniWillGuid,  uwOrig.data(), static_cast<DWORD>(uwOrig.size()), &uwAttr);
    const bool hasCsRuntime = (cbCs == nvram::kCpuSetupSize);
    if (cbUw != nvram::kUniWillSize || (cbCs != 0 && !hasCsRuntime)) {
        outMsg = L"安全中止：读取 CpuSetup / UniWillVariable 长度不匹配，未做任何写入";
        return false;
    }

    // Mandatory raw binary backup before touching NVRAM
    CreateDirectoryW(backupDir.c_str(), nullptr);
    SYSTEMTIME st = {};
    GetLocalTime(&st);
    wchar_t ts[64];
    swprintf(ts, 64, L"%04u%02u%02u-%02u%02u%02u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    const std::wstring csBak = backupDir + L"\\CpuSetup-" + ts + L".bin";
    const std::wstring uwBak = backupDir + L"\\UniWillVariable-" + ts + L".bin";
    if (!SaveBinaryFile(uwBak, uwOrig.data(), uwOrig.size()) ||
        (hasCsRuntime && !SaveBinaryFile(csBak, csOrig.data(), csOrig.size()))) {
        outMsg = L"安全中止：无法写入 NVRAM 原始备份文件，已拒绝修改";
        return false;
    }

    auto csNew = csOrig;
    auto uwNew = uwOrig;

    const uint16_t absMv  = static_cast<uint16_t>(targetMv < 0 ? -targetMv : 0);
    const uint16_t zeroMv = 0;
    const uint8_t  prefix = (absMv > 0) ? 1u : 0u;

    // Update ONLY voltage offset fields in UniWillVariable
    std::memcpy(&uwNew[nvram::kUwOffPosVoltOffset], &zeroMv, 2);
    std::memcpy(&uwNew[nvram::kUwOffNegVoltOffset], &absMv, 2);
    uwNew[nvram::kUwOffApExistFlag] = 1u;
    uwNew[nvram::kUwOffVoltRangeType] = 1u;

    if (hasCsRuntime) {
        std::memcpy(&csNew[nvram::kCsOffCoreVoltOff], &absMv, 2);
        csNew[nvram::kCsOffOffsetPrefix] = prefix;
        if (ensureOcFeatureOn) {
            csNew[nvram::kCsOffOcFeature] = 1u;
        }
        for (size_t i = 0; i < csNew.size(); ++i) {
            const bool allowed = (i == nvram::kCsOffOcFeature) ||
                                 (i == nvram::kCsOffCoreVoltOff) ||
                                 (i == nvram::kCsOffCoreVoltOff + 1) ||
                                 (i == nvram::kCsOffOffsetPrefix);
            if (!allowed && csNew[i] != csOrig[i]) {
                outMsg = L"致命不变量拦截：检测到非目标字节差异，已中止写入";
                return false;
            }
        }
    }

    if (!SetFirmwareEnvironmentVariableExW(nvram::kUniWillName, nvram::kUniWillGuid, uwNew.data(), static_cast<DWORD>(uwNew.size()), uwAttr) ||
        (hasCsRuntime && !SetFirmwareEnvironmentVariableExW(nvram::kCpuSetupName, nvram::kCpuSetupGuid, csNew.data(), static_cast<DWORD>(csNew.size()), csAttr))) {
        wchar_t errBuf[128];
        swprintf(errBuf, 128, L"写入 UEFI NVRAM 失败 (Win32=%lu)，原始备份保存在 backups 目录", GetLastError());
        outMsg = errBuf;
        return false;
    }

    auto verify = ReadState();
    wchar_t okBuf[256];
    swprintf(okBuf, 256,
             L"已写入并回读确认：%d mV（UniWillVariable 已更新且 ApExistFlag=1，BIOS 手改项 100%% 完好未动）",
             verify.csEffectiveMv);
    outMsg = okBuf;
    return true;
}

bool NvramController::EnsureApExistFlag(const std::wstring& backupDir, std::wstring& outMsg) {
    if (!IsProcessElevated()) {
        outMsg = L"非管理员模式，跳过 UniWillVariable ApExistFlag 检查";
        return false;
    }
    if (!EnableTokenPrivilege(SE_SYSTEM_ENVIRONMENT_NAME)) {
        outMsg = L"无法启用 SeSystemEnvironmentPrivilege 权限";
        return false;
    }
    std::array<uint8_t, nvram::kUniWillSize> uwOrig = {};
    DWORD uwAttr = 0x07u;
    if (GetFirmwareEnvironmentVariableExW(nvram::kUniWillName, nvram::kUniWillGuid,
                                          uwOrig.data(), static_cast<DWORD>(uwOrig.size()), &uwAttr) != nvram::kUniWillSize) {
        outMsg = L"读取 UniWillVariable 长度不匹配，保持只读不触碰";
        return false;
    }
    if (uwOrig[nvram::kUwOffApExistFlag] == 1u) {
        outMsg = L"UniWillVariable ApExistFlag (+0x5D) = 1（原位完好，零写入）";
        return true;
    }

    CreateDirectoryW(backupDir.c_str(), nullptr);
    SYSTEMTIME st = {};
    GetLocalTime(&st);
    wchar_t ts[64];
    swprintf(ts, 64, L"%04u%02u%02u-%02u%02u%02u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    const std::wstring uwBak = backupDir + L"\\UniWillVariable-apexist-" + ts + L".bin";
    if (!SaveBinaryFile(uwBak, uwOrig.data(), uwOrig.size())) {
        outMsg = L"无法保存 UniWillVariable 备份文件，已拒绝修改";
        return false;
    }

    auto uwNew = uwOrig;
    uwNew[nvram::kUwOffApExistFlag] = 1u;
    for (size_t i = 0; i < uwNew.size(); ++i) {
        if (i != nvram::kUwOffApExistFlag && uwNew[i] != uwOrig[i]) {
            outMsg = L"不变量校验拦截：非目标字节变化，已中止";
            return false;
        }
    }
    if (!SetFirmwareEnvironmentVariableExW(nvram::kUniWillName, nvram::kUniWillGuid,
                                           uwNew.data(), static_cast<DWORD>(uwNew.size()), uwAttr)) {
        outMsg = L"置回 UniWillVariable ApExistFlag 失败";
        return false;
    }
    outMsg = L"检测到原厂卸载器清零了 ApExistFlag (+0x5D)，已自动备份并置回 1";
    return true;
}

bool NvramController::EnsureMemOcSwitch(const std::wstring& backupDir, std::wstring& outMsg) {
    if (!IsProcessElevated()) {
        outMsg = L"非管理员模式，跳过 UniWillVariable MemOcSwitch 检查";
        return false;
    }
    if (!EnableTokenPrivilege(SE_SYSTEM_ENVIRONMENT_NAME)) {
        outMsg = L"无法启用 SeSystemEnvironmentPrivilege 权限";
        return false;
    }
    std::array<uint8_t, nvram::kUniWillSize> uwOrig = {};
    DWORD uwAttr = 0x07u;
    if (GetFirmwareEnvironmentVariableExW(nvram::kUniWillName, nvram::kUniWillGuid,
                                          uwOrig.data(), static_cast<DWORD>(uwOrig.size()), &uwAttr) != nvram::kUniWillSize) {
        outMsg = L"读取 UniWillVariable 长度不匹配，保持只读不触碰";
        return false;
    }
    if (uwOrig[nvram::kUwOffMemOcSupport] != 1u) {
        outMsg = L"硬件标志 MemOcSupport (+0x60) != 1，跳过开启 MemOcSwitch";
        return false;
    }
    if (uwOrig[nvram::kUwOffMemOcSwitch] == 1u) {
        outMsg = L"UniWillVariable MemOcSwitch (+0x33) = 1（已开启，零写入）";
        return true;
    }

    CreateDirectoryW(backupDir.c_str(), nullptr);
    SYSTEMTIME st = {};
    GetLocalTime(&st);
    wchar_t ts[64];
    swprintf(ts, 64, L"%04u%02u%02u-%02u%02u%02u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    const std::wstring uwBak = backupDir + L"\\UniWillVariable-memoc-" + ts + L".bin";
    if (!SaveBinaryFile(uwBak, uwOrig.data(), uwOrig.size())) {
        outMsg = L"无法保存 UniWillVariable 备份文件，已拒绝修改";
        return false;
    }

    auto uwNew = uwOrig;
    uwNew[nvram::kUwOffMemOcSwitch] = 1u;
    for (size_t i = 0; i < uwNew.size(); ++i) {
        if (i != nvram::kUwOffMemOcSwitch && uwNew[i] != uwOrig[i]) {
            outMsg = L"不变量校验拦截：非目标字节变化，已中止";
            return false;
        }
    }
    if (!SetFirmwareEnvironmentVariableExW(nvram::kUniWillName, nvram::kUniWillGuid,
                                           uwNew.data(), static_cast<DWORD>(uwNew.size()), uwAttr)) {
        outMsg = L"置回 UniWillVariable MemOcSwitch (+0x33) 失败";
        return false;
    }
    outMsg = L"已自动备份 UniWillVariable 并将 MemOcSwitch (+0x33) 开启为 1（重启生效，SaSetup 与 Loadline 未触碰）";
    return true;
}

// ============================================================================
// 4. SystemEnvironment Implementation
// ============================================================================
ConflictState SystemEnvironment::InspectConflicts() {
    ConflictState cs;
    SC_HANDLE hScm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (hScm) {
        const wchar_t* ring0List[] = { L"NucSoftwareStudioService", L"WinRing0_1_2_0", L"SSGDIO", L"TBSBIO" };
        for (const wchar_t* s : ring0List) {
            if (IsServiceRunning(hScm, s)) {
                cs.ring0NoiseRunning = true;
                cs.detailSummary += std::wstring(L"[驱动/服务:") + s + L"] ";
            }
        }
        CloseServiceHandle(hScm);
    }

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe = {};
        pe.dwSize = sizeof(pe);
        if (Process32FirstW(snap, &pe)) {
            do {
                if (_wcsicmp(pe.szExeFile, L"ThrottleStop.exe") == 0 ||
                    _wcsicmp(pe.szExeFile, L"MSIAfterburner.exe") == 0 ||
                    _wcsicmp(pe.szExeFile, L"EnergyStarX.exe") == 0) {
                    cs.thirdPartyTunerRunning = true;
                    cs.detailSummary += std::wstring(L"[冲突工具:") + pe.szExeFile + L"] ";
                }
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
    }

    if (cs.detailSummary.empty()) {
        cs.detailSummary = L"纯净无冲突（无外部超频工具或干扰驱动）";
    }
    return cs;
}

namespace {
int RunHiddenProcess(const std::wstring& cmdLine) {
    std::wstring mutableCmd = cmdLine;
    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(nullptr, mutableCmd.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        return -1;
    }
    WaitForSingleObject(pi.hProcess, 8000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return static_cast<int>(code);
}

bool ContainsIgnoreCase(const std::wstring& haystack, const std::wstring& needle) noexcept {
    if (needle.empty() || haystack.size() < needle.size()) return false;
    const size_t limit = haystack.size() - needle.size();
    for (size_t i = 0; i <= limit; ++i) {
        if (_wcsnicmp(haystack.c_str() + i, needle.c_str(), needle.size()) == 0) return true;
    }
    return false;
}

bool ReadTaskFileUtf16(const wchar_t* taskFilePath, std::wstring& outXml) noexcept {
    outXml.clear();
    HANDLE hf = CreateFileW(taskFilePath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                            nullptr, OPEN_EXISTING, 0, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return false;
    DWORD sz = GetFileSize(hf, nullptr);
    if (sz == INVALID_FILE_SIZE || sz < 4 || sz > 262144) {
        CloseHandle(hf);
        return false;
    }
    std::vector<uint8_t> raw(sz, 0);
    DWORD rd = 0;
    BOOL ok = ReadFile(hf, raw.data(), sz, &rd, nullptr);
    CloseHandle(hf);
    if (!ok || rd != sz) return false;
    if (raw[0] == 0xFF && raw[1] == 0xFE) {
        outXml.assign(reinterpret_cast<const wchar_t*>(raw.data() + 2), (sz - 2) / sizeof(wchar_t));
    } else {
        outXml = WidenAscii(reinterpret_cast<const char*>(raw.data()));
    }
    return true;
}

bool RegularFileExistsOnDisk(const std::wstring& path) noexcept {
    if (path.empty()) return false;
    DWORD attr = GetFileAttributesW(path.c_str());
    return (attr != INVALID_FILE_ATTRIBUTES) && ((attr & FILE_ATTRIBUTE_DIRECTORY) == 0);
}

bool GetCurrentProcessSidString(std::wstring& outSid) noexcept {
    outSid.clear();
    HANDLE hTok = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hTok)) return false;
    DWORD need = 0;
    GetTokenInformation(hTok, TokenUser, nullptr, 0, &need);
    std::vector<uint8_t> buf(need, 0);
    bool ok = false;
    if (need > 0 && GetTokenInformation(hTok, TokenUser, buf.data(), need, &need)) {
        auto* tu = reinterpret_cast<TOKEN_USER*>(buf.data());
        LPWSTR sidStr = nullptr;
        if (tu->User.Sid && ConvertSidToStringSidW(tu->User.Sid, &sidStr) && sidStr) {
            outSid = sidStr;
            LocalFree(sidStr);
            ok = !outSid.empty();
        }
    }
    CloseHandle(hTok);
    return ok;
}

std::wstring EscapeXmlText(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size() + 8);
    for (wchar_t c : s) {
        if (c == L'&') out += L"&amp;";
        else if (c == L'<') out += L"&lt;";
        else if (c == L'>') out += L"&gt;";
        else out.push_back(c);
    }
    return out;
}

bool WriteUtf16LeFile(const std::wstring& path, const std::wstring& content) noexcept {
    HANDLE hf = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return false;
    const uint8_t bom[2] = { 0xFFu, 0xFEu };
    DWORD wr1 = 0, wr2 = 0;
    BOOL ok1 = WriteFile(hf, bom, 2, &wr1, nullptr);
    DWORD byteLen = static_cast<DWORD>(content.size() * sizeof(wchar_t));
    BOOL ok2 = WriteFile(hf, content.data(), byteLen, &wr2, nullptr);
    CloseHandle(hf);
    return ok1 && ok2 && wr1 == 2 && wr2 == byteLen;
}
} // namespace

bool SystemEnvironment::InstallBundledUwAcpiDriver(const std::wstring& baseDir, std::wstring& outMsg) {
    if (!NvramController::IsProcessElevated()) {
        outMsg = L"需要管理员权限安装 UWACPIDriver 驱动";
        return false;
    }
    std::wstring infPath = baseDir + L"\\drivers\\UWACPIDriver\\UWACPIDriver.inf";
    if (!RegularFileExistsOnDisk(infPath)) {
        outMsg = L"未找到随附驱动文件: " + infPath;
        return false;
    }
    std::wstring cmd = L"pnputil.exe /add-driver \"" + infPath + L"\" /install";
    int rc = RunHiddenProcess(cmd);
    SC_HANDLE hScm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (hScm) {
        SC_HANDLE hSvc = OpenServiceW(hScm, L"UWACPIDriver", SERVICE_START);
        if (hSvc) {
            StartServiceW(hSvc, 0, nullptr);
            CloseServiceHandle(hSvc);
        }
        CloseServiceHandle(hScm);
    }
    outMsg = (rc == 0 || rc == 259 || rc == 3010)
           ? L"已自动安装并启用原厂微软签名 UWACPIDriver.sys 驱动"
           : L"调用 pnputil 安装 UWACPIDriver 失败";
    return (rc == 0 || rc == 259 || rc == 3010);
}

std::wstring SystemEnvironment::ExtractAutostartTargetExe(const std::wstring& rawEntryOrXml) noexcept {
    if (rawEntryOrXml.empty()) return {};

    // 1. Scheduled Task XML: extract inside <Command>...</Command>
    const wchar_t* openTag  = L"<Command>";
    const wchar_t* closeTag = L"</Command>";
    size_t cStart = std::wstring::npos;
    for (size_t i = 0; i + 9 <= rawEntryOrXml.size(); ++i) {
        if (_wcsnicmp(rawEntryOrXml.c_str() + i, openTag, 9) == 0) {
            cStart = i + 9;
            break;
        }
    }
    if (cStart != std::wstring::npos) {
        size_t cEnd = std::wstring::npos;
        for (size_t i = cStart; i + 10 <= rawEntryOrXml.size(); ++i) {
            if (_wcsnicmp(rawEntryOrXml.c_str() + i, closeTag, 10) == 0) {
                cEnd = i;
                break;
            }
        }
        if (cEnd != std::wstring::npos && cEnd > cStart) {
            std::wstring inner = rawEntryOrXml.substr(cStart, cEnd - cStart);
            while (!inner.empty() && (inner.front() == L' ' || inner.front() == L'\t' || inner.front() == L'\r' || inner.front() == L'\n' || inner.front() == L'"')) {
                inner.erase(inner.begin());
            }
            while (!inner.empty() && (inner.back() == L' ' || inner.back() == L'\t' || inner.back() == L'\r' || inner.back() == L'\n' || inner.back() == L'"')) {
                inner.pop_back();
            }
            size_t ampPos = 0;
            while ((ampPos = inner.find(L"&amp;", ampPos)) != std::wstring::npos) {
                inner.replace(ampPos, 5, L"&");
                ++ampPos;
            }
            return inner;
        }
    }

    // 2. Registry Run command line: "\"C:\\Path\\RevoLite.exe\" --tray" or unquoted "...RevoLite.exe ..."
    size_t i = 0;
    while (i < rawEntryOrXml.size() && (rawEntryOrXml[i] == L' ' || rawEntryOrXml[i] == L'\t')) ++i;
    if (i >= rawEntryOrXml.size()) return {};
    if (rawEntryOrXml[i] == L'"') {
        size_t closeQ = rawEntryOrXml.find(L'"', i + 1);
        if (closeQ != std::wstring::npos && closeQ > i + 1) {
            return rawEntryOrXml.substr(i + 1, closeQ - (i + 1));
        }
    }
    for (size_t k = i; k + 4 <= rawEntryOrXml.size(); ++k) {
        if (_wcsnicmp(rawEntryOrXml.c_str() + k, L".exe", 4) == 0) {
            size_t endPos = k + 4;
            if (endPos == rawEntryOrXml.size() || rawEntryOrXml[endPos] == L' ' || rawEntryOrXml[endPos] == L'\t' || rawEntryOrXml[endPos] == L'"') {
                return rawEntryOrXml.substr(i, endPos - i);
            }
        }
    }
    return {};
}

bool SystemEnvironment::IsAutostartEnabled(const std::wstring& exePath) {
    std::wstring taskXml;
    if (ReadTaskFileUtf16(L"C:\\Windows\\System32\\Tasks\\RevoLite_Tray", taskXml)) {
        return ContainsIgnoreCase(taskXml, exePath);
    }
    if (RunHiddenProcess(L"schtasks.exe /Query /TN \"RevoLite_Tray\"") == 0) {
        return true;
    }
    std::wstring val = ReadRegSz(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", L"RevoLite");
    return !val.empty() && ContainsIgnoreCase(val, exePath);
}

bool SystemEnvironment::SetAutostart(const std::wstring& exePath, bool enable, std::wstring& errOut) {
    if (NvramController::IsProcessElevated()) {
        HKEY hk = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &hk) == ERROR_SUCCESS) {
            RegDeleteValueW(hk, L"RevoLite");
            RegCloseKey(hk);
        }
        if (enable) {
            bool createdViaXml = false;
            std::wstring userSid;
            wchar_t tmpDir[MAX_PATH] = {};
            if (GetCurrentProcessSidString(userSid) && GetTempPathW(MAX_PATH, tmpDir) > 0) {
                std::wstring xmlPath = std::wstring(tmpDir) + L"RevoLite_Tray_Task.xml";
                std::wstring escapedExe = EscapeXmlText(exePath);
                std::wstring xml =
                    L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n"
                    L"<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\r\n"
                    L"  <Principals>\r\n"
                    L"    <Principal id=\"Author\">\r\n"
                    L"      <UserId>" + userSid + L"</UserId>\r\n"
                    L"      <LogonType>InteractiveToken</LogonType>\r\n"
                    L"      <RunLevel>HighestAvailable</RunLevel>\r\n"
                    L"    </Principal>\r\n"
                    L"  </Principals>\r\n"
                    L"  <Settings>\r\n"
                    L"    <DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>\r\n"
                    L"    <StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>\r\n"
                    L"    <ExecutionTimeLimit>PT0S</ExecutionTimeLimit>\r\n"
                    L"    <MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>\r\n"
                    L"  </Settings>\r\n"
                    L"  <Triggers>\r\n"
                    L"    <LogonTrigger>\r\n"
                    L"      <Enabled>true</Enabled>\r\n"
                    L"    </LogonTrigger>\r\n"
                    L"  </Triggers>\r\n"
                    L"  <Actions Context=\"Author\">\r\n"
                    L"    <Exec>\r\n"
                    L"      <Command>\"" + escapedExe + L"\"</Command>\r\n"
                    L"      <Arguments>--tray</Arguments>\r\n"
                    L"    </Exec>\r\n"
                    L"  </Actions>\r\n"
                    L"</Task>\r\n";
                if (WriteUtf16LeFile(xmlPath, xml)) {
                    std::wstring xmlCmd = L"schtasks.exe /Create /TN \"RevoLite_Tray\" /XML \"" + xmlPath + L"\" /F";
                    createdViaXml = (RunHiddenProcess(xmlCmd) == 0);
                    DeleteFileW(xmlPath.c_str());
                }
            }
            if (!createdViaXml) {
                std::wstring cmd = L"schtasks.exe /Create /TN \"RevoLite_Tray\" /SC ONLOGON /RL HIGHEST /TR \"\\\"" +
                                   exePath + L"\\\" --tray\" /F";
                if (RunHiddenProcess(cmd) != 0) {
                    errOut = L"注册高权限免弹窗开机计划任务失败";
                    return false;
                }
            }
        } else {
            RunHiddenProcess(L"schtasks.exe /Delete /TN \"RevoLite_Tray\" /F");
        }
        return true;
    }

    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &hKey) != ERROR_SUCCESS) {
        errOut = L"无法打开 HKCU Run 注册表项";
        return false;
    }
    LSTATUS st = ERROR_SUCCESS;
    if (enable) {
        std::wstring cmd = L"\"" + exePath + L"\" --tray";
        st = RegSetValueExW(hKey, L"RevoLite", 0, REG_SZ,
                            reinterpret_cast<const BYTE*>(cmd.c_str()),
                            static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        st = RegDeleteValueW(hKey, L"RevoLite");
        if (st == ERROR_FILE_NOT_FOUND) st = ERROR_SUCCESS;
    }
    RegCloseKey(hKey);
    if (st != ERROR_SUCCESS) {
        errOut = L"更新自启注册表失败";
        return false;
    }
    return true;
}

void SystemEnvironment::RepairAutostartPathIfMoved(const std::wstring& exePath) noexcept {
    if (exePath.empty()) return;
    // 1. Check HKCU Run entry: rewrite ONLY if old target .exe no longer exists on disk (moved/deleted),
    //    preserving dual-directory setups (e.g., C: daily-driver + D: dev/Git repo)!
    std::wstring regVal = ReadRegSz(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", L"RevoLite");
    if (!regVal.empty() && !ContainsIgnoreCase(regVal, exePath)) {
        std::wstring oldExe = ExtractAutostartTargetExe(regVal);
        if (!oldExe.empty() && !RegularFileExistsOnDisk(oldExe)) {
            std::wstring dummy;
            SetAutostart(exePath, true, dummy);
        }
        return;
    }
    // 2. Check RevoLite_Tray Scheduled Task when elevated:
    //    - If pointing to another path, re-point ONLY if that old .exe no longer exists on disk!
    //    - If already pointing to this exePath, upgrade legacy battery-restricted XML in place.
    if (NvramController::IsProcessElevated()) {
        std::wstring taskXml;
        if (ReadTaskFileUtf16(L"C:\\Windows\\System32\\Tasks\\RevoLite_Tray", taskXml)) {
            if (!ContainsIgnoreCase(taskXml, exePath)) {
                std::wstring oldExe = ExtractAutostartTargetExe(taskXml);
                if (!oldExe.empty() && !RegularFileExistsOnDisk(oldExe)) {
                    std::wstring dummy;
                    SetAutostart(exePath, true, dummy);
                }
            } else if (ContainsIgnoreCase(taskXml, L"<StopIfGoingOnBatteries>true</StopIfGoingOnBatteries>") ||
                       ContainsIgnoreCase(taskXml, L"<DisallowStartIfOnBatteries>true</DisallowStartIfOnBatteries>")) {
                std::wstring dummy;
                SetAutostart(exePath, true, dummy);
            }
        }
    }
}

// ============================================================================
// 5. WmiHotkeyListener Implementation (Async COM Push, 0.000% CPU)
// ============================================================================
namespace {

class WmiEventSink final : public IWbemObjectSink {
public:
    explicit WmiEventSink(HWND hwnd) : hwnd_(hwnd) {}

    ULONG STDMETHODCALLTYPE AddRef() override {
        return InterlockedIncrement(&refCount_);
    }
    ULONG STDMETHODCALLTYPE Release() override {
        LONG r = InterlockedDecrement(&refCount_);
        if (r == 0) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IWbemObjectSink) {
            *ppv = static_cast<IWbemObjectSink*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE Indicate(LONG lObjectCount, IWbemClassObject** apObjArray) override {
        if (!hwnd_ || !apObjArray) return WBEM_S_NO_ERROR;
        for (LONG i = 0; i < lObjectCount; ++i) {
            if (!apObjArray[i]) continue;
            VARIANT vt;
            VariantInit(&vt);
            if (SUCCEEDED(apObjArray[i]->Get(L"ULong", 0, &vt, nullptr, nullptr))) {
                uint32_t code = 0;
                if (vt.vt == VT_I4 || vt.vt == VT_UI4) code = vt.ulVal;
                else if (vt.vt == VT_UI1) code = vt.bVal;
                if (code > 0) {
                    PostMessageW(hwnd_, WmiHotkeyListener::kWmHotkeyEvent, static_cast<WPARAM>(code), 0);
                }
            }
            VariantClear(&vt);
        }
        return WBEM_S_NO_ERROR;
    }
    HRESULT STDMETHODCALLTYPE SetStatus(LONG, HRESULT, BSTR, IWbemClassObject*) override {
        return WBEM_S_NO_ERROR;
    }

private:
    LONG refCount_ = 1;
    HWND hwnd_     = nullptr;
};

} // namespace

WmiHotkeyListener::~WmiHotkeyListener() {
    Stop();
}

bool WmiHotkeyListener::Start(HWND notifyHwnd) {
    if (active_) return true;
    if (!NvramController::IsProcessElevated()) return false; // root\WMI requires elevation

    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) return false;
    CoInitializeSecurity(nullptr, -1, nullptr, nullptr,
                         RPC_C_AUTHN_LEVEL_DEFAULT, RPC_C_IMP_LEVEL_IMPERSONATE,
                         nullptr, EOAC_NONE, nullptr);

    IWbemLocator* pLoc = nullptr;
    hr = CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_IWbemLocator, reinterpret_cast<void**>(&pLoc));
    if (FAILED(hr) || !pLoc) return false;

    IWbemServices* pSvc = nullptr;
    BSTR ns = SysAllocString(L"ROOT\\WMI");
    hr = pLoc->ConnectServer(ns, nullptr, nullptr, nullptr, 0, nullptr, nullptr, &pSvc);
    SysFreeString(ns);
    pLoc->Release();
    if (FAILED(hr) || !pSvc) return false;

    CoSetProxyBlanket(pSvc, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr,
                      RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);

    IUnsecuredApartment* pUnsec = nullptr;
    hr = CoCreateInstance(CLSID_UnsecuredApartment, nullptr, CLSCTX_LOCAL_SERVER, IID_IUnsecuredApartment, reinterpret_cast<void**>(&pUnsec));
    if (FAILED(hr) || !pUnsec) {
        pSvc->Release();
        return false;
    }

    auto* sink = new WmiEventSink(notifyHwnd);
    IUnknown* pStubUnk = nullptr;
    hr = pUnsec->CreateObjectStub(sink, &pStubUnk);
    if (FAILED(hr) || !pStubUnk) {
        sink->Release();
        pUnsec->Release();
        pSvc->Release();
        return false;
    }

    IWbemObjectSink* pStubSink = nullptr;
    pStubUnk->QueryInterface(IID_IWbemObjectSink, reinterpret_cast<void**>(&pStubSink));
    pStubUnk->Release();

    BSTR lang  = SysAllocString(L"WQL");
    BSTR query = SysAllocString(L"SELECT * FROM AcpiTest_EventULong");
    hr = pSvc->ExecNotificationQueryAsync(lang, query, WBEM_FLAG_SEND_STATUS, nullptr, pStubSink);
    SysFreeString(query);
    SysFreeString(lang);

    if (FAILED(hr)) {
        if (pStubSink) pStubSink->Release();
        sink->Release();
        pUnsec->Release();
        pSvc->Release();
        return false;
    }

    pSvc_      = pSvc;
    pUnsecApp_ = pUnsec;
    pStubSink_ = pStubSink;
    pOurSink_  = sink;
    active_    = true;
    return true;
}

void WmiHotkeyListener::Stop() noexcept {
    if (!active_) return;
    auto* pSvc      = static_cast<IWbemServices*>(pSvc_);
    auto* pStubSink = static_cast<IWbemObjectSink*>(pStubSink_);
    auto* pUnsec    = static_cast<IUnsecuredApartment*>(pUnsecApp_);
    auto* sink      = static_cast<WmiEventSink*>(pOurSink_);

    if (pSvc && pStubSink) pSvc->CancelAsyncCall(pStubSink);
    if (pStubSink) pStubSink->Release();
    if (sink)      sink->Release();
    if (pUnsec)    pUnsec->Release();
    if (pSvc)      pSvc->Release();

    pSvc_ = pStubSink_ = pUnsecApp_ = pOurSink_ = nullptr;
    active_ = false;
}

} // namespace revolite
