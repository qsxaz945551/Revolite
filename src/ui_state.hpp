#pragma once
#include "config_and_cli.hpp"
#include <commctrl.h>
#include <vector>

namespace revolite {

inline constexpr int  kBaseClientW      = 1020;
inline constexpr int  kBaseClientH      = 694;
inline constexpr int  kTabCount         = 5;
inline constexpr int  kUnifiedRadiusDip = 8; // Matches Windows 11 DWMWCP_ROUND 8 DIP window frame corner!

inline constexpr UINT kWmTrayIcon       = WM_APP + 1;
inline constexpr UINT kWmSelectTab      = WM_APP + 2;
inline constexpr UINT kWmSyncPlCoupling = WM_APP + 3;
inline constexpr UINT kWmWakeUpWindow   = WM_APP + 4;
inline constexpr UINT kTimerTelemetry   = 1;
inline constexpr UINT kTimerOcGuard     = 2;
inline constexpr UINT kTimerOsdHide     = 3;
inline constexpr UINT kTimerTrayRetry   = 4;

enum CtrlId : int {
    kTabMain = 90,
    kBtnElevate = 101,

    // Page 0: Overview & Quick Profiles
    kChkQuickBoost = 125, kBtnResetPeaks, kBtnQuickApply, kBtnQuickRefresh,

    // Page 1: CPU, PPM & GPU V/F Cap Fine Tuning (keep IDs 142..169 stable!)
    kCmbProfileSelect = 138,
    kCmbEcMode = 140, kChkFanBoost = 141,
    kEdtPl1 = 142, kSpnPl1 = 143, kEdtPl2 = 144, kSpnPl2 = 145, kEdtPl4 = 146, kSpnPl4 = 147,
    kChkTcc = 148, kEdtTcc = 149, kSpnTcc = 150,
    kEdtCpuMaxMhz = 151, kSpnCpuMaxMhz = 152, kCmbCpuBoost = 153, kEdtCpuEpp = 154, kSpnCpuEpp = 155,
    kChkCtgp = 156, kEdtCtgp = 157, kSpnCtgp = 158, kChkDb = 159, kEdtDb = 160, kSpnDb = 161,
    kEdtCoreOff = 162, kSpnCoreOff = 163, kEdtMaxVolt = 164, kSpnMaxVolt = 165,
    kEdtMemOff = 166, kSpnMemOff = 167, kEdtGpuTemp = 168, kSpnGpuTemp = 169,
    kBtnRestoreDefaultProf = 171, kBtnApplySave = 172,

    // Page 2: BIOS NVRAM Undervolt
    kEdtUndervolt = 180, kSpnUndervolt, kBtnApplyUv,

    // Page 3: EC SingleZone RGB Keyboard & ITE 048D:6008 Coastline RGB Lightbar
    kChkKbEn = 220, kCmbKbEffect, kEdtKbBright, kSpnKbBright,
    kBtnKbPickColor, kBtnKbPresetCyan, kBtnKbPresetWhite, kBtnKbPresetGold, kBtnKbPresetRed,
    kChkLbEn, kCmbLbEffect, kEdtLbBright, kSpnLbBright, kEdtLbSpeed, kSpnLbSpeed,
    kBtnLbPickColor, kBtnLbCopyKbColor,
    kChkLightAutoDc, kBtnApplyLighting,

    // Page 4: Display Refresh, Factory Color Calibration, Daemon Policy & Diagnostics
    kChkCloseTray = 260, kChkAutostart,
    kBtnHz165, kBtnHz40, kChkAutoHzDc,
    kBtnColorOn, kBtnColorOff,
    kBtnRescanEnv, kBtnExportDiag, kBtnOpenDir,

    // Tray Menu
    kMenuShow = 500, kMenuProf0, kMenuProf1, kMenuProf2, kMenuProf3, kMenuFanBoost, kMenuExit
};

enum class FontRole : uint8_t {
    Small = 0,
    Regular,
    Bold,
    Title
};

struct LayoutItem {
    HWND     hwnd         = nullptr;
    HWND     spinHwnd     = nullptr;
    int      lx           = 0;
    int      ly           = 0;
    int      lw           = 0;
    int      lh           = 0;
    bool     stretchRight = false;
    bool     anchorRight  = false;
    FontRole fontRole     = FontRole::Regular;
    bool     isSpinBox    = false;
    int      pageIdx      = -1; // -1 = main window, 0..4 = page index
};

struct AppContext {
    HINSTANCE           hInst = nullptr;
    HANDLE              hInstanceMutex = nullptr;
    ULONG_PTR           gdiplusToken   = 0;
    HWND                hwnd  = nullptr;
    HWND                hTab  = nullptr; // Hidden synced WC_TABCONTROLW for automation compatibility
    HWND                hPage[kTabCount] = {};
    HWND                hOsd  = nullptr;

    HFONT               hSmallFont = nullptr;
    HFONT               hFont      = nullptr;
    HFONT               hBold      = nullptr;
    HFONT               hCardTitle = nullptr;
    HFONT               hValueFont = nullptr;
    HFONT               hTitleFont = nullptr;
    HFONT               hOsdFont   = nullptr;
    HBRUSH              hPageBrush = nullptr;
    HBRUSH              hCardBrush = nullptr;

    int                 dpi              = 96;
    int                 currentTab       = 0;
    int                 hoverTab         = -1;
    int                 hoverProfileCard = -1;
    UINT                wmTaskbarCreated = 0;
    bool                telemetryTimerOn = false;
    bool                trayIconWanted   = false;
    bool                trayIconAdded    = false;
    int                 trayRetryCount   = 0;
    bool                holdsApExist     = false;
    bool                inPlSyncGuard    = false;
    bool                lastAcState      = true;

    RECT                rcTabBar               = {};
    RECT                rcTabItems[kTabCount]  = {};
    RECT                rcPageFrame            = {};
    RECT                rcStatusFrame          = {};
    RECT                rcProfileCards[4]      = {};
    RECT                rcKbSwatch             = {};
    RECT                rcLbSwatch             = {};
    COLORREF            customColors[16]       = {};

    AppPaths            paths;
    AppSettings         cfg;
    EcController        ec;
    NvidiaController    nv;
    CpuSystemMonitor    sysMon;
    WmiHotkeyListener   wmi;
    HardwareIdentity    identity;
    NvramUndervoltState nvramState;
    ConflictState       conflicts;
    LiveTelemetry       lastTele;
    SessionPeaks        peaks;
    DriftReport         drift;
    std::wstring        osdText;
    std::vector<LayoutItem> layoutItems;

    // Header & Bottom Bar
    HWND lblTitle = nullptr, lblHeader = nullptr, btnElevate = nullptr;
    HWND lblStatus = nullptr;

    // Page 0 Controls
    HWND chkQuickBoost = nullptr;

    // Page 1 Controls
    HWND cmbProfSel = nullptr, lblEditTarget = nullptr;
    HWND cmbMode = nullptr, chkBoost = nullptr;
    HWND edtPl1 = nullptr, edtPl2 = nullptr, edtPl4 = nullptr;
    HWND edtTcc = nullptr;
    HWND edtCpuMaxMhz = nullptr, cmbCpuBoost = nullptr, edtCpuEpp = nullptr;
    HWND edtCtgp = nullptr, spnCtgp = nullptr;
    HWND chkDb = nullptr, edtDb = nullptr;
    HWND edtCore = nullptr, edtMaxVolt = nullptr, edtMem = nullptr, edtTemp = nullptr;

    // Page 2 Controls
    HWND edtUv = nullptr, btnUv = nullptr;

    // Page 3 Controls (Lighting)
    HWND chkKbEn = nullptr, cmbKbEff = nullptr, edtKbBright = nullptr;
    HWND chkLbEn = nullptr, cmbLbEff = nullptr, edtLbBright = nullptr, edtLbSpeed = nullptr;
    HWND chkLightAutoDc = nullptr;

    // Page 4 Controls (Display, Color Calibration & Policy)
    HWND chkTray = nullptr, chkAuto = nullptr;
    HWND lblDisplayHz = nullptr, btnHz165 = nullptr, btnHz40 = nullptr, chkAutoHzDc = nullptr;
    HWND lblColorCalib = nullptr, btnColorOn = nullptr, btnColorOff = nullptr;

    int S(int px) const noexcept { return MulDiv(px, dpi, 96); }
    int R() const noexcept { return MulDiv(kUnifiedRadiusDip, dpi, 96); }
};

int  GetWndInt(HWND h, int fallback) noexcept;
void SetWndInt(HWND h, int v) noexcept;
int  QueryWindowDpi(HWND hwnd) noexcept;

// Anti-aliased Unified R=8 Theme Primitives (ui_theme.cpp)
void InitGdiplusTheme(AppContext& app) noexcept;
void ShutdownGdiplusTheme(AppContext& app) noexcept;
void EnableWin11RoundWindowCorners(HWND hwnd) noexcept;
void DrawRoundBoxAa(HDC hdc, const RECT& rc, COLORREF fillCol, COLORREF borderCol, float borderPx, int radiusPx) noexcept;
void InstallRoundedButtonSubclass(HWND hBtn, AppContext* app, bool isPrimary, bool onPageBg) noexcept;
void SetRoundedButtonPrimary(HWND hBtn, bool isPrimary) noexcept;
void InstallRoundedComboSubclass(HWND hCmb, AppContext* app, bool onPageBg) noexcept;
void InstallRoundedUpDownSubclass(HWND hSpn, AppContext* app) noexcept;
void PaintMainWindowChrome(AppContext& app, HDC hdc) noexcept;
int  HitTestSegmentedTab(const AppContext& app, POINT ptMainClient) noexcept;

void RebuildFontsForDpi(AppContext& app, int newDpi);
void DestroyAppGdiObjects(AppContext& app) noexcept;
void BuildTabbedGuiControls(AppContext& app, WNDPROC pageProc);
void RelayoutAllControls(AppContext& app);
void SwitchActiveTab(AppContext& app, int tabIndex) noexcept;
void SyncDbCtgpRange(AppContext& app) noexcept;
void SyncCpuPlCoupling(AppContext& app, int sourceId, bool clampAllBounds) noexcept;

void PopulateEditorFromProfile(AppContext& app, int idx);
void ReadEditorIntoProfile(AppContext& app, PowerProfile& p);
void PopulateLightingControls(AppContext& app);
void ReadLightingControls(AppContext& app, LightingConfig& lt);
void RefreshLiveReadback(AppContext& app, bool refreshConflicts);

void PaintTabPageCards(AppContext& app, int pageIdx, HWND hPage, HDC hdc);
int  HitTestProfileCard(const AppContext& app, POINT ptPageClient) noexcept;
int  HitTestLightingSwatch(const AppContext& app, POINT ptPageClient) noexcept;

} // namespace revolite
