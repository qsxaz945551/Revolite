#pragma once
#include <cstdint>
#include <string>
#include <array>
#include <algorithm>
#include <cmath>

namespace revolite {

// ============================================================================
// 1. Hardware Identity & Compile-Time Safety Constants (MECHREVO GM7MG0M)
// ============================================================================
inline constexpr wchar_t kExpectedBoardProduct[] = L"GM7MG0M";
inline constexpr uint8_t kExpectedProjectId      = 0x0F; // 15 = CML_Gaming
inline constexpr uint8_t kRamFan1p5Mask          = 0x40; // EC 0x078E bit 6
inline constexpr int     kNominalCpuBaseMhz      = 2300; // i7-10875H @ 2.30GHz

// UWACPIDriver.sys (\\.\ACPIDriver) Whitelisted IOCTLs ONLY
inline constexpr uint32_t kIoctlEcRead      = 0x9C40A488u;
inline constexpr uint32_t kIoctlEcWrite     = 0x9C40A48Cu;
inline constexpr uint32_t kIoctlSmapcTable  = 0x9C40A500u;

namespace ec {
    // Read-only telemetry & identity registers
    inline constexpr uint16_t kBatRateLo        = 0x0434; // 1076 (mA LE)
    inline constexpr uint16_t kBatRateHi        = 0x0435; // 1077
    inline constexpr uint16_t kBatVoltLo        = 0x0438; // 1080 (mV LE)
    inline constexpr uint16_t kBatVoltHi        = 0x0439; // 1081
    inline constexpr uint16_t kCpuTemp          = 0x043E;
    inline constexpr uint16_t kGpuTemp          = 0x044F;
    inline constexpr uint16_t kCpuFanRpmHi      = 0x0464; // 1124
    inline constexpr uint16_t kCpuFanRpmLo      = 0x0465; // 1125
    inline constexpr uint16_t kGpuFanRpmLo      = 0x046B; // 1131
    inline constexpr uint16_t kGpuFanRpmHi      = 0x046C; // 1132
    inline constexpr uint16_t kPowerStatus      = 0x0490; // bit 0 = AC online
    inline constexpr uint16_t kProjectId        = 0x0740; // 1856 -> 0x0F
    inline constexpr uint16_t kCpuFanDuty       = 0x075B; // 1883 (/2 = %)
    inline constexpr uint16_t kGpuFanDuty       = 0x075C; // 1884 (/2 = %)
    inline constexpr uint16_t kMirrorTgpOffset  = 0x0788;
    inline constexpr uint16_t kRamFanSupport    = 0x078E; // bit 6 = RamFan1.5
    inline constexpr uint16_t kMirrorDbEnable   = 0x07D4;
    inline constexpr uint16_t kMirrorDbWatts    = 0x07D5;

    // Strictly Whitelisted Transient EC RAM Write Registers (20 bytes total)
    inline constexpr uint16_t kApOem            = 0x0741; // bit0=APExist; bit7=BIOS OC Watchdog (NEVER TOUCH bit7!)
    inline constexpr uint16_t kGpuCtgpDbCtrl    = 0x0743;
    inline constexpr uint16_t kGpuCtgpOffset    = 0x0744;
    inline constexpr uint16_t kGpuDbTppTarget   = 0x0745;
    inline constexpr uint16_t kGpuDbWatts       = 0x0746;
    inline constexpr uint16_t kLightbarCtrl     = 0x0748;
    inline constexpr uint16_t kLightbarRed      = 0x0749;
    inline constexpr uint16_t kLightbarGreen    = 0x074A;
    inline constexpr uint16_t kLightbarBlue     = 0x074B;
    inline constexpr uint16_t kFanModeCtrl      = 0x0751;
    inline constexpr uint16_t kLightTrigger     = 0x0767; // bit1=LightBar, bit5(0x20)=RGBKB, bit7(0x80)=RGBKBRainbow
    inline constexpr uint16_t kRgbKbRed         = 0x0769; // 0..50
    inline constexpr uint16_t kRgbKbGreen       = 0x076A; // 0..50
    inline constexpr uint16_t kRgbKbBlue        = 0x076B; // 0..50
    inline constexpr uint16_t kCpuPl1           = 0x0783;
    inline constexpr uint16_t kCpuPl2           = 0x0784;
    inline constexpr uint16_t kCpuPl4           = 0x0785;
    inline constexpr uint16_t kCpuTccOffset     = 0x0786;
    inline constexpr uint16_t kSingleKblEnable  = 0x078C; // bit1=PowerDisable, bit4=1, bits7..5=Brightness(0..4)
    inline constexpr uint16_t kRgbKbBreath      = 0x07C5; // bits2..0=Breathing(0..4)

    inline constexpr uint8_t kModeByteGaming    = 0x00;
    inline constexpr uint8_t kModeByteOffice    = 0xA0;
    inline constexpr uint8_t kModeByteTurbo     = 0x10;
    inline constexpr uint8_t kFanBoostBit       = 0x40;

    inline constexpr uint32_t kWmiEvtFanBoost   = 167; // 0xA7
    inline constexpr uint32_t kWmiEvtModeSwitch = 176; // 0xB0
}

constexpr bool IsWhitelistedEcWrite(uint16_t addr) noexcept {
    switch (addr) {
        case ec::kApOem:
        case ec::kGpuCtgpDbCtrl:
        case ec::kGpuCtgpOffset:
        case ec::kGpuDbTppTarget:
        case ec::kGpuDbWatts:
        case ec::kLightbarCtrl:
        case ec::kLightbarRed:
        case ec::kLightbarGreen:
        case ec::kLightbarBlue:
        case ec::kFanModeCtrl:
        case ec::kLightTrigger:
        case ec::kRgbKbRed:
        case ec::kRgbKbGreen:
        case ec::kRgbKbBlue:
        case ec::kCpuPl1:
        case ec::kCpuPl2:
        case ec::kCpuPl4:
        case ec::kCpuTccOffset:
        case ec::kSingleKblEnable:
        case ec::kRgbKbBreath:
            return true;
        default:
            return false;
    }
}

namespace nvram {
    inline constexpr wchar_t kUniWillName[] = L"UniWillVariable";
    inline constexpr wchar_t kUniWillGuid[] = L"{9f33f85c-13ca-4fd1-9c4a-96217722c593}";
    inline constexpr size_t  kUniWillSize   = 0xB4; // 180 bytes exact

    inline constexpr size_t kUwOffPowerMode     = 0x2F;
    inline constexpr size_t kUwOffMemOcSwitch   = 0x33;
    inline constexpr size_t kUwOffPosVoltOffset = 0x3A;
    inline constexpr size_t kUwOffOcRecovFlag   = 0x5C;
    inline constexpr size_t kUwOffApExistFlag   = 0x5D;
    inline constexpr size_t kUwOffMemOcSupport  = 0x60;
    inline constexpr size_t kUwOffDisplayMode   = 0x62;
    inline constexpr size_t kUwOffNegVoltOffset = 0x64;
    inline constexpr size_t kUwOffVoltRangeType = 0x66;

    inline constexpr wchar_t kCpuSetupName[] = L"CpuSetup";
    inline constexpr wchar_t kCpuSetupGuid[] = L"{B08F97FF-E6E8-4193-A997-5E9E9B0ADB32}";
    inline constexpr size_t  kCpuSetupSize   = 0x2BB; // 699 bytes exact

    inline constexpr size_t kCsOffCfgLock       = 0x03E;
    inline constexpr size_t kCsOffOcLock        = 0x0DA;
    inline constexpr size_t kCsOffAcLoadline    = 0x10B;
    inline constexpr size_t kCsOffDcLoadline    = 0x10D;
    inline constexpr size_t kCsOffOcFeature     = 0x1B7;
    inline constexpr size_t kCsOffCoreVoltOff   = 0x1BD;
    inline constexpr size_t kCsOffOffsetPrefix  = 0x1BF;
}

namespace limits {
    inline constexpr int kCpuPl1Min        = 25;
    inline constexpr int kCpuPl1Max        = 120;
    inline constexpr int kCpuPl2Min        = 25;
    inline constexpr int kCpuPl2Max        = 120;
    inline constexpr int kCpuPl4Min        = 65;
    inline constexpr int kCpuPl4Max        = 165;
    inline constexpr int kCpuTccMinOffset  = 0;
    inline constexpr int kCpuTccMaxOffset  = 15;
    inline constexpr int kCpuUndervoltMin  = -100;
    inline constexpr int kCpuUndervoltMax  = 0;

    inline constexpr int kCpuMaxFreqMin    = 1500; // MHz (when > 0; 0 = unlimited)
    inline constexpr int kCpuMaxFreqMax    = 5100;
    inline constexpr int kCpuBoostModeMin  = 0;
    inline constexpr int kCpuBoostModeMax  = 4;
    inline constexpr int kCpuEppMin        = 0;
    inline constexpr int kCpuEppMax        = 100;

    inline constexpr int kGpuDefaultTgp    = 80;
    inline constexpr int kGpuBaseTgpMax    = 115; // when DB is ON
    inline constexpr int kGpuFixedTgpMax   = 130; // when DB is OFF
    inline constexpr int kGpuDbMin         = 5;
    inline constexpr int kGpuDbMax         = 15;

    inline constexpr int kGpuCoreOffMin    = -200;
    inline constexpr int kGpuCoreOffMax    = 150;
    inline constexpr int kGpuMaxVoltMin    = 750;  // mV (always active voltage ceiling)
    inline constexpr int kGpuMaxVoltMax    = 1075; // mV
    inline constexpr int kGpuMemOffMin     = -500;
    inline constexpr int kGpuMemOffMax     = 1000;
    inline constexpr int kGpuTempMin       = 75;
    inline constexpr int kGpuTempMax       = 87;
}

enum class ChassisMode : uint8_t {
    Office   = 0, // EC 0xA0
    Balanced = 1, // EC 0x00
    Turbo    = 2  // EC 0x10
};

struct PowerProfile {
    std::wstring name;
    ChassisMode  ecMode          = ChassisMode::Balanced;
    bool         fanBoost        = false;

    // CPU EC Power & Thermal
    int          cpuPl1Watts     = 48;
    int          cpuPl2Watts     = 52;
    int          cpuPl4Watts     = 165;
    bool         cpuTccEnabled   = true;
    int          cpuTccOffset    = 5;

    // Windows Processor Power Management (powrprof.dll)
    int          cpuMaxFreqMhz   = 0;  // 0 = Unlimited, else 1500..5100 MHz
    int          cpuBoostMode    = 2;  // 0=Disabled, 1=Enabled, 2=Aggressive, 3=EfficientEnabled, 4=EfficientAggressive
    int          cpuEppPercent   = 20; // 0..100%

    // GPU EC Power Budget
    bool         gpuCtgpEnabled  = true;
    int          gpuCtgpWatts    = 115;
    bool         gpuDbEnabled    = true;
    int          gpuDbWatts      = 15;

    // GPU NVAPI V/F Curve (Always-Active Max Voltage Cap) + Memory OC + Thermal
    int          gpuCoreOffsetMhz = 60;
    int          gpuMaxVoltMv     = 950; // Always enforced 750..1075 mV
    int          gpuMemOffsetMhz  = 200;
    int          gpuTargetTempC   = 87;

    int EffectiveGpuMaxWatts() const noexcept {
        if (gpuDbEnabled) {
            int base = std::clamp(gpuCtgpWatts, limits::kGpuDefaultTgp, limits::kGpuBaseTgpMax);
            int db   = std::clamp(gpuDbWatts, limits::kGpuDbMin, limits::kGpuDbMax);
            return base + db;
        }
        return std::clamp(gpuCtgpWatts, limits::kGpuDefaultTgp, limits::kGpuFixedTgpMax);
    }

    int TotalSteadyWatts() const noexcept {
        return std::clamp(cpuPl1Watts, limits::kCpuPl1Min, limits::kCpuPl1Max) + EffectiveGpuMaxWatts();
    }

    int TotalPeakWatts() const noexcept {
        int pl2 = std::clamp(cpuPl2Watts, std::max(cpuPl1Watts, limits::kCpuPl2Min), limits::kCpuPl2Max);
        return pl2 + EffectiveGpuMaxWatts();
    }

    void Sanitize() noexcept {
        cpuPl1Watts  = std::clamp(cpuPl1Watts, limits::kCpuPl1Min, limits::kCpuPl1Max);
        cpuPl2Watts  = std::clamp(cpuPl2Watts, std::max(cpuPl1Watts, limits::kCpuPl2Min), limits::kCpuPl2Max);
        cpuPl4Watts  = std::clamp(cpuPl4Watts, std::max(cpuPl2Watts, limits::kCpuPl4Min), limits::kCpuPl4Max);
        cpuTccEnabled= true;
        cpuTccOffset = std::clamp(cpuTccOffset, limits::kCpuTccMinOffset, limits::kCpuTccMaxOffset);

        if (cpuMaxFreqMhz <= 0) cpuMaxFreqMhz = 0;
        else cpuMaxFreqMhz = std::clamp(cpuMaxFreqMhz, limits::kCpuMaxFreqMin, limits::kCpuMaxFreqMax);
        cpuBoostMode  = std::clamp(cpuBoostMode, limits::kCpuBoostModeMin, limits::kCpuBoostModeMax);
        cpuEppPercent = std::clamp(cpuEppPercent, limits::kCpuEppMin, limits::kCpuEppMax);

        gpuDbWatts   = std::clamp(gpuDbWatts, limits::kGpuDbMin, limits::kGpuDbMax);
        const int maxTgp = gpuDbEnabled ? limits::kGpuBaseTgpMax : limits::kGpuFixedTgpMax;
        gpuCtgpWatts = std::clamp(gpuCtgpWatts, limits::kGpuDefaultTgp, maxTgp);
        gpuCtgpEnabled = (gpuCtgpWatts > limits::kGpuDefaultTgp);

        gpuCoreOffsetMhz = std::clamp(gpuCoreOffsetMhz, limits::kGpuCoreOffMin, limits::kGpuCoreOffMax);
        gpuMaxVoltMv     = std::clamp(gpuMaxVoltMv, limits::kGpuMaxVoltMin, limits::kGpuMaxVoltMax);
        gpuMemOffsetMhz  = std::clamp(gpuMemOffsetMhz, limits::kGpuMemOffMin, limits::kGpuMemOffMax);
        gpuTargetTempC   = std::clamp(gpuTargetTempC, limits::kGpuTempMin, limits::kGpuTempMax);
    }
};

struct HardwareIdentity {
    bool         verified          = false;
    std::wstring boardProduct;
    std::wstring biosVersion;
    uint8_t      ecProjectId       = 0;
    uint8_t      ecRamFanReg       = 0;
    uint8_t      smapcDefaultTgp   = 0;
    uint8_t      smapcMaxCtgpOff   = 0;
    uint8_t      smapcMaxDb        = 0;
    uint8_t      smapcMaxPl1       = 0;
    uint8_t      smapcMaxPl2       = 0;
    std::wstring rejectReason;
};

struct LiveTelemetry {
    // EC & System Readback
    bool        ecOnline           = false;
    bool        acOnline           = true;
    uint8_t     rawApOem           = 0;
    uint8_t     rawFanMode         = 0;
    ChassisMode activeMode         = ChassisMode::Balanced;
    bool        fanBoostActive     = false;

    // CPU Live Metrics (APERF/MPERF true MHz + RAPL Power + Usage)
    int         cpuTempC           = 0;
    int         cpuUsagePct        = 0;
    int         cpuFreqMhz         = 0;
    double      cpuPkgPowerW       = 0.0;
    int         cpuFanRpm          = 0;
    int         cpuFanDutyPct      = 0;

    int         ecPl1Watts         = 0;
    int         ecPl2Watts         = 0;
    int         ecPl4Watts         = 0;
    bool        ecTccActive        = false;
    int         ecTccOffset        = 0;

    // Windows PPM Live Readback
    bool        ppmReadable        = false;
    int         ppmMaxFreqMhz      = 0;
    int         ppmBoostMode       = 2;
    int         ppmEppPercent      = 0;

    // Memory & Battery
    double      ramUsedGb          = 0.0;
    double      ramTotalGb         = 0.0;
    int         ramUsagePct        = 0;
    int         batPercent         = 100;
    int         batVoltMv          = 0;
    double      batPowerWatts      = 0.0;

    // GPU EC + NVAPI + NVML Readback
    int         gpuTempEcC         = 0;
    int         gpuFanRpm          = 0;
    int         gpuFanDutyPct      = 0;
    uint8_t     ecGpuCtrl          = 0;
    int         ecGpuCtgpOffset    = 0;
    uint8_t     ecGpuDbFlag        = 0;
    int         ecGpuDbWatts       = 0;

    bool        nvAvailable        = false;
    std::wstring gpuName;
    std::wstring vbiosVersion;
    int         gpuTempNvC         = 0;
    int         gpuUsagePct        = 0;
    int         vramUsedMb         = 0;
    int         vramTotalMb        = 0;
    int         gpuPstate          = 0;
    uint64_t    gpuThrottleMask    = 0;
    int         gpuLiveVoltMv      = 0;
    double      gpuPowerWatts      = 0.0;
    double      gpuEnforcedLimitW  = 0.0;
    double      gpuDefaultLimitW   = 0.0;
    int         gpuCoreClockMhz    = 0;
    int         gpuMemClockMhz     = 0;
    int         gpuCoreOffsetMhz   = 0; // Active V/F low-mid delta or PState0 delta
    int         gpuMaxVoltCapMv    = 0; // Detected V/F cap mV (0 = uncapped)
    int         gpuMemOffsetMhz    = 0;
    int         gpuThermalTargetC  = 0;

    // Display Refresh Rate
    int         internalDisplayHz  = 0;
    bool        supports40Hz       = false;
    bool        supports165Hz      = false;
    bool        factoryColorActive = false;
    bool        kbHidConnected     = false;
    uint8_t     ecLightbarCtrl     = 0;
};

struct LightingConfig {
    bool     kbEnabled      = true;
    int      kbEffect       = 0; // 0=自定义全彩常亮, 1=彩虹渐变循环, 2=呼吸·红, 3=呼吸·绿, 4=呼吸·蓝, 5=呼吸·青
    int      kbBrightness   = 3; // 1..4 -> EC 0x078C (0x30, 0x50, 0x70, 0x90)
    uint32_t kbColor        = 0x00FFFF00u; // Default Cyan #00FFFF (Win32 COLORREF 0x00BBGGRR)

    bool     lbEnabled      = true;
    int      lbEffect       = 2; // 0=自定义单色常亮, 1=单色呼吸, 2=彩虹波浪流光(默认), 3=彩虹渐变循环, 4=炫彩闪烁, 5=多彩混光
    int      lbBrightness   = 3; // 1..4 -> {8, 22, 36, 50}
    int      lbSpeed        = 2; // 0..4 -> {10, 7, 5, 3, 1}
    uint32_t lbColor        = 0x00FFD400u; // Cyan-Blue COLORREF

    bool     autoOffOnDc    = true;

    void Sanitize() noexcept {
        kbEffect     = std::clamp(kbEffect, 0, 5);
        kbBrightness = std::clamp(kbBrightness, 1, 4);
        lbEffect     = std::clamp(lbEffect, 0, 5);
        lbBrightness = std::clamp(lbBrightness, 1, 4);
        lbSpeed      = std::clamp(lbSpeed, 0, 4);
    }
};

struct SessionPeaks {
    int    maxCpuTempC   = 0;
    double maxCpuPowerW  = 0.0;
    int    maxGpuTempC   = 0;
    double maxGpuPowerW  = 0.0;

    void Update(const LiveTelemetry& t) noexcept {
        if (t.cpuTempC > maxCpuTempC) maxCpuTempC = t.cpuTempC;
        if (t.cpuPkgPowerW > maxCpuPowerW) maxCpuPowerW = t.cpuPkgPowerW;
        int gt = t.nvAvailable ? t.gpuTempNvC : t.gpuTempEcC;
        if (gt > maxGpuTempC) maxGpuTempC = gt;
        if (t.gpuPowerWatts > maxGpuPowerW) maxGpuPowerW = t.gpuPowerWatts;
    }
    void Reset() noexcept { *this = SessionPeaks{}; }
};

struct NvramUndervoltState {
    bool         isElevated        = false;
    bool         readable          = false;
    bool         csRuntimeReadable = false;
    std::wstring statusMessage;

    uint8_t      csOcFeature       = 0;
    uint8_t      csOcLock          = 0;
    uint8_t      csCfgLock         = 0;
    uint16_t     csAcLoadline      = 0;
    uint16_t     csDcLoadline      = 0;
    int          csEffectiveMv     = 0;

    int          uwSavedMv         = 0;
    uint8_t      uwApExistFlag     = 0;
    uint8_t      uwRecoveryFlag    = 0;
    uint8_t      uwMemOcSwitch     = 0;
    uint8_t      uwMuxDisplayMode  = 0;
};

// Persisted snapshot of what RevoLite last wrote -> detects external overwrites / resets!
struct ExpectedAppliedState {
    bool        hasBaseline        = false;
    int         profileIndex       = 2;
    ChassisMode ecMode             = ChassisMode::Balanced;
    bool        fanBoost           = false;
    int         pl1Watts           = 45;
    int         pl2Watts           = 60;
    bool        tccEnabled         = false;
    int         tccOffset          = 5;
    int         cpuMaxFreqMhz      = 0;
    int         cpuBoostMode       = 2;
    int         cpuEppPercent      = 20;
    int         gpuExpectedLimitW  = 130;
    int         gpuCoreOffsetMhz   = 60;
    int         gpuMaxVoltMv       = 950;
    int         gpuMemOffsetMhz    = 200;
    bool        hasBiosUvBaseline  = false;
    int         biosUndervoltMv    = -80;
};

struct DriftReport {
    bool modeDrifted      = false;
    bool cpuPlDrifted     = false;
    bool cpuPpmDrifted    = false;
    bool biosUvDrifted    = false;
    bool gpuPowerDrifted  = false;
    bool gpuCoreVfDrifted = false;
    bool gpuMemDrifted    = false;
    int  totalDriftCount  = 0;

    static DriftReport Evaluate(const ExpectedAppliedState& exp,
                                const LiveTelemetry& t,
                                const NvramUndervoltState& nv) noexcept {
        DriftReport d;
        if (!exp.hasBaseline) return d;

        if (t.ecOnline) {
            d.modeDrifted = (t.activeMode != exp.ecMode) || (t.fanBoostActive != exp.fanBoost);
            if (t.acOnline) {
                d.cpuPlDrifted = (t.ecPl1Watts != exp.pl1Watts) || (t.ecPl2Watts != exp.pl2Watts) ||
                                 (t.ecTccActive != exp.tccEnabled) ||
                                 (exp.tccEnabled && t.ecTccOffset != exp.tccOffset);
            }
        }
        if (t.ppmReadable) {
            bool expBoostOn  = (exp.cpuBoostMode != 0);
            bool liveBoostOn = (t.ppmBoostMode != 0);
            d.cpuPpmDrifted = (std::abs(t.ppmMaxFreqMhz - exp.cpuMaxFreqMhz) > 25) ||
                              (liveBoostOn != expBoostOn) ||
                              (std::abs(t.ppmEppPercent - exp.cpuEppPercent) > 2);
        }
        if (exp.hasBiosUvBaseline && nv.readable) {
            d.biosUvDrifted = (nv.csEffectiveMv != exp.biosUndervoltMv) || (nv.csOcFeature == 0);
        }
        if (t.nvAvailable) {
            if (t.acOnline && t.gpuEnforcedLimitW > 1.0) {
                d.gpuPowerDrifted = (std::abs(static_cast<int>(std::lround(t.gpuEnforcedLimitW)) - exp.gpuExpectedLimitW) > 3);
            }
            // Allow +-12.5 mV step quantization on NVIDIA VF table anchors & +-8 MHz clock step quantization
            bool capMismatch = (exp.gpuMaxVoltMv > 0) &&
                               (t.gpuMaxVoltCapMv == 0 || std::abs(t.gpuMaxVoltCapMv - exp.gpuMaxVoltMv) > 15);
            bool offMismatch = std::abs(t.gpuCoreOffsetMhz - exp.gpuCoreOffsetMhz) > 10;
            d.gpuCoreVfDrifted = capMismatch || offMismatch;
            d.gpuMemDrifted    = (std::abs(t.gpuMemOffsetMhz - exp.gpuMemOffsetMhz) > 5);
        }

        d.totalDriftCount = (d.modeDrifted ? 1 : 0) + (d.cpuPlDrifted ? 1 : 0) +
                            (d.cpuPpmDrifted ? 1 : 0) + (d.biosUvDrifted ? 1 : 0) +
                            (d.gpuPowerDrifted ? 1 : 0) + (d.gpuCoreVfDrifted ? 1 : 0) +
                            (d.gpuMemDrifted ? 1 : 0);
        return d;
    }
};

struct ConflictState {
    bool thirdPartyTunerRunning = false;
    bool ring0NoiseRunning      = false;
    std::wstring detailSummary;
};

} // namespace revolite
