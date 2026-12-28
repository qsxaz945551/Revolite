#include "../src/config_and_cli.hpp"
#include <cstdio>
#include <cstdlib>
#include <set>

using namespace revolite;

#define ASSERT_TRUE(cond, msg) do { \
    if (!(cond)) { \
        std::fprintf(stderr, "[FAIL] Line %d: %s\n", __LINE__, (msg)); \
        return 1; \
    } \
} while (0)

int main() {
    std::printf("=== RevoLite v2.0 C++20 Unit & Safety Invariant Test Suite ===\n");

    // 1. Exhaustive 65,536-address EC Write Firewall
    const std::set<uint16_t> expectedAllowed = {
        0x0741, 0x0743, 0x0744, 0x0745, 0x0746,
        0x0748, 0x0749, 0x074A, 0x074B,
        0x0751, 0x0767,
        0x0769, 0x076A, 0x076B,
        0x0783, 0x0784, 0x0785, 0x0786,
        0x078C, 0x07C5
    };
    size_t allowedCount = 0;
    for (uint32_t a = 0; a <= 0xFFFFu; ++a) {
        const uint16_t addr = static_cast<uint16_t>(a);
        ASSERT_TRUE(IsWhitelistedEcWrite(addr) == (expectedAllowed.count(addr) > 0), "EC whitelist mismatch");
        if (IsWhitelistedEcWrite(addr)) ++allowedCount;
    }
    ASSERT_TRUE(allowedCount == 20, "Exactly 20 EC addresses must be whitelisted");
    std::printf("[PASS] 1. Exhaustive 65,536-address EC write firewall verified.\n");

    // 2. Low-to-High Power Ordering & Empirical Silicon V/F Caps
    AppSettings cfg;
    InitDefaultSettings(cfg);
    ASSERT_TRUE(cfg.activeProfile == 2, "Default active profile must be #2 (~184W sweet spot)");
    ASSERT_TRUE(cfg.profiles[0].ecMode == ChassisMode::Office && cfg.profiles[0].cpuPl1Watts == 40 && cfg.profiles[0].cpuPl2Watts == 45 && cfg.profiles[0].TotalPeakWatts() == 140, "Profile 0 = 0xA0 40/45W (140W)");
    ASSERT_TRUE(cfg.profiles[1].cpuPl1Watts == 52 && cfg.profiles[1].cpuPl2Watts == 56 && cfg.profiles[1].gpuCtgpWatts == 103 && cfg.profiles[1].gpuDbEnabled && cfg.profiles[1].gpuDbWatts == 10 && cfg.profiles[1].gpuMaxVoltMv == 900 && cfg.profiles[1].gpuCoreOffsetMhz == 60 && cfg.profiles[1].TotalPeakWatts() == 169, "Profile 1 = 52/56W + 103+10W @ 900mV (169W)");
    ASSERT_TRUE(cfg.profiles[2].cpuPl1Watts == 50 && cfg.profiles[2].cpuPl2Watts == 54 && cfg.profiles[2].TotalPeakWatts() == 184, "Profile 2 = 50/54W (184W)");
    ASSERT_TRUE(cfg.profiles[3].cpuPl1Watts == 58 && cfg.profiles[3].cpuPl2Watts == 62 && cfg.profiles[3].TotalPeakWatts() == 192, "Profile 3 = 58/62W (192W)");
    std::printf("[PASS] 2. Ascending profiles (140W < 169W < 184W < 192W) & empirical V/F caps verified.\n");

    // 3. V/F 127-Point Flattened Curve Generator Invariants
    {
        std::vector<int> volts, stocks;
        for (int i = 0; i < 127; ++i) {
            int mv = 450 + i * 6;
            int f  = 240 + i * 15;
            volts.push_back(mv);
            stocks.push_back(f);
        }
        auto deltas = ComputeFlattenedVfDeltas(stocks, volts, 60, 950);
        ASSERT_TRUE(deltas.size() == 127 && deltas[0] == 0, "Anchor 0 delta must remain 0");
        int prevEff = stocks[0];
        int topEff  = stocks.back() + deltas.back();
        for (size_t i = 1; i < 127; ++i) {
            int eff = stocks[i] + deltas[i];
            ASSERT_TRUE(eff >= prevEff, "Effective V/F curve must be monotonically non-decreasing");
            if (volts[i] >= 954) {
                ASSERT_TRUE(eff == topEff, "All anchors above maxVoltMv must be strictly flat");
            }
            prevEff = eff;
        }
        std::printf("[PASS] 3. 127-point V/F curve monotonicity & strict horizontal voltage cap verified (top=%d MHz).\n", topEff);
    }

    // 4. State Drift Detection (External Overwrite Highlighting)
    {
        ExpectedAppliedState exp;
        exp.hasBaseline        = true;
        exp.ecMode             = ChassisMode::Balanced;
        exp.fanBoost           = false;
        exp.pl1Watts           = 45;
        exp.pl2Watts           = 60;
        exp.cpuMaxFreqMhz      = 3900;
        exp.cpuBoostMode       = 2;
        exp.cpuEppPercent      = 35;
        exp.gpuExpectedLimitW  = 130;
        exp.gpuCoreOffsetMhz   = 60;
        exp.gpuMaxVoltMv       = 950;
        exp.gpuMemOffsetMhz    = 200;
        exp.hasBiosUvBaseline  = true;
        exp.biosUndervoltMv    = -80;

        LiveTelemetry t;
        t.ecOnline = true; t.acOnline = true;
        t.activeMode = ChassisMode::Balanced; t.fanBoostActive = false;
        t.ecPl1Watts = 45; t.ecPl2Watts = 60;
        t.ppmReadable = true; t.ppmMaxFreqMhz = 3900; t.ppmBoostMode = 2; t.ppmEppPercent = 35;
        t.nvAvailable = true; t.gpuEnforcedLimitW = 130.0;
        t.gpuCoreOffsetMhz = 60; t.gpuMaxVoltCapMv = 950; t.gpuMemOffsetMhz = 200;

        NvramUndervoltState nv;
        nv.readable = true; nv.csOcFeature = 1; nv.csEffectiveMv = -80;

        auto dClean = DriftReport::Evaluate(exp, t, nv);
        ASSERT_TRUE(dClean.totalDriftCount == 0, "Matching state must report 0 drifts");

        // Simulate Windows Power Plan overwritten & GPU V/F curve reset by driver update
        t.ppmMaxFreqMhz   = 0;
        t.gpuMaxVoltCapMv = 0;
        t.gpuCoreOffsetMhz= 0;
        auto dDirty = DriftReport::Evaluate(exp, t, nv);
        ASSERT_TRUE(dDirty.cpuPpmDrifted && dDirty.gpuCoreVfDrifted && dDirty.totalDriftCount == 2,
                    "External PPM & GPU V/F overwrite must trigger exact drift flags");
        std::printf("[PASS] 4. External state drift detection (PPM & V/F reset red-alert) verified.\n");
    }

    // 5. Schema v3 Round-Trip Persistence (including LastApplied & AutoLowRefreshOnDc)
    {
        wchar_t tmpDir[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, tmpDir);
        std::wstring testIni = std::wstring(tmpDir) + L"RevoLite_v2_unit_test.ini";
        DeleteFileW(testIni.c_str());

        AppSettings s1;
        InitDefaultSettings(s1);
        s1.autoLowRefreshOnDc          = false;
        s1.profiles[2].cpuMaxFreqMhz   = 4000;
        s1.profiles[2].gpuMaxVoltMv    = 940;
        s1.lastApplied.hasBaseline     = true;
        s1.lastApplied.gpuMaxVoltMv    = 940;
        s1.lastApplied.cpuMaxFreqMhz   = 4000;
        s1.lighting.kbEffect           = 3;
        s1.lighting.kbColor            = 0x00112233u;
        s1.lighting.lbEffect           = 4;
        SaveSettings(testIni, s1);

        AppSettings s2;
        LoadSettings(testIni, s2);
        ASSERT_TRUE(s2.autoLowRefreshOnDc == false, "AutoLowRefreshOnDc persistence");
        ASSERT_TRUE(s2.profiles[2].cpuMaxFreqMhz == 4000 && s2.profiles[2].gpuMaxVoltMv == 940, "Profile PPM & MaxVolt persistence");
        ASSERT_TRUE(s2.lastApplied.hasBaseline && s2.lastApplied.gpuMaxVoltMv == 940, "LastApplied persistence");
        ASSERT_TRUE(s2.lighting.kbEffect == 3 && s2.lighting.kbColor == 0x00112233u && s2.lighting.lbEffect == 4, "Lighting persistence");
        DeleteFileW(testIni.c_str());
        std::printf("[PASS] 5. ConfigSchema v3 & LastApplied round-trip persistence verified.\n");
    }

    // 6. Autostart Target .exe Extraction for Dual-Directory Safe Guard
    {
        std::wstring runQuoted = L"\"C:\\Program Files\\OEM\\RevoLite\\RevoLite.exe\" --tray";
        ASSERT_TRUE(SystemEnvironment::ExtractAutostartTargetExe(runQuoted) == L"C:\\Program Files\\OEM\\RevoLite\\RevoLite.exe",
                    "Quoted HKCU Run path extraction failed");

        std::wstring runBare = L"C:\\OEM\\RevoLite\\RevoLite.exe --tray";
        ASSERT_TRUE(SystemEnvironment::ExtractAutostartTargetExe(runBare) == L"C:\\OEM\\RevoLite\\RevoLite.exe",
                    "Unquoted HKCU Run path extraction failed");

        std::wstring xmlSample =
            L"<Actions Context=\"Author\">\r\n"
            L"  <Exec>\r\n"
            L"    <Command>\"D:\\Data Development\\R&amp;D\\RevoLite\\RevoLite.exe\"</Command>\r\n"
            L"    <Arguments>--tray</Arguments>\r\n"
            L"  </Exec>\r\n"
            L"</Actions>";
        ASSERT_TRUE(SystemEnvironment::ExtractAutostartTargetExe(xmlSample) == L"D:\\Data Development\\R&D\\RevoLite\\RevoLite.exe",
                    "Task XML <Command> path extraction failed");
        std::printf("[PASS] 6. Dual-directory autostart target .exe parser (Registry & Task XML) verified.\n");
    }

    std::printf("=== ALL RevoLite v2.0 C++20 UNIT TESTS PASSED ===\n");
    return 0;
}
