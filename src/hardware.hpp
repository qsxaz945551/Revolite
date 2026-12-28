#pragma once
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <string>
#include <vector>
#include "protocol.hpp"

namespace revolite {

// ============================================================================
// 1. EC Controller (\\.\ACPIDriver Whitelisted Wrapper + Battery Telemetry)
// ============================================================================
class EcController {
public:
    EcController() = default;
    ~EcController();
    EcController(const EcController&) = delete;
    EcController& operator=(const EcController&) = delete;

    bool Open();
    void Close() noexcept;
    bool IsOpen() const noexcept { return hDevice_ != INVALID_HANDLE_VALUE; }

    bool ReadByte(uint16_t addr, uint8_t& outVal) const noexcept;
    bool ReadSmapcByte(uint8_t index, uint8_t& outVal) const noexcept;

    bool WriteWhitelistedByte(uint16_t addr, uint8_t val, std::wstring* errOut = nullptr) const;
    bool SetApExistBit(bool enable, std::wstring* errOut = nullptr) const;

    HardwareIdentity VerifyIdentity() const;
    void ReadTelemetry(LiveTelemetry& out) const noexcept;
    bool ApplyProfileToEc(const PowerProfile& profile, bool acOnline, std::wstring& logMsg) const;

private:
    HANDLE hDevice_ = INVALID_HANDLE_VALUE;
};

// ============================================================================
// 2. Direct NVIDIA NVAPI (127-Point V/F Voltage Cap + Clocks) + NVML Telemetry
// ============================================================================
class NvidiaController {
public:
    NvidiaController() = default;
    ~NvidiaController();
    NvidiaController(const NvidiaController&) = delete;
    NvidiaController& operator=(const NvidiaController&) = delete;

    bool Initialize();
    void Shutdown() noexcept;
    bool IsAvailable() const noexcept { return initialized_; }

    void ReadTelemetry(LiveTelemetry& out) const noexcept;
    bool ApplyGpuTuning(int coreOffsetMhz, int maxVoltMv, int memOffsetMhz, int targetTempC,
                        std::wstring& logMsg, bool* outNeedElevation = nullptr) const;
    bool ResetClocksToDefault(std::wstring& logMsg) const;

private:
    bool    initialized_            = false;
    HMODULE hNvApi_                 = nullptr;
    HMODULE hNvml_                  = nullptr;
    void*   gpuHandle_              = nullptr;
    void*   nvmlDevice_             = nullptr;

    void* fnQueryInterface_         = nullptr;
    void* fnEnumGpus_               = nullptr;
    void* fnGetFullName_            = nullptr;
    void* fnGetVbiosStr_            = nullptr;
    void* fnGetPstates20_           = nullptr;
    void* fnSetPstates20_           = nullptr;
    void* fnThermalGetInfo_         = nullptr;
    void* fnThermalGetStatus_       = nullptr;
    void* fnThermalSetStatus_       = nullptr;
    void* fnGetClockBoostMask_      = nullptr;
    void* fnGetVfCurveStatus_       = nullptr;
    void* fnGetClockBoostTable_     = nullptr;
    void* fnSetClockBoostTable_     = nullptr;
    void* fnGetVoltDomainsStatus_   = nullptr;

    void* fnNvmlInit_               = nullptr;
    void* fnNvmlShutdown_           = nullptr;
    void* fnNvmlGetDevByIdx_        = nullptr;
    void* fnNvmlGetTemp_            = nullptr;
    void* fnNvmlGetPowerUsage_      = nullptr;
    void* fnNvmlGetEnforcedLimit_   = nullptr;
    void* fnNvmlGetDefaultLimit_    = nullptr;
    void* fnNvmlGetClockInfo_       = nullptr;
    void* fnNvmlGetUtilization_     = nullptr;
    void* fnNvmlGetMemoryInfo_      = nullptr;
    void* fnNvmlGetPerfState_       = nullptr;
    void* fnNvmlGetThrottleReasons_ = nullptr;
};

// ============================================================================
// 3. CPU True Frequency (APERF/MPERF), RAPL Power & RAM Monitor (On-Demand PDH)
// ============================================================================
class CpuSystemMonitor {
public:
    CpuSystemMonitor() = default;
    ~CpuSystemMonitor();

    bool Open();
    void Close() noexcept;
    void Sample(LiveTelemetry& out) noexcept;

private:
    bool     open_          = false;
    HMODULE  hPdh_          = nullptr;
    void*    hQuery_        = nullptr;
    void*    hCtrPerfPct_   = nullptr; // \Processor Information(_Total)\% Processor Performance
    void*    hCtrRaplMw_    = nullptr; // \Energy Meter(RAPL_Package0_PKG)\Power
    uint64_t prevIdle_      = 0;
    uint64_t prevKernel_    = 0;
    uint64_t prevUser_      = 0;

    void* fnPdhOpenQuery_   = nullptr;
    void* fnPdhAddEngCtr_   = nullptr;
    void* fnPdhCollect_     = nullptr;
    void* fnPdhGetFmtVal_   = nullptr;
    void* fnPdhCloseQuery_  = nullptr;
};

// ============================================================================
// 4. Windows Processor Power Policy Controller (powrprof.dll Native)
// ============================================================================
class WindowsPpmController {
public:
    static bool ReadCurrentPolicy(LiveTelemetry& out) noexcept;
    static bool ApplyPolicy(int maxFreqMhz, int boostMode, int eppPercent, std::wstring& logMsg);
};

// ============================================================================
// 5. Internal Laptop Display Refresh Rate & BOE0977 Factory Color Calibration
// ============================================================================
class DisplayRefreshController {
public:
    static void ReadInternalPanelState(LiveTelemetry& out) noexcept;
    static bool SetInternalRefreshRate(int targetHz, bool persistRegistry, std::wstring& logMsg) noexcept;
};

class FactoryColorController {
public:
    static bool EnsureFactoryIcmExtracted(const std::wstring& backupDir, std::wstring& outIcmPath) noexcept;
    static bool IsFactoryCalibrationActive() noexcept;
    static bool SetFactoryCalibration(bool enable, const std::wstring& backupDir, std::wstring& logMsg) noexcept;
};

// ============================================================================
// 6. EC SingleZone RGB Keyboard (0x078C/0x0769..6B) & ITE 048D:6008 Coastline Lightbar
// ============================================================================
class LightingController {
public:
    static bool ReadState(const EcController& ec, LiveTelemetry& out) noexcept;
    static bool ApplyKeyboard(const EcController& ec, const LightingConfig& cfg, bool forceOff, std::wstring& logMsg) noexcept;
    static bool ApplyLightbar(const EcController& ec, const LightingConfig& cfg, bool forceOff, std::wstring& logMsg) noexcept;
    static bool ApplyAll(const EcController& ec, const LightingConfig& cfg, bool acOnline, std::wstring& logMsg) noexcept;
};

// ============================================================================
// 7. UEFI NVRAM Controller & System Environment / Autostart / WMI Hotkeys
// ============================================================================
class NvramController {
public:
    static bool IsProcessElevated() noexcept;
    static NvramUndervoltState ReadState();
    static bool ApplyCpuUndervolt(int targetMv, bool ensureOcFeatureOn,
                                  const std::wstring& backupDir, std::wstring& outMsg);
    static bool EnsureApExistFlag(const std::wstring& backupDir, std::wstring& outMsg);
    static bool EnsureMemOcSwitch(const std::wstring& backupDir, std::wstring& outMsg);
};

class SystemEnvironment {
public:
    static ConflictState InspectConflicts();
    static bool InstallBundledUwAcpiDriver(const std::wstring& baseDir, std::wstring& outMsg);

    // Supports Scheduled Task (/RL HIGHEST, UAC-free silent admin boot) or HKCU Run fallback
    static bool IsAutostartEnabled(const std::wstring& exePath);
    static bool SetAutostart(const std::wstring& exePath, bool enable, std::wstring& errOut);
    static void RepairAutostartPathIfMoved(const std::wstring& exePath) noexcept;
    static std::wstring ExtractAutostartTargetExe(const std::wstring& rawEntryOrXml) noexcept;
};

class WmiHotkeyListener {
public:
    static constexpr UINT kWmHotkeyEvent = WM_APP + 42;

    WmiHotkeyListener() = default;
    ~WmiHotkeyListener();

    bool Start(HWND notifyHwnd);
    void Stop() noexcept;
    bool IsActive() const noexcept { return active_; }

private:
    bool  active_    = false;
    void* pSvc_      = nullptr;
    void* pStubSink_ = nullptr;
    void* pUnsecApp_ = nullptr;
    void* pOurSink_  = nullptr;
};

} // namespace revolite
