#pragma once
#include <array>
#include <string>
#include "hardware.hpp"

namespace revolite {

inline constexpr int kCurrentConfigSchema = 8;

// Canonical 4 profile display names used uniformly across Overview, Monitor, Editor, Tray & OSD
const wchar_t* CanonicalProfileName(int index) noexcept;

struct AppSettings {
    int                  activeProfile      = 2;    // Default = [2] 均衡甜点 (~190W)
    bool                 closeToTray        = true;
    bool                 autoLowRefreshOnDc = true; // Auto 40Hz on Battery, 165Hz on AC
    std::array<PowerProfile, 4> profiles;
    LightingConfig       lighting;
    ExpectedAppliedState lastApplied;
};

struct AppPaths {
    std::wstring exePath;
    std::wstring baseDir;
    std::wstring iniPath;
    std::wstring backupDir;
    std::wstring ocGuardPath;
};

AppPaths ResolveAppPaths();
PowerProfile MakeFactoryProfile(int index);
void InitDefaultSettings(AppSettings& cfg);
void LoadSettings(const std::wstring& iniPath, AppSettings& cfg);
void SaveSettings(const std::wstring& iniPath, const AppSettings& cfg);

// Pure testable V/F Flattened Curve Delta Generator (127 anchors)
// Inputs: stockFreqsMhz[0..N-1], anchorVoltsMv[0..N-1], coreOffsetMhz, maxVoltMv (750..1075)
// Outputs: outDeltasMhz[0..N-1] strictly monotonic up to cap, strictly flat beyond cap!
std::vector<int> ComputeFlattenedVfDeltas(const std::vector<int>& stockFreqsMhz,
                                          const std::vector<int>& anchorVoltsMv,
                                          int coreOffsetMhz,
                                          int maxVoltMv);

// 15-second GPU Overclock Crash-Guard
bool HasUncleanOcGuard(const std::wstring& guardPath) noexcept;
void ArmOcGuard(const std::wstring& guardPath) noexcept;
void DisarmOcGuard(const std::wstring& guardPath) noexcept;

// Pure Read-Only Diagnostic Dump (--status)
std::wstring BuildFullStatusReport(const EcController& ec,
                                   const NvidiaController& nv,
                                   CpuSystemMonitor& sysMon,
                                   const HardwareIdentity& id,
                                   const NvramUndervoltState& nvram,
                                   const ConflictState& conflicts);
bool WriteUtf8File(const std::wstring& path, const std::wstring& text) noexcept;

} // namespace revolite
