#include "config_and_cli.hpp"
#include <cstdio>
#include <cwchar>

namespace revolite {

namespace {

void EnsureUtf16LeBomFile(const std::wstring& path) noexcept {
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) return;
    HANDLE hf = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf != INVALID_HANDLE_VALUE) {
        const uint8_t bom[2] = { 0xFFu, 0xFEu };
        DWORD wr = 0;
        WriteFile(hf, bom, 2, &wr, nullptr);
        CloseHandle(hf);
    }
}

} // namespace

AppPaths ResolveAppPaths() {
    AppPaths p;
    wchar_t buf[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    p.exePath = buf;
    size_t slash = p.exePath.find_last_of(L"\\/");
    p.baseDir = (slash != std::wstring::npos) ? p.exePath.substr(0, slash) : L".";
    p.iniPath     = p.baseDir + L"\\RevoLite.ini";
    p.backupDir   = p.baseDir + L"\\backups";
    p.ocGuardPath = p.baseDir + L"\\RevoLite.oc-guard";
    return p;
}

const wchar_t* CanonicalProfileName(int index) noexcept {
    switch (std::clamp(index, 0, 3)) {
    case 0:  return L"1 · 静音轻娱";
    case 1:  return L"2 · 能效竞技";
    case 2:  return L"3 · 均衡甜点";
    default: return L"4 · 狂暴满血";
    }
}

PowerProfile MakeFactoryProfile(int index) {
    switch (index) {
    case 0:
        // [0] ~140W Silent Daily & Light Gaming (merged Tier 1+2): 0xA0 Fan, 40/45W, TCC=10(90C), Boost=On(3.8GHz), EPP=55%, GPU 85+10W DB, +60MHz @ 875mV
        return {
            CanonicalProfileName(0), ChassisMode::Office, false,
            40, 45, 135, true, 10,
            3800, 2, 55,
            true, 85, true, 10,
            60, 875, 0, 85
        };
    case 1:
        // [1] ~169W Cool Esports (based on Tier 3): 52/56W, TCC=5(95C), Boost=On, Unlimited, EPP=35%, GPU 103+10W DB (113W), +60MHz @ 900mV
        return {
            CanonicalProfileName(1), ChassisMode::Balanced, false,
            52, 56, 165, true, 5,
            0, 2, 35,
            true, 103, true, 10,
            60, 900, 0, 87
        };
    case 2:
        // [2] ~184W Sweet-Spot: 50/54W, TCC=5(95C), Boost=On(2), Unlimited, EPP=35%, GPU 115+15W DB (130W), +60MHz @ 950mV, Mem 0
        return {
            CanonicalProfileName(2), ChassisMode::Balanced, false,
            50, 54, 165, true, 5,
            0, 2, 35,
            true, 115, true, 15,
            60, 950, 0, 87
        };
    default:
        // [3] ~192W Smart Full Turbo: 58/62W, TCC=5(95C), Boost=On(2), Unlimited, EPP=0%, GPU 115+15W DB, +60MHz @ 950mV, Mem 0
        return {
            CanonicalProfileName(3), ChassisMode::Turbo, false,
            58, 62, 165, true, 5,
            0, 2, 0,
            true, 115, true, 15,
            60, 950, 0, 87
        };
    }
}

void InitDefaultSettings(AppSettings& cfg) {
    cfg.activeProfile      = 2;
    cfg.closeToTray        = true;
    cfg.autoLowRefreshOnDc = true;
    cfg.lighting           = {};
    cfg.lastApplied        = {};
    for (int i = 0; i < 4; ++i) {
        cfg.profiles[i] = MakeFactoryProfile(i);
    }
}

std::vector<int> ComputeFlattenedVfDeltas(const std::vector<int>& stockFreqsMhz,
                                          const std::vector<int>& anchorVoltsMv,
                                          int coreOffsetMhz,
                                          int maxVoltMv) {
    const size_t n = std::min(stockFreqsMhz.size(), anchorVoltsMv.size());
    std::vector<int> deltas(n, 0);
    if (n < 2) return deltas;

    coreOffsetMhz = std::clamp(coreOffsetMhz, limits::kGpuCoreOffMin, limits::kGpuCoreOffMax);
    maxVoltMv     = std::clamp(maxVoltMv, limits::kGpuMaxVoltMin, limits::kGpuMaxVoltMax);

    size_t capIdx = 1;
    int minDiff = 999999;
    for (size_t i = 1; i < n; ++i) {
        int diff = std::abs(anchorVoltsMv[i] - maxVoltMv);
        if (diff < minDiff) {
            minDiff = diff;
            capIdx  = i;
        }
    }

    const int targetCapFreq = std::max(stockFreqsMhz[0], stockFreqsMhz[capIdx] + coreOffsetMhz);
    int prevEff = stockFreqsMhz[0];

    for (size_t i = 1; i < n; ++i) {
        const int stock = stockFreqsMhz[i];
        int eff = targetCapFreq;
        if (i <= capIdx) {
            eff = std::clamp(stock + coreOffsetMhz, prevEff, targetCapFreq);
        }
        deltas[i] = std::clamp(eff - stock, -1500, 1000);
        prevEff   = stock + deltas[i];
    }
    return deltas;
}

void LoadSettings(const std::wstring& ini, AppSettings& cfg) {
    InitDefaultSettings(cfg);
    if (GetFileAttributesW(ini.c_str()) == INVALID_FILE_ATTRIBUTES) {
        SaveSettings(ini, cfg);
        return;
    }

    int schema = GetPrivateProfileIntW(L"General", L"ConfigSchema", 0, ini.c_str());
    if (schema < kCurrentConfigSchema) {
        cfg.closeToTray        = GetPrivateProfileIntW(L"General", L"CloseToTray", 1, ini.c_str()) != 0;
        cfg.autoLowRefreshOnDc = GetPrivateProfileIntW(L"General", L"AutoLowRefreshOnDc", 1, ini.c_str()) != 0;
        cfg.activeProfile      = std::clamp<int>(GetPrivateProfileIntW(L"General", L"ActiveProfile", 2, ini.c_str()), 0, 3);
        auto& lt = cfg.lighting;
        lt.kbEnabled           = GetPrivateProfileIntW(L"Lighting", L"KbEn", 1, ini.c_str()) != 0;
        lt.kbEffect            = GetPrivateProfileIntW(L"Lighting", L"KbEff", 0, ini.c_str());
        lt.kbBrightness        = GetPrivateProfileIntW(L"Lighting", L"KbBright", 3, ini.c_str());
        lt.kbColor             = static_cast<uint32_t>(GetPrivateProfileIntW(L"Lighting", L"KbColor", static_cast<int>(lt.kbColor), ini.c_str()));
        lt.lbEnabled           = GetPrivateProfileIntW(L"Lighting", L"LbEn", 1, ini.c_str()) != 0;
        lt.lbEffect            = GetPrivateProfileIntW(L"Lighting", L"LbEff", 2, ini.c_str());
        lt.lbBrightness        = GetPrivateProfileIntW(L"Lighting", L"LbBright", 3, ini.c_str());
        lt.lbSpeed             = GetPrivateProfileIntW(L"Lighting", L"LbSpeed", 2, ini.c_str());
        lt.lbColor             = static_cast<uint32_t>(GetPrivateProfileIntW(L"Lighting", L"LbColor", static_cast<int>(lt.lbColor), ini.c_str()));
        lt.autoOffOnDc         = GetPrivateProfileIntW(L"Lighting", L"AutoOffDc", 1, ini.c_str()) != 0;
        lt.Sanitize();
        DeleteFileW(ini.c_str());
        SaveSettings(ini, cfg);
        return;
    }

    cfg.activeProfile      = std::clamp<int>(GetPrivateProfileIntW(L"General", L"ActiveProfile", 2, ini.c_str()), 0, 3);
    cfg.closeToTray        = GetPrivateProfileIntW(L"General", L"CloseToTray", 1, ini.c_str()) != 0;
    cfg.autoLowRefreshOnDc = GetPrivateProfileIntW(L"General", L"AutoLowRefreshOnDc", 1, ini.c_str()) != 0;

    for (int i = 0; i < 4; ++i) {
        wchar_t sec[32];
        swprintf(sec, 32, L"Profile%d", i);
        auto& p = cfg.profiles[i];

        p.name             = CanonicalProfileName(i);

        int modeInt        = GetPrivateProfileIntW(sec, L"Mode", static_cast<int>(p.ecMode), ini.c_str());
        p.ecMode           = static_cast<ChassisMode>(std::clamp(modeInt, 0, 2));
        p.fanBoost         = GetPrivateProfileIntW(sec, L"FanBoost", p.fanBoost ? 1 : 0, ini.c_str()) != 0;
        p.cpuPl1Watts      = GetPrivateProfileIntW(sec, L"PL1", p.cpuPl1Watts, ini.c_str());
        p.cpuPl2Watts      = GetPrivateProfileIntW(sec, L"PL2", p.cpuPl2Watts, ini.c_str());
        p.cpuPl4Watts      = GetPrivateProfileIntW(sec, L"PL4", p.cpuPl4Watts, ini.c_str());
        p.cpuTccEnabled    = true;
        p.cpuTccOffset     = GetPrivateProfileIntW(sec, L"TccOff", p.cpuTccOffset, ini.c_str());
        p.cpuMaxFreqMhz    = GetPrivateProfileIntW(sec, L"CpuMaxMhz", p.cpuMaxFreqMhz, ini.c_str());
        p.cpuBoostMode     = GetPrivateProfileIntW(sec, L"CpuBoost", p.cpuBoostMode, ini.c_str());
        p.cpuEppPercent    = GetPrivateProfileIntW(sec, L"CpuEpp", p.cpuEppPercent, ini.c_str());
        p.gpuCtgpEnabled   = GetPrivateProfileIntW(sec, L"CtgpEn", p.gpuCtgpEnabled ? 1 : 0, ini.c_str()) != 0;
        p.gpuCtgpWatts     = GetPrivateProfileIntW(sec, L"CtgpW", p.gpuCtgpWatts, ini.c_str());
        p.gpuDbEnabled     = GetPrivateProfileIntW(sec, L"DbEn", p.gpuDbEnabled ? 1 : 0, ini.c_str()) != 0;
        p.gpuDbWatts       = GetPrivateProfileIntW(sec, L"DbW", p.gpuDbWatts, ini.c_str());
        p.gpuCoreOffsetMhz = GetPrivateProfileIntW(sec, L"CoreOff", p.gpuCoreOffsetMhz, ini.c_str());
        p.gpuMaxVoltMv     = GetPrivateProfileIntW(sec, L"MaxVoltMv", p.gpuMaxVoltMv, ini.c_str());
        p.gpuMemOffsetMhz  = GetPrivateProfileIntW(sec, L"MemOff", p.gpuMemOffsetMhz, ini.c_str());
        p.gpuTargetTempC   = GetPrivateProfileIntW(sec, L"GpuTemp", p.gpuTargetTempC, ini.c_str());
        p.Sanitize();
    }

    auto& la = cfg.lastApplied;
    la.hasBaseline       = GetPrivateProfileIntW(L"LastApplied", L"Valid", 0, ini.c_str()) != 0;
    la.profileIndex      = std::clamp<int>(GetPrivateProfileIntW(L"LastApplied", L"ProfileIdx", cfg.activeProfile, ini.c_str()), 0, 3);
    la.ecMode            = static_cast<ChassisMode>(std::clamp<int>(GetPrivateProfileIntW(L"LastApplied", L"Mode", 1, ini.c_str()), 0, 2));
    la.fanBoost          = GetPrivateProfileIntW(L"LastApplied", L"FanBoost", 0, ini.c_str()) != 0;
    la.pl1Watts          = GetPrivateProfileIntW(L"LastApplied", L"PL1", 45, ini.c_str());
    la.pl2Watts          = GetPrivateProfileIntW(L"LastApplied", L"PL2", 60, ini.c_str());
    la.tccEnabled        = GetPrivateProfileIntW(L"LastApplied", L"TccEn", 0, ini.c_str()) != 0;
    la.tccOffset         = GetPrivateProfileIntW(L"LastApplied", L"TccOff", 5, ini.c_str());
    la.cpuMaxFreqMhz     = GetPrivateProfileIntW(L"LastApplied", L"CpuMaxMhz", 0, ini.c_str());
    la.cpuBoostMode      = GetPrivateProfileIntW(L"LastApplied", L"CpuBoost", 2, ini.c_str());
    la.cpuEppPercent     = GetPrivateProfileIntW(L"LastApplied", L"CpuEpp", 20, ini.c_str());
    la.gpuExpectedLimitW = GetPrivateProfileIntW(L"LastApplied", L"GpuLimW", 130, ini.c_str());
    la.gpuCoreOffsetMhz  = GetPrivateProfileIntW(L"LastApplied", L"CoreOff", 60, ini.c_str());
    la.gpuMaxVoltMv      = GetPrivateProfileIntW(L"LastApplied", L"MaxVoltMv", 950, ini.c_str());
    la.gpuMemOffsetMhz   = GetPrivateProfileIntW(L"LastApplied", L"MemOff", 200, ini.c_str());
    la.hasBiosUvBaseline = GetPrivateProfileIntW(L"LastApplied", L"HasBiosUv", 0, ini.c_str()) != 0;
    la.biosUndervoltMv   = GetPrivateProfileIntW(L"LastApplied", L"BiosUvMv", -80, ini.c_str());

    auto& lt = cfg.lighting;
    lt.kbEnabled       = GetPrivateProfileIntW(L"Lighting", L"KbEn", 1, ini.c_str()) != 0;
    lt.kbEffect        = GetPrivateProfileIntW(L"Lighting", L"KbEff", 0, ini.c_str());
    lt.kbBrightness    = GetPrivateProfileIntW(L"Lighting", L"KbBright", 3, ini.c_str());
    lt.kbColor         = static_cast<uint32_t>(GetPrivateProfileIntW(L"Lighting", L"KbColor", static_cast<int>(lt.kbColor), ini.c_str()));
    lt.lbEnabled       = GetPrivateProfileIntW(L"Lighting", L"LbEn", 1, ini.c_str()) != 0;
    lt.lbEffect        = GetPrivateProfileIntW(L"Lighting", L"LbEff", 2, ini.c_str());
    lt.lbBrightness    = GetPrivateProfileIntW(L"Lighting", L"LbBright", 3, ini.c_str());
    lt.lbSpeed         = GetPrivateProfileIntW(L"Lighting", L"LbSpeed", 2, ini.c_str());
    lt.lbColor         = static_cast<uint32_t>(GetPrivateProfileIntW(L"Lighting", L"LbColor", static_cast<int>(lt.lbColor), ini.c_str()));
    lt.autoOffOnDc     = GetPrivateProfileIntW(L"Lighting", L"AutoOffDc", 1, ini.c_str()) != 0;
    lt.Sanitize();
}

void SaveSettings(const std::wstring& ini, const AppSettings& cfg) {
    EnsureUtf16LeBomFile(ini);
    auto putInt = [&](const wchar_t* sec, const wchar_t* key, int v) {
        wchar_t b[32];
        swprintf(b, 32, L"%d", v);
        WritePrivateProfileStringW(sec, key, b, ini.c_str());
    };
    putInt(L"General", L"ConfigSchema", kCurrentConfigSchema);
    putInt(L"General", L"ActiveProfile", cfg.activeProfile);
    putInt(L"General", L"CloseToTray", cfg.closeToTray ? 1 : 0);
    putInt(L"General", L"AutoLowRefreshOnDc", cfg.autoLowRefreshOnDc ? 1 : 0);

    for (int i = 0; i < 4; ++i) {
        wchar_t sec[32];
        swprintf(sec, 32, L"Profile%d", i);
        PowerProfile p = cfg.profiles[i];
        p.Sanitize();
        WritePrivateProfileStringW(sec, L"Name", p.name.c_str(), ini.c_str());
        putInt(sec, L"Mode",      static_cast<int>(p.ecMode));
        putInt(sec, L"FanBoost",  p.fanBoost ? 1 : 0);
        putInt(sec, L"PL1",       p.cpuPl1Watts);
        putInt(sec, L"PL2",       p.cpuPl2Watts);
        putInt(sec, L"PL4",       p.cpuPl4Watts);
        putInt(sec, L"TccEn",     p.cpuTccEnabled ? 1 : 0);
        putInt(sec, L"TccOff",    p.cpuTccOffset);
        putInt(sec, L"CpuMaxMhz", p.cpuMaxFreqMhz);
        putInt(sec, L"CpuBoost",  p.cpuBoostMode);
        putInt(sec, L"CpuEpp",    p.cpuEppPercent);
        putInt(sec, L"CtgpEn",    p.gpuCtgpEnabled ? 1 : 0);
        putInt(sec, L"CtgpW",     p.gpuCtgpWatts);
        putInt(sec, L"DbEn",      p.gpuDbEnabled ? 1 : 0);
        putInt(sec, L"DbW",       p.gpuDbWatts);
        putInt(sec, L"CoreOff",   p.gpuCoreOffsetMhz);
        putInt(sec, L"MaxVoltMv", p.gpuMaxVoltMv);
        putInt(sec, L"MemOff",    p.gpuMemOffsetMhz);
        putInt(sec, L"GpuTemp",   p.gpuTargetTempC);
    }

    const auto& la = cfg.lastApplied;
    putInt(L"LastApplied", L"Valid",     la.hasBaseline ? 1 : 0);
    putInt(L"LastApplied", L"ProfileIdx",la.profileIndex);
    putInt(L"LastApplied", L"Mode",      static_cast<int>(la.ecMode));
    putInt(L"LastApplied", L"FanBoost",  la.fanBoost ? 1 : 0);
    putInt(L"LastApplied", L"PL1",       la.pl1Watts);
    putInt(L"LastApplied", L"PL2",       la.pl2Watts);
    putInt(L"LastApplied", L"TccEn",     la.tccEnabled ? 1 : 0);
    putInt(L"LastApplied", L"TccOff",    la.tccOffset);
    putInt(L"LastApplied", L"CpuMaxMhz", la.cpuMaxFreqMhz);
    putInt(L"LastApplied", L"CpuBoost",  la.cpuBoostMode);
    putInt(L"LastApplied", L"CpuEpp",    la.cpuEppPercent);
    putInt(L"LastApplied", L"GpuLimW",   la.gpuExpectedLimitW);
    putInt(L"LastApplied", L"CoreOff",   la.gpuCoreOffsetMhz);
    putInt(L"LastApplied", L"MaxVoltMv", la.gpuMaxVoltMv);
    putInt(L"LastApplied", L"MemOff",    la.gpuMemOffsetMhz);
    putInt(L"LastApplied", L"HasBiosUv", la.hasBiosUvBaseline ? 1 : 0);
    putInt(L"LastApplied", L"BiosUvMv",  la.biosUndervoltMv);

    LightingConfig lt = cfg.lighting;
    lt.Sanitize();
    putInt(L"Lighting", L"KbEn",      lt.kbEnabled ? 1 : 0);
    putInt(L"Lighting", L"KbEff",     lt.kbEffect);
    putInt(L"Lighting", L"KbBright",  lt.kbBrightness);
    putInt(L"Lighting", L"KbColor",   static_cast<int>(lt.kbColor));
    putInt(L"Lighting", L"LbEn",      lt.lbEnabled ? 1 : 0);
    putInt(L"Lighting", L"LbEff",     lt.lbEffect);
    putInt(L"Lighting", L"LbBright",  lt.lbBrightness);
    putInt(L"Lighting", L"LbSpeed",   lt.lbSpeed);
    putInt(L"Lighting", L"LbColor",   static_cast<int>(lt.lbColor));
    putInt(L"Lighting", L"AutoOffDc", lt.autoOffOnDc ? 1 : 0);
}

bool HasUncleanOcGuard(const std::wstring& guardPath) noexcept {
    return GetFileAttributesW(guardPath.c_str()) != INVALID_FILE_ATTRIBUTES;
}

void ArmOcGuard(const std::wstring& guardPath) noexcept {
    HANDLE hf = CreateFileW(guardPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf != INVALID_HANDLE_VALUE) {
        const char msg[] = "OC_APPLY_GUARD\n";
        DWORD wr = 0;
        WriteFile(hf, msg, sizeof(msg) - 1, &wr, nullptr);
        CloseHandle(hf);
    }
}

void DisarmOcGuard(const std::wstring& guardPath) noexcept {
    DeleteFileW(guardPath.c_str());
}

bool WriteUtf8File(const std::wstring& path, const std::wstring& text) noexcept {
    std::string utf8;
    if (!text.empty()) {
        int cb = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
        if (cb <= 0) return false;
        utf8.resize(static_cast<size_t>(cb));
        WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), utf8.data(), cb, nullptr, nullptr);
    }

    HANDLE hf = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return false;
    DWORD wr = 0;
    BOOL ok = utf8.empty() ? TRUE : WriteFile(hf, utf8.data(), static_cast<DWORD>(utf8.size()), &wr, nullptr);
    CloseHandle(hf);
    return ok && wr == utf8.size();
}

std::wstring BuildFullStatusReport(const EcController& ec,
                                   const NvidiaController& nv,
                                   CpuSystemMonitor& sysMon,
                                   const HardwareIdentity& id,
                                   const NvramUndervoltState& nvram,
                                   const ConflictState& conflicts) {
    LiveTelemetry t;
    ec.ReadTelemetry(t);
    nv.ReadTelemetry(t);
    sysMon.Sample(t);
    WindowsPpmController::ReadCurrentPolicy(t);
    DisplayRefreshController::ReadInternalPanelState(t);

    const wchar_t* modeStr = (t.activeMode == ChassisMode::Office) ? L"Office (0xA0)"
                           : (t.activeMode == ChassisMode::Turbo)  ? L"Turbo (0x10)"
                                                                   : L"Balanced/Gaming (0x00)";
    wchar_t buf[2560];
    swprintf(buf, 2560,
        L"=== RevoLite v2.6.0 Read-Only Hardware Diagnostic Report ===\r\n"
        L"[Identity]\r\n"
        L"  Verified         : %ls\r\n"
        L"  Board / BIOS     : %ls / %ls\r\n"
        L"  EC ProjectID     : 0x%02X (RamFanReg 0x078E=0x%02X)\r\n"
        L"  SMAPCTable       : PL1Max=%uW, PL2Max=%uW, DefaultTGP=%uW, MaxOffset=+%uW, MaxDB=+%uW\r\n"
        L"\r\n[Environment & Conflicts]\r\n"
        L"  Process Elevated : %ls\r\n"
        L"  3rd-Party Tuner  : %ls\r\n"
        L"  Ring0 Noise Svc  : %ls\r\n"
        L"  Summary          : %ls\r\n"
        L"\r\n[Live CPU, PPM, Memory & Battery]\r\n"
        L"  Power / Mode     : %ls | %ls (0x0751=0x%02X) | FanBoost=%ls\r\n"
        L"  CPU Live         : %d%% | %d MHz | %.1f W | %d°C | Fan %d RPM (%d%%)\r\n"
        L"  CPU EC & PPM     : PL=%d/%d/%dW | TCC=%ls | MaxFreq=%dMHz | BoostMode=%d | EPP=%d%%\r\n"
        L"  Memory & Battery : RAM %.1f/%.1f GB (%d%%) | Bat %d%% (%d mV / %.1f W)\r\n"
        L"\r\n[Live NVIDIA NVAPI + NVML + Display]\r\n"
        L"  GPU / VBIOS      : %ls | %ls\r\n"
        L"  Power & State    : %.1fW / Enforced %.1fW | P%d | %d mV | %d°C (Target %d°C) | Throttle=0x%llX\r\n"
        L"  Usage & Clocks   : GPU %d%% | VRAM %d/%d MB | Core %d MHz (Off %+d, Cap %d mV) | Mem %d MHz (%+d)\r\n"
        L"  Internal Display : %d Hz (Supports 40Hz=%ls, 165Hz=%ls)\r\n"
        L"\r\n[BIOS UEFI NVRAM Undervolt]\r\n"
        L"  Status           : %ls\r\n",
        id.verified ? L"PASS" : L"FAIL",
        id.boardProduct.c_str(), id.biosVersion.c_str(),
        id.ecProjectId, id.ecRamFanReg,
        id.smapcMaxPl1, id.smapcMaxPl2, id.smapcDefaultTgp, id.smapcMaxCtgpOff, id.smapcMaxDb,
        nvram.isElevated ? L"Yes (Admin)" : L"No (Standard User)",
        conflicts.thirdPartyTunerRunning ? L"YES" : L"No",
        conflicts.ring0NoiseRunning ? L"YES" : L"No",
        conflicts.detailSummary.c_str(),
        t.acOnline ? L"AC Online" : L"Battery DC", modeStr, t.rawFanMode, t.fanBoostActive ? L"ON" : L"OFF",
        t.cpuUsagePct, t.cpuFreqMhz, t.cpuPkgPowerW, t.cpuTempC, t.cpuFanRpm, t.cpuFanDutyPct,
        t.ecPl1Watts, t.ecPl2Watts, t.ecPl4Watts, t.ecTccActive ? L"ON" : L"OFF",
        t.ppmMaxFreqMhz, t.ppmBoostMode, t.ppmEppPercent,
        t.ramUsedGb, t.ramTotalGb, t.ramUsagePct, t.batPercent, t.batVoltMv, t.batPowerWatts,
        t.gpuName.c_str(), t.vbiosVersion.c_str(),
        t.gpuPowerWatts, t.gpuEnforcedLimitW, t.gpuPstate, t.gpuLiveVoltMv, t.gpuTempNvC, t.gpuThermalTargetC,
        static_cast<unsigned long long>(t.gpuThrottleMask),
        t.gpuUsagePct, t.vramUsedMb, t.vramTotalMb, t.gpuCoreClockMhz, t.gpuCoreOffsetMhz, t.gpuMaxVoltCapMv,
        t.gpuMemClockMhz, t.gpuMemOffsetMhz,
        t.internalDisplayHz, t.supports40Hz ? L"Yes" : L"No", t.supports165Hz ? L"Yes" : L"No",
        nvram.statusMessage.c_str()
    );
    return std::wstring(buf);
}

} // namespace revolite
