#include "ui_state.hpp"
#include <cstdio>
#include <cstdlib>
#include <cwchar>

namespace revolite {

int GetWndInt(HWND h, int fallback) noexcept {
    if (!h) return fallback;
    wchar_t b[32] = {};
    GetWindowTextW(h, b, 31);
    wchar_t* end = nullptr;
    long v = wcstol(b, &end, 10);
    return (end == b) ? fallback : static_cast<int>(v);
}

void SetWndInt(HWND h, int v) noexcept {
    if (!h) return;
    wchar_t b[32];
    swprintf(b, 32, L"%d", v);
    SetWindowTextW(h, b);
}

int QueryWindowDpi(HWND hwnd) noexcept {
    HMODULE hUser = GetModuleHandleW(L"user32.dll");
    if (hUser) {
        using GetDpiFn = UINT (WINAPI*)(HWND);
        auto fn = reinterpret_cast<GetDpiFn>(reinterpret_cast<void*>(GetProcAddress(hUser, "GetDpiForWindow")));
        if (fn && hwnd) {
            UINT d = fn(hwnd);
            if (d >= 96 && d <= 480) return static_cast<int>(d);
        }
    }
    HDC screenDc = GetDC(nullptr);
    int d = screenDc ? GetDeviceCaps(screenDc, LOGPIXELSX) : 96;
    if (screenDc) ReleaseDC(nullptr, screenDc);
    return (d > 0) ? d : 96;
}

void DestroyAppGdiObjects(AppContext& app) noexcept {
    auto del = [](auto& obj) {
        if (obj) { DeleteObject(obj); obj = nullptr; }
    };
    del(app.hSmallFont);
    del(app.hFont);
    del(app.hBold);
    del(app.hCardTitle);
    del(app.hValueFont);
    del(app.hTitleFont);
    del(app.hOsdFont);
    del(app.hPageBrush);
    del(app.hCardBrush);
}

void RebuildFontsForDpi(AppContext& app, int newDpi) {
    app.dpi = std::clamp(newDpi, 96, 480);

    HFONT oldSmall = app.hSmallFont;
    HFONT oldFont  = app.hFont;
    HFONT oldBold  = app.hBold;
    HFONT oldCardT = app.hCardTitle;
    HFONT oldVal   = app.hValueFont;
    HFONT oldTitle = app.hTitleFont;
    HFONT oldOsd   = app.hOsdFont;

    auto mkFont = [&](int px, int weight) {
        return CreateFontW(-app.S(px), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    };

    app.hSmallFont = mkFont(12, FW_NORMAL);
    app.hFont      = mkFont(14, FW_NORMAL);
    app.hBold      = mkFont(14, FW_SEMIBOLD);
    app.hCardTitle = mkFont(16, FW_BOLD);
    app.hValueFont = mkFont(19, FW_BOLD);
    app.hTitleFont = mkFont(18, FW_BOLD);
    app.hOsdFont   = mkFont(16, FW_BOLD);

    if (!app.hPageBrush) app.hPageBrush = CreateSolidBrush(RGB(243, 246, 250));
    if (!app.hCardBrush) app.hCardBrush = CreateSolidBrush(RGB(255, 255, 255));

    if (app.hTab) SendMessageW(app.hTab, WM_SETFONT, reinterpret_cast<WPARAM>(app.hBold), FALSE);
    for (const auto& item : app.layoutItems) {
        if (!item.hwnd) continue;
        HFONT f = app.hFont;
        if (item.fontRole == FontRole::Small) f = app.hSmallFont;
        else if (item.fontRole == FontRole::Bold) f = app.hBold;
        else if (item.fontRole == FontRole::Title) f = app.hTitleFont;
        SendMessageW(item.hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(f), FALSE);
    }

    if (oldSmall) DeleteObject(oldSmall);
    if (oldFont)  DeleteObject(oldFont);
    if (oldBold)  DeleteObject(oldBold);
    if (oldCardT) DeleteObject(oldCardT);
    if (oldVal)   DeleteObject(oldVal);
    if (oldTitle) DeleteObject(oldTitle);
    if (oldOsd)   DeleteObject(oldOsd);
}

void RelayoutAllControls(AppContext& app) {
    if (!app.hwnd || !app.hTab) return;

    RECT rcCli = {};
    GetClientRect(app.hwnd, &rcCli);
    int cliW = std::max<int>(rcCli.right - rcCli.left, app.S(860));
    int cliH = std::max<int>(rcCli.bottom - rcCli.top, app.S(620));

    int curLogW   = MulDiv(cliW, 96, app.dpi);
    int extraLogW = std::max(0, curLogW - kBaseClientW);

    int tabX    = app.S(16);
    int tabY    = app.S(80);
    int tabW    = cliW - app.S(32);
    int tabBarH = app.S(38);
    int statusH = app.S(32);
    int statusY = cliH - statusH - app.S(10);

    // 1. Segmented R=8 Tab Bar geometry
    app.rcTabBar = { tabX, tabY, tabX + tabW, tabY + tabBarH };
    int pad = app.S(4);
    int gap = app.S(6);
    int innerW = (tabW - pad * 2) - gap * (kTabCount - 1);
    int segW   = innerW / kTabCount;
    for (int i = 0; i < kTabCount; ++i) {
        int sx = tabX + pad + i * (segW + gap);
        int sr = (i == kTabCount - 1) ? (tabX + tabW - pad) : (sx + segW);
        app.rcTabItems[i] = { sx, tabY + pad, sr, tabY + tabBarH - pad };
    }

    // Keep hidden native tab control synced for automation query compatibility
    SetWindowPos(app.hTab, nullptr, tabX, tabY, tabW, tabBarH, SWP_NOZORDER | SWP_NOACTIVATE);

    // 2. Rounded Outer Page Frame (R=8) & inset child page container
    int pageFrameTop = tabY + tabBarH + app.S(6);
    int pageFrameBot = std::max(pageFrameTop + app.S(420), statusY - app.S(8));
    app.rcPageFrame  = { tabX, pageFrameTop, tabX + tabW, pageFrameBot };

    int inset = app.S(4);
    RECT rcPage = {
        app.rcPageFrame.left   + inset,
        app.rcPageFrame.top    + inset,
        app.rcPageFrame.right  - inset,
        app.rcPageFrame.bottom - inset
    };
    for (int i = 0; i < kTabCount; ++i) {
        if (app.hPage[i]) {
            SetWindowPos(app.hPage[i], HWND_TOP,
                         rcPage.left, rcPage.top,
                         rcPage.right - rcPage.left, rcPage.bottom - rcPage.top,
                         SWP_NOACTIVATE);
        }
    }

    // 3. Rounded Status Bar Card (R=8) & inset status text label
    app.rcStatusFrame = { tabX, statusY, tabX + tabW, statusY + statusH };
    if (app.lblStatus) {
        SetWindowPos(app.lblStatus, nullptr,
                     tabX + app.S(12), statusY + app.S(5),
                     tabW - app.S(24), statusH - app.S(10),
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }

    // 4. Child controls across header & pages
    for (const auto& it : app.layoutItems) {
        if (!it.hwnd || it.hwnd == app.lblStatus) continue;
        int x = it.lx + (it.anchorRight ? extraLogW : 0);
        int w = it.lw + (it.stretchRight ? extraLogW : 0);

        if (it.isSpinBox) {
            int edtX = app.S(x + 5);
            int edtY = app.S(it.ly + 5);
            int edtW = std::max(app.S(24), app.S(w - 26));
            int edtH = std::max(app.S(16), app.S(it.lh - 10));
            SetWindowPos(it.hwnd, nullptr, edtX, edtY, edtW, edtH, SWP_NOZORDER | SWP_NOACTIVATE);
            if (it.spinHwnd) {
                int spnX = app.S(x + w - 20);
                int spnY = app.S(it.ly + 3);
                int spnW = app.S(16);
                int spnH = std::max(app.S(18), app.S(it.lh - 6));
                SetWindowPos(it.spinHwnd, nullptr, spnX, spnY, spnW, spnH, SWP_NOZORDER | SWP_NOACTIVATE);
            }
            continue;
        }

        wchar_t cls[32] = {};
        GetClassNameW(it.hwnd, cls, 31);
        if (_wcsicmp(cls, L"COMBOBOX") == 0) {
            SendMessageW(it.hwnd, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), app.S(std::max(18, it.lh - 6)));
            SendMessageW(it.hwnd, CB_SETITEMHEIGHT, 0, app.S(22));
            SetWindowPos(it.hwnd, nullptr, app.S(x), app.S(it.ly), app.S(w), app.S(180), SWP_NOZORDER | SWP_NOACTIVATE);
        } else {
            SetWindowPos(it.hwnd, nullptr, app.S(x), app.S(it.ly), app.S(w), app.S(it.lh), SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }

    RedrawWindow(app.hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_FRAME);
}

void SwitchActiveTab(AppContext& app, int tabIndex) noexcept {
    tabIndex = std::clamp(tabIndex, 0, kTabCount - 1);
    app.currentTab = tabIndex;
    if (app.hTab) TabCtrl_SetCurSel(app.hTab, tabIndex);
    for (int i = 0; i < kTabCount; ++i) {
        ShowWindow(app.hPage[i], (i == tabIndex) ? SW_SHOW : SW_HIDE);
        if (i == tabIndex && app.hPage[i]) {
            InvalidateRect(app.hPage[i], nullptr, TRUE);
        }
    }
    if (app.hwnd) InvalidateRect(app.hwnd, &app.rcTabBar, FALSE);
}

void SyncDbCtgpRange(AppContext& app) noexcept {
    if (!app.chkDb || !app.edtCtgp || !app.spnCtgp) return;
    bool dbOn = (SendMessageW(app.chkDb, BM_GETCHECK, 0, 0) == BST_CHECKED);
    int maxTgp = dbOn ? limits::kGpuBaseTgpMax : limits::kGpuFixedTgpMax;
    SendMessageW(app.spnCtgp, UDM_SETRANGE32, static_cast<WPARAM>(limits::kGpuDefaultTgp), static_cast<LPARAM>(maxTgp));
    int curVal = GetWndInt(app.edtCtgp, 115);
    if (curVal > maxTgp) SetWndInt(app.edtCtgp, maxTgp);
    else if (curVal < limits::kGpuDefaultTgp) SetWndInt(app.edtCtgp, limits::kGpuDefaultTgp);
}

void SyncCpuPlCoupling(AppContext& app, int sourceId, bool clampAllBounds) noexcept {
    if (app.inPlSyncGuard || !app.edtPl1 || !app.edtPl2 || !app.edtPl4) return;
    app.inPlSyncGuard = true;

    int pl1 = GetWndInt(app.edtPl1, 48);
    int pl2 = GetWndInt(app.edtPl2, 52);
    int pl4 = GetWndInt(app.edtPl4, 165);

    if (clampAllBounds) {
        pl1 = std::clamp(pl1, limits::kCpuPl1Min, limits::kCpuPl1Max);
        pl2 = std::clamp(pl2, limits::kCpuPl2Min, limits::kCpuPl2Max);
        pl4 = std::clamp(pl4, limits::kCpuPl4Min, limits::kCpuPl4Max);
    }

    if (sourceId == kEdtPl1 || sourceId == kSpnPl1) {
        if (pl1 >= limits::kCpuPl1Min) {
            int cl1 = std::min(pl1, limits::kCpuPl1Max);
            if (cl1 != pl1 && clampAllBounds) pl1 = cl1;
            if (cl1 > pl2) { pl2 = cl1; SetWndInt(app.edtPl2, pl2); }
            if (pl2 > pl4) { pl4 = std::max(pl2, limits::kCpuPl4Min); SetWndInt(app.edtPl4, pl4); }
        }
    } else if (sourceId == kEdtPl2 || sourceId == kSpnPl2) {
        if (pl2 >= limits::kCpuPl2Min) {
            int cl2 = std::min(pl2, limits::kCpuPl2Max);
            if (cl2 < pl1) { pl1 = cl2; SetWndInt(app.edtPl1, pl1); }
            if (cl2 > pl4) { pl4 = std::max(cl2, limits::kCpuPl4Min); SetWndInt(app.edtPl4, pl4); }
        }
    } else if (sourceId == kEdtPl4 || sourceId == kSpnPl4) {
        if (pl4 >= limits::kCpuPl4Min && pl4 < pl2) {
            pl2 = std::min(pl4, limits::kCpuPl2Max);
            SetWndInt(app.edtPl2, pl2);
            if (pl2 < pl1) { pl1 = pl2; SetWndInt(app.edtPl1, pl1); }
        }
    }

    if (clampAllBounds) {
        if (pl2 < pl1) pl2 = pl1;
        if (pl4 < pl2) pl4 = std::max(pl2, limits::kCpuPl4Min);
        SetWndInt(app.edtPl1, pl1);
        SetWndInt(app.edtPl2, pl2);
        SetWndInt(app.edtPl4, pl4);
    }
    app.inPlSyncGuard = false;
}

void PopulateEditorFromProfile(AppContext& app, int idx) {
    idx = std::clamp(idx, 0, 3);
    const auto& p = app.cfg.profiles[idx];

    if (app.cmbProfSel) {
        SendMessageW(app.cmbProfSel, CB_SETCURSEL, static_cast<WPARAM>(idx), 0);
        InvalidateRect(app.cmbProfSel, nullptr, FALSE);
    }
    SendMessageW(app.chkQuickBoost, BM_SETCHECK, p.fanBoost ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(app.cmbMode, CB_SETCURSEL, static_cast<WPARAM>(p.ecMode), 0);
    InvalidateRect(app.cmbMode, nullptr, FALSE);
    SendMessageW(app.chkBoost, BM_SETCHECK, p.fanBoost ? BST_CHECKED : BST_UNCHECKED, 0);

    SetWndInt(app.edtPl1, p.cpuPl1Watts);
    SetWndInt(app.edtPl2, p.cpuPl2Watts);
    SetWndInt(app.edtPl4, p.cpuPl4Watts);
    SetWndInt(app.edtTcc, p.cpuTccOffset);

    SetWndInt(app.edtCpuMaxMhz, p.cpuMaxFreqMhz);
    SendMessageW(app.cmbCpuBoost, CB_SETCURSEL, static_cast<WPARAM>(p.cpuBoostMode == 0 ? 0 : 1), 0);
    InvalidateRect(app.cmbCpuBoost, nullptr, FALSE);
    SetWndInt(app.edtCpuEpp, p.cpuEppPercent);

    SendMessageW(app.chkDb, BM_SETCHECK, p.gpuDbEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
    SyncDbCtgpRange(app);
    SetWndInt(app.edtCtgp, p.gpuCtgpWatts);
    SetWndInt(app.edtDb,   p.gpuDbWatts);

    SetWndInt(app.edtCore,    p.gpuCoreOffsetMhz);
    SetWndInt(app.edtMaxVolt, p.gpuMaxVoltMv);
    SetWndInt(app.edtMem,     p.gpuMemOffsetMhz);
    SetWndInt(app.edtTemp,    p.gpuTargetTempC);

    wchar_t editHdr[256];
    swprintf(editHdr, 256,
             L"预计峰值: ~%dW  (稳态 ~%dW = CPU %dW + GPU %dW @ ≤%dmV)",
             p.TotalPeakWatts(), p.TotalSteadyWatts(), p.cpuPl1Watts, p.EffectiveGpuMaxWatts(), p.gpuMaxVoltMv);
    SetWindowTextW(app.lblEditTarget, editHdr);

    if (app.hPage[0]) InvalidateRect(app.hPage[0], nullptr, FALSE);
}

void ReadEditorIntoProfile(AppContext& app, PowerProfile& p) {
    int sel = static_cast<int>(SendMessageW(app.cmbMode, CB_GETCURSEL, 0, 0));
    p.ecMode           = static_cast<ChassisMode>(std::clamp(sel, 0, 2));
    p.fanBoost         = SendMessageW(app.chkBoost, BM_GETCHECK, 0, 0) == BST_CHECKED;
    p.cpuPl1Watts      = GetWndInt(app.edtPl1, p.cpuPl1Watts);
    p.cpuPl2Watts      = GetWndInt(app.edtPl2, p.cpuPl2Watts);
    p.cpuPl4Watts      = GetWndInt(app.edtPl4, p.cpuPl4Watts);
    p.cpuTccEnabled    = true;
    p.cpuTccOffset     = GetWndInt(app.edtTcc, p.cpuTccOffset);

    p.cpuMaxFreqMhz    = GetWndInt(app.edtCpuMaxMhz, 0);
    int bsel           = static_cast<int>(SendMessageW(app.cmbCpuBoost, CB_GETCURSEL, 0, 0));
    p.cpuBoostMode     = (bsel == 0) ? 0 : 2;
    p.cpuEppPercent    = GetWndInt(app.edtCpuEpp, 35);

    p.gpuDbEnabled     = SendMessageW(app.chkDb, BM_GETCHECK, 0, 0) == BST_CHECKED;
    p.gpuCtgpWatts     = GetWndInt(app.edtCtgp, p.gpuCtgpWatts);
    p.gpuDbWatts       = GetWndInt(app.edtDb,   p.gpuDbWatts);
    p.gpuCtgpEnabled   = (p.gpuCtgpWatts > limits::kGpuDefaultTgp);

    p.gpuCoreOffsetMhz = GetWndInt(app.edtCore,    60);
    p.gpuMaxVoltMv     = GetWndInt(app.edtMaxVolt, 950);
    p.gpuMemOffsetMhz  = GetWndInt(app.edtMem,     0);
    p.gpuTargetTempC   = GetWndInt(app.edtTemp,    87);
    p.Sanitize();
}

void PopulateLightingControls(AppContext& app) {
    const auto& lt = app.cfg.lighting;
    if (app.chkKbEn) SendMessageW(app.chkKbEn, BM_SETCHECK, lt.kbEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
    if (app.cmbKbEff) {
        SendMessageW(app.cmbKbEff, CB_SETCURSEL, static_cast<WPARAM>(lt.kbEffect), 0);
        InvalidateRect(app.cmbKbEff, nullptr, FALSE);
    }
    SetWndInt(app.edtKbBright, lt.kbBrightness);

    if (app.chkLbEn) SendMessageW(app.chkLbEn, BM_SETCHECK, lt.lbEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
    if (app.cmbLbEff) {
        SendMessageW(app.cmbLbEff, CB_SETCURSEL, static_cast<WPARAM>(lt.lbEffect), 0);
        InvalidateRect(app.cmbLbEff, nullptr, FALSE);
    }
    SetWndInt(app.edtLbBright, lt.lbBrightness);
    SetWndInt(app.edtLbSpeed,  lt.lbSpeed);

    if (app.chkLightAutoDc) SendMessageW(app.chkLightAutoDc, BM_SETCHECK, lt.autoOffOnDc ? BST_CHECKED : BST_UNCHECKED, 0);
    if (app.hPage[3]) InvalidateRect(app.hPage[3], nullptr, FALSE);
}

void ReadLightingControls(AppContext& app, LightingConfig& lt) {
    lt.kbEnabled    = SendMessageW(app.chkKbEn, BM_GETCHECK, 0, 0) == BST_CHECKED;
    lt.kbEffect     = std::clamp<int>(static_cast<int>(SendMessageW(app.cmbKbEff, CB_GETCURSEL, 0, 0)), 0, 5);
    lt.kbBrightness = GetWndInt(app.edtKbBright, 3);

    lt.lbEnabled    = SendMessageW(app.chkLbEn, BM_GETCHECK, 0, 0) == BST_CHECKED;
    lt.lbEffect     = std::clamp<int>(static_cast<int>(SendMessageW(app.cmbLbEff, CB_GETCURSEL, 0, 0)), 0, 5);
    lt.lbBrightness = GetWndInt(app.edtLbBright, 3);
    lt.lbSpeed      = GetWndInt(app.edtLbSpeed,  2);

    lt.autoOffOnDc  = SendMessageW(app.chkLightAutoDc, BM_GETCHECK, 0, 0) == BST_CHECKED;
    lt.Sanitize();
}

void RefreshLiveReadback(AppContext& app, bool refreshConflicts) {
    app.nv.Initialize();
    if (refreshConflicts) {
        app.conflicts  = SystemEnvironment::InspectConflicts();
        app.nvramState = NvramController::ReadState();

        wchar_t hdr[256];
        swprintf(hdr, 256, L"硬件指纹：%ls (%ls · BIOS %ls · EC 0x%02X)     权限：%ls     环境：%ls",
                 app.identity.verified ? L"已通过安全锁" : L"只读保护",
                 app.identity.boardProduct.c_str(), app.identity.biosVersion.c_str(), app.identity.ecProjectId,
                 app.nvramState.isElevated ? L"管理员模式" : L"标准模式(点应用自动提权)",
                 !app.ec.IsOpen() ? L"缺少 UWACPIDriver 驱动"
                                  : ((app.conflicts.thirdPartyTunerRunning || app.conflicts.ring0NoiseRunning)
                                     ? L"检测到外部调校工具" : L"纯净独立运行"));
        SetWindowTextW(app.lblHeader, hdr);

        if (app.nvramState.readable) {
            SetWndInt(app.edtUv, app.nvramState.csEffectiveMv);
        }
        EnableWindow(app.btnUv, app.nvramState.readable ? TRUE : FALSE);
        if (app.btnElevate) {
            EnableWindow(app.btnElevate, app.nvramState.isElevated ? FALSE : TRUE);
            SetRoundedButtonPrimary(app.btnElevate, !app.nvramState.isElevated);
        }
    }

    app.lastTele = {};
    app.ec.ReadTelemetry(app.lastTele);
    app.nv.ReadTelemetry(app.lastTele);
    app.sysMon.Sample(app.lastTele);
    WindowsPpmController::ReadCurrentPolicy(app.lastTele);
    DisplayRefreshController::ReadInternalPanelState(app.lastTele);
    app.lastTele.factoryColorActive = FactoryColorController::IsFactoryCalibrationActive();

    app.peaks.Update(app.lastTele);
    app.drift = DriftReport::Evaluate(app.cfg.lastApplied, app.lastTele, app.nvramState);

    if (app.lblDisplayHz) {
        wchar_t hzTxt[96];
        if (app.lastTele.internalDisplayHz > 0) swprintf(hzTxt, 96, L"笔记本内屏当前：%d Hz", app.lastTele.internalDisplayHz);
        else wcscpy_s(hzTxt, L"笔记本内屏当前：未知");
        SetWindowTextW(app.lblDisplayHz, hzTxt);
        if (app.btnHz165) {
            EnableWindow(app.btnHz165, app.lastTele.supports165Hz ? TRUE : FALSE);
            SetRoundedButtonPrimary(app.btnHz165, app.lastTele.internalDisplayHz >= 120);
        }
        if (app.btnHz40) {
            EnableWindow(app.btnHz40, app.lastTele.supports40Hz ? TRUE : FALSE);
            SetRoundedButtonPrimary(app.btnHz40, app.lastTele.internalDisplayHz > 0 && app.lastTele.internalDisplayHz <= 65);
        }
    }
    if (app.lblColorCalib) {
        SetWindowTextW(app.lblColorCalib,
                       app.lastTele.factoryColorActive ? L"BOE0977 校色：已启用 (.icm)"
                                                       : L"BOE0977 校色：未启用 (原生)");
        if (app.btnColorOn)  SetRoundedButtonPrimary(app.btnColorOn,  app.lastTele.factoryColorActive);
        if (app.btnColorOff) SetRoundedButtonPrimary(app.btnColorOff, !app.lastTele.factoryColorActive);
    }

    if (app.hPage[app.currentTab]) {
        InvalidateRect(app.hPage[app.currentTab], nullptr, FALSE);
    }
}

void BuildTabbedGuiControls(AppContext& app, WNDPROC pageProc) {
    app.layoutItems.clear();

    auto pageIdxOf = [&](HWND parent) -> int {
        for (int i = 0; i < kTabCount; ++i) {
            if (app.hPage[i] && parent == app.hPage[i]) return i;
        }
        return -1;
    };

    auto mkCtrl = [&](HWND parent, const wchar_t* cls, const wchar_t* txt, DWORD style,
                      int lx, int ly, int lw, int lh, int id = 0,
                      FontRole role = FontRole::Regular, bool stretchR = false, bool anchorR = false,
                      bool onPageBg = false) {
        if (_wcsicmp(cls, L"STATIC") == 0) style |= SS_NOPREFIX;
        int createH = (_wcsicmp(cls, L"COMBOBOX") == 0) ? 180 : lh;
        HWND hc = CreateWindowExW(0, cls, txt, WS_CHILD | WS_VISIBLE | style,
                                  app.S(lx), app.S(ly), app.S(lw), app.S(createH),
                                  parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), app.hInst, nullptr);
        if (onPageBg) SetWindowLongPtrW(hc, GWLP_USERDATA, 1);
        HFONT f = (role == FontRole::Title) ? app.hTitleFont
                : (role == FontRole::Bold)  ? app.hBold
                : (role == FontRole::Small) ? app.hSmallFont : app.hFont;
        SendMessageW(hc, WM_SETFONT, reinterpret_cast<WPARAM>(f), FALSE);

        if (_wcsicmp(cls, L"BUTTON") == 0) {
            DWORD bt = style & 0x0Fu;
            if (bt == BS_PUSHBUTTON || bt == BS_DEFPUSHBUTTON) {
                InstallRoundedButtonSubclass(hc, &app, bt == BS_DEFPUSHBUTTON, onPageBg || parent == app.hwnd);
            }
        } else if (_wcsicmp(cls, L"COMBOBOX") == 0) {
            SendMessageW(hc, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), app.S(std::max(18, lh - 6)));
            SendMessageW(hc, CB_SETITEMHEIGHT, 0, app.S(22));
            InstallRoundedComboSubclass(hc, &app, onPageBg);
        }

        app.layoutItems.push_back({ hc, nullptr, lx, ly, lw, lh, stretchR, anchorR, role, false, pageIdxOf(parent) });
        return hc;
    };

    auto mkSpin = [&](HWND parent, int lx, int ly, int lw, int lh, int edtId, int spnId,
                      int minVal, int maxVal, int initVal, int stepVal, bool allowNeg, HWND* outSpin = nullptr) {
        // Borderless centered EDIT + custom chevron UpDown inside unified R=8 painted capsule
        DWORD edtStyle = ES_CENTER | (allowNeg ? 0u : ES_NUMBER);
        HWND he = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | edtStyle,
                                  app.S(lx + 5), app.S(ly + 5), app.S(lw - 26), app.S(lh - 10),
                                  parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(edtId)), app.hInst, nullptr);
        SendMessageW(he, WM_SETFONT, reinterpret_cast<WPARAM>(app.hBold), FALSE);

        HWND hs = CreateWindowExW(0, UPDOWN_CLASSW, nullptr,
                                  WS_CHILD | WS_VISIBLE | UDS_SETBUDDYINT | UDS_ARROWKEYS | UDS_NOTHOUSANDS,
                                  app.S(lx + lw - 20), app.S(ly + 3), app.S(16), app.S(lh - 6),
                                  parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(spnId)), app.hInst, nullptr);
        SendMessageW(hs, UDM_SETBUDDY, reinterpret_cast<WPARAM>(he), 0);
        SendMessageW(hs, UDM_SETRANGE32, static_cast<WPARAM>(minVal), static_cast<LPARAM>(maxVal));
        UDACCEL ua = { 0u, static_cast<UINT>(std::max(1, stepVal)) };
        SendMessageW(hs, UDM_SETACCEL, 1, reinterpret_cast<LPARAM>(&ua));
        SendMessageW(hs, UDM_SETPOS32, 0, static_cast<LPARAM>(initVal));
        SetWndInt(he, initVal);
        InstallRoundedUpDownSubclass(hs, &app);
        if (outSpin) *outSpin = hs;

        app.layoutItems.push_back({ he, hs, lx, ly, lw, lh, false, false, FontRole::Bold, true, pageIdxOf(parent) });
        return he;
    };

    // 1. Top Header Bar
    app.lblTitle   = mkCtrl(app.hwnd, L"STATIC", L"RevoLite v2.5  ·  机械革命 GM7MG0M 原生极简控制台",
                            SS_LEFTNOWORDWRAP, 18, 12, 680, 28, 0, FontRole::Title, false, false, true);
    app.btnElevate  = mkCtrl(app.hwnd, L"BUTTON", L"管理员重开", BS_PUSHBUTTON, 868, 10, 136, 34, kBtnElevate, FontRole::Regular, false, true, true);
    EnableWindow(app.btnElevate, NvramController::IsProcessElevated() ? FALSE : TRUE);

    app.lblHeader  = mkCtrl(app.hwnd, L"STATIC", L"", SS_LEFTNOWORDWRAP, 18, 50, 986, 22, 0, FontRole::Regular, true, false, true);

    // 2. Hidden Synced Tab Control (for automation) + 5 Rounded Page Containers
    app.hTab = CreateWindowExW(0, WC_TABCONTROLW, L"", WS_CHILD | WS_CLIPSIBLINGS | TCS_FIXEDWIDTH,
                               app.S(16), app.S(80), app.S(988), app.S(38),
                               app.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kTabMain)), app.hInst, nullptr);
    SendMessageW(app.hTab, WM_SETFONT, reinterpret_cast<WPARAM>(app.hBold), FALSE);

    const wchar_t* tabTitles[kTabCount] = {
        L"1. 概览与监控",
        L"2. 性能与电压",
        L"3. 固件降压",
        L"4. 键盘与灯带",
        L"5. 屏幕与策略"
    };
    for (int i = 0; i < kTabCount; ++i) {
        TCITEMW tie = {};
        tie.mask    = TCIF_TEXT;
        tie.pszText = const_cast<LPWSTR>(tabTitles[i]);
        TabCtrl_InsertItem(app.hTab, i, &tie);
    }

    WNDCLASSEXW wcPage = {};
    wcPage.cbSize        = sizeof(wcPage);
    wcPage.lpfnWndProc   = pageProc;
    wcPage.hInstance     = app.hInst;
    wcPage.style         = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wcPage.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    wcPage.hbrBackground = nullptr;
    wcPage.lpszClassName = L"RevoLiteTabPage";
    RegisterClassExW(&wcPage);

    for (int i = 0; i < kTabCount; ++i) {
        app.hPage[i] = CreateWindowExW(WS_EX_CONTROLPARENT, L"RevoLiteTabPage", L"",
                                       WS_CHILD | WS_CLIPCHILDREN | (i == 0 ? WS_VISIBLE : 0),
                                       0, 0, 100, 100, app.hwnd, nullptr, app.hInst, nullptr);
        SetWindowLongPtrW(app.hPage[i], GWLP_USERDATA, i);
    }

    // ---- Page 0: Overview & Live Monitor ----
    HWND p0 = app.hPage[0];
    app.chkQuickBoost = mkCtrl(p0, L"BUTTON", L"开启一键强冷 (Fan Boost 双风扇全速排热)",
                               BS_AUTOCHECKBOX, 18, 228, 360, 30, kChkQuickBoost, FontRole::Bold, false, false, true);
    mkCtrl(p0, L"BUTTON", L"重置峰值", BS_PUSHBUTTON, 496, 224, 108, 36, kBtnResetPeaks, FontRole::Regular, false, true, true);
    mkCtrl(p0, L"BUTTON", L"立即应用选中档位", BS_DEFPUSHBUTTON, 616, 224, 196, 36, kBtnQuickApply, FontRole::Bold, false, true, true);
    mkCtrl(p0, L"BUTTON", L"刷新实时读数", BS_PUSHBUTTON, 824, 224, 140, 36, kBtnQuickRefresh, FontRole::Regular, false, true, true);

    // ---- Page 1: Symmetrical 4-Col / 3-Col Grid ----
    HWND p1 = app.hPage[1];
    mkCtrl(p1, L"STATIC", L"选择编辑档位：", SS_LEFT, 18, 12, 114, 24, 0, FontRole::Bold, false, false, true);
    app.cmbProfSel = mkCtrl(p1, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 134, 6, 240, 30, kCmbProfileSelect, FontRole::Bold, false, false, true);
    for (int i = 0; i < 4; ++i) {
        wchar_t opt[64];
        swprintf(opt, 64, L"%ls (~%dW)", app.cfg.profiles[i].name.c_str(), app.cfg.profiles[i].TotalPeakWatts());
        SendMessageW(app.cmbProfSel, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(opt));
    }
    app.lblEditTarget = mkCtrl(p1, L"STATIC", L"", SS_LEFTNOWORDWRAP, 386, 12, 582, 24, 0, FontRole::Bold, true, false, true);

    mkCtrl(p1, L"STATIC", L"处理器功耗墙与 Windows 处理器电源策略 (EC 0x0783–0x0786 / PowrProf)", SS_LEFT, 36, 48, 760, 22, 0, FontRole::Bold);
    mkCtrl(p1, L"STATIC", L"EC 温控曲线：", SS_LEFT, 36, 78, 104, 24);
    app.cmbMode = mkCtrl(p1, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 144, 73, 212, 30, kCmbEcMode);
    SendMessageW(app.cmbMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"静音办公 (0xA0)"));
    SendMessageW(app.cmbMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"均衡游戏 (0x00)"));
    SendMessageW(app.cmbMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"狂暴模式 (0x10)"));
    app.chkBoost = mkCtrl(p1, L"BUTTON", L"随本档开启一键强冷 (Fan Boost)", BS_AUTOCHECKBOX, 492, 76, 300, 26, kChkFanBoost);

    mkCtrl(p1, L"STATIC", L"PL1 长时(W)：", SS_LEFT, 36, 115, 102, 24);
    app.edtPl1 = mkSpin(p1, 142, 110, 84, 30, kEdtPl1, kSpnPl1, limits::kCpuPl1Min, limits::kCpuPl1Max, 48, 1, false);
    mkCtrl(p1, L"STATIC", L"PL2 短时(W)：", SS_LEFT, 264, 115, 102, 24);
    app.edtPl2 = mkSpin(p1, 370, 110, 84, 30, kEdtPl2, kSpnPl2, limits::kCpuPl2Min, limits::kCpuPl2Max, 52, 1, false);
    mkCtrl(p1, L"STATIC", L"PL4 峰值(W)：", SS_LEFT, 492, 115, 102, 24);
    app.edtPl4 = mkSpin(p1, 598, 110, 84, 30, kEdtPl4, kSpnPl4, limits::kCpuPl4Min, limits::kCpuPl4Max, 165, 5, false);
    mkCtrl(p1, L"STATIC", L"TCC 偏移(°C)：", SS_LEFT, 716, 115, 116, 24);
    app.edtTcc = mkSpin(p1, 836, 110, 84, 30, kEdtTcc, kSpnTcc, 0, 15, 5, 1, false);

    mkCtrl(p1, L"STATIC", L"最高频率(0=不限)：", SS_LEFT, 36, 157, 142, 24);
    app.edtCpuMaxMhz = mkSpin(p1, 182, 152, 92, 30, kEdtCpuMaxMhz, kSpnCpuMaxMhz, 0, 5100, 0, 100, false);
    mkCtrl(p1, L"STATIC", L"睿频模式：", SS_LEFT, 344, 157, 84, 24);
    app.cmbCpuBoost = mkCtrl(p1, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 432, 152, 198, 30, kCmbCpuBoost);
    SendMessageW(app.cmbCpuBoost, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"关闭睿频 (锁2.3GHz)"));
    SendMessageW(app.cmbCpuBoost, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"开启睿频 (智能变频)"));
    mkCtrl(p1, L"STATIC", L"EPP 能效(0-100)：", SS_LEFT, 692, 157, 140, 24);
    app.edtCpuEpp = mkSpin(p1, 836, 152, 84, 30, kEdtCpuEpp, kSpnCpuEpp, 0, 100, 35, 5, false);

    mkCtrl(p1, L"STATIC", L"独立显卡功率分配 (EC 0x0743–0x0746，步进 1W，勾选 DB 自动锁定基础上限 115W)", SS_LEFT, 36, 222, 820, 22, 0, FontRole::Bold);
    mkCtrl(p1, L"STATIC", L"基础目标功耗(W)：", SS_LEFT, 36, 257, 142, 24);
    app.edtCtgp = mkSpin(p1, 182, 252, 92, 30, kEdtCtgp, kSpnCtgp, 80, 115, 115, 1, false, &app.spnCtgp);
    app.chkDb = mkCtrl(p1, L"BUTTON", L"启用 Dynamic Boost 动态加速", BS_AUTOCHECKBOX, 344, 254, 254, 26, kChkDb);
    mkCtrl(p1, L"STATIC", L"动态加速 DB(W)：", SS_LEFT, 692, 257, 140, 24);
    app.edtDb = mkSpin(p1, 836, 252, 84, 30, kEdtDb, kSpnDb, 5, 15, 15, 1, false);
    mkCtrl(p1, L"STATIC", L"说明：80W 为基础功耗，>80W 自动开启 cTGP 偏移；勾选 DB 时基础上限锁 115W (+DB 最高 130W)，取消勾选放开至 80~130W。",
           SS_LEFTNOWORDWRAP, 36, 294, 900, 22, 0, FontRole::Small);

    mkCtrl(p1, L"STATIC", L"独立显卡核心超频(步进15MHz) · 最高电压限制(步进25mV) · 显存调校(步进100MHz)", SS_LEFT, 36, 344, 860, 22, 0, FontRole::Bold);
    mkCtrl(p1, L"STATIC", L"核心偏移(MHz)：", SS_LEFT, 36, 383, 120, 24);
    app.edtCore    = mkSpin(p1, 158, 378, 84, 30, kEdtCoreOff, kSpnCoreOff, limits::kGpuCoreOffMin, limits::kGpuCoreOffMax, 60, 15, true);
    mkCtrl(p1, L"STATIC", L"最高电压(mV)：", SS_LEFT, 264, 383, 114, 24);
    app.edtMaxVolt = mkSpin(p1, 380, 378, 86, 30, kEdtMaxVolt, kSpnMaxVolt, limits::kGpuMaxVoltMin, limits::kGpuMaxVoltMax, 950, 25, false);
    mkCtrl(p1, L"STATIC", L"显存偏移(MHz)：", SS_LEFT, 492, 383, 120, 24);
    app.edtMem     = mkSpin(p1, 614, 378, 84, 30, kEdtMemOff, kSpnMemOff, limits::kGpuMemOffMin, limits::kGpuMemOffMax, 0, 100, true);
    mkCtrl(p1, L"STATIC", L"温度墙(°C)：", SS_LEFT, 720, 383, 110, 24);
    app.edtTemp    = mkSpin(p1, 836, 378, 84, 30, kEdtGpuTemp, kSpnGpuTemp, limits::kGpuTempMin, limits::kGpuTempMax, 87, 1, false);

    mkCtrl(p1, L"BUTTON", L"恢复此档整页预设", BS_PUSHBUTTON, 486, 442, 200, 40, kBtnRestoreDefaultProf, FontRole::Regular, false, true, true);
    mkCtrl(p1, L"BUTTON", L"保存整页参数并立即应用到硬件", BS_DEFPUSHBUTTON, 700, 442, 262, 40, kBtnApplySave, FontRole::Bold, false, true, true);

    // ---- Page 2: BIOS NVRAM CPU Undervolt ----
    HWND p2 = app.hPage[2];
    mkCtrl(p2, L"STATIC", L"目标核心电压偏移 (mV)：", SS_LEFT, 34, 320, 196, 26);
    app.edtUv = mkSpin(p2, 234, 314, 108, 34, kEdtUndervolt, kSpnUndervolt, -100, 0, -80, 5, true);
    app.btnUv = mkCtrl(p2, L"BUTTON", L"备份原始固件并写入降压 (重启 1 次即生效)",
                       BS_DEFPUSHBUTTON, 366, 312, 372, 38, kBtnApplyUv, FontRole::Bold);

    // ---- Page 3: EC SingleZone RGB Keyboard + ITE 048D:6008 Coastline RGB Lightbar ----
    HWND p3 = app.hPage[3];
    mkCtrl(p3, L"STATIC", L"单区全彩 RGB 键盘背光控制 (主板 EC 0x078C + 0x0769–0x076B 原生直控)", SS_LEFT, 36, 22, 820, 22, 0, FontRole::Bold);
    app.chkKbEn  = mkCtrl(p3, L"BUTTON", L"开启键盘背光", BS_AUTOCHECKBOX, 36, 54, 146, 26, kChkKbEn, FontRole::Bold);
    mkCtrl(p3, L"STATIC", L"键盘灯效：", SS_LEFT, 210, 56, 86, 24);
    app.cmbKbEff = mkCtrl(p3, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 300, 51, 226, 30, kCmbKbEffect);
    SendMessageW(app.cmbKbEff, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"自定义全彩常亮 (任意选色)"));
    SendMessageW(app.cmbKbEff, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"七彩渐变循环 (Rainbow)"));
    SendMessageW(app.cmbKbEff, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"硬件呼吸模式 · 电竞红"));
    SendMessageW(app.cmbKbEff, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"硬件呼吸模式 · 翡翠绿"));
    SendMessageW(app.cmbKbEff, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"硬件呼吸模式 · 深海蓝"));
    SendMessageW(app.cmbKbEff, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"硬件呼吸模式 · 冰晶青"));

    mkCtrl(p3, L"STATIC", L"键盘亮度(1-4)：", SS_LEFT, 566, 56, 122, 24);
    app.edtKbBright = mkSpin(p3, 692, 51, 82, 30, kEdtKbBright, kSpnKbBright, 1, 4, 3, 1, false);

    mkCtrl(p3, L"BUTTON", L"自定义键盘颜色...", BS_PUSHBUTTON, 246, 108, 176, 36, kBtnKbPickColor, FontRole::Bold);
    mkCtrl(p3, L"BUTTON", L"冰晶青", BS_PUSHBUTTON, 442, 108, 96, 36, kBtnKbPresetCyan);
    mkCtrl(p3, L"BUTTON", L"纯正白", BS_PUSHBUTTON, 550, 108, 96, 36, kBtnKbPresetWhite);
    mkCtrl(p3, L"BUTTON", L"琥珀金", BS_PUSHBUTTON, 658, 108, 96, 36, kBtnKbPresetGold);
    mkCtrl(p3, L"BUTTON", L"电竞红", BS_PUSHBUTTON, 766, 108, 96, 36, kBtnKbPresetRed);
    mkCtrl(p3, L"STATIC", L"提示：点击左侧色块亦可调色；纯白已内置同方 R50/G40/B40 白平衡校正。", SS_LEFTNOWORDWRAP, 36, 166, 760, 20, 0, FontRole::Small);

    mkCtrl(p3, L"STATIC", L"前侧多灯珠 RGB 海岸线灯带控制 (ITE 048D:6008 USB HID 原生直控)", SS_LEFT, 36, 224, 820, 22, 0, FontRole::Bold);
    app.chkLbEn  = mkCtrl(p3, L"BUTTON", L"开启海岸线灯带", BS_AUTOCHECKBOX, 36, 256, 160, 26, kChkLbEn, FontRole::Bold);
    mkCtrl(p3, L"STATIC", L"灯带灯效：", SS_LEFT, 210, 258, 86, 24);
    app.cmbLbEff = mkCtrl(p3, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 300, 253, 226, 30, kCmbLbEffect);
    SendMessageW(app.cmbLbEff, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"自定义单色常亮"));
    SendMessageW(app.cmbLbEff, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"自定义单色呼吸"));
    SendMessageW(app.cmbLbEff, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"彩虹波浪流光 (推荐)"));
    SendMessageW(app.cmbLbEff, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"彩虹渐变循环"));
    SendMessageW(app.cmbLbEff, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"炫彩闪烁"));
    SendMessageW(app.cmbLbEff, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"多彩混光"));

    mkCtrl(p3, L"STATIC", L"亮度(1-4)：", SS_LEFT, 548, 258, 92, 24);
    app.edtLbBright = mkSpin(p3, 644, 253, 76, 30, kEdtLbBright, kSpnLbBright, 1, 4, 3, 1, false);
    mkCtrl(p3, L"STATIC", L"速度(0-4)：", SS_LEFT, 738, 258, 92, 24);
    app.edtLbSpeed  = mkSpin(p3, 834, 253, 76, 30, kEdtLbSpeed, kSpnLbSpeed, 0, 4, 2, 1, false);

    mkCtrl(p3, L"BUTTON", L"自定义灯带颜色...", BS_PUSHBUTTON, 246, 310, 176, 36, kBtnLbPickColor, FontRole::Bold);
    mkCtrl(p3, L"BUTTON", L"同步采用键盘颜色", BS_PUSHBUTTON, 442, 310, 176, 36, kBtnLbCopyKbColor);
    mkCtrl(p3, L"STATIC", L"说明：关闭海岸线灯带时同步下发原厂 Control=5/1/6 彻底断光包，消除残留白光。",
           SS_LEFTNOWORDWRAP, 36, 372, 880, 22, 0, FontRole::Small);

    app.chkLightAutoDc = mkCtrl(p3, L"BUTTON", L"拔掉电源使用电池时自动关闭键盘与海岸线灯带省电",
                                BS_AUTOCHECKBOX, 22, 434, 460, 28, kChkLightAutoDc, FontRole::Bold, false, false, true);
    mkCtrl(p3, L"BUTTON", L"保存并立即应用灯光设置", BS_DEFPUSHBUTTON, 700, 428, 262, 40, kBtnApplyLighting, FontRole::Bold, false, true, true);

    // ---- Page 4: Display Refresh + BOE0977 Color Calibration + Strategy + Diagnostics ----
    HWND p4 = app.hPage[4];
    app.chkTray = mkCtrl(p4, L"BUTTON",
                         L"点击右上角关闭按钮时最小化到系统托盘（隐藏时自动停表卸载，~1 MB 内存 / 0.000% CPU）",
                         BS_AUTOCHECKBOX, 34, 42, 900, 26, kChkCloseTray);
    SendMessageW(app.chkTray, BM_SETCHECK, app.cfg.closeToTray ? BST_CHECKED : BST_UNCHECKED, 0);

    app.chkAuto = mkCtrl(p4, L"BUTTON", L"登录 Windows 时自动静默启动到系统托盘 (--tray，管理员下注册免 UAC 弹窗任务)",
                         BS_AUTOCHECKBOX, 34, 72, 860, 26, kChkAutostart);
    SendMessageW(app.chkAuto, BM_SETCHECK, SystemEnvironment::IsAutostartEnabled(app.paths.exePath) ? BST_CHECKED : BST_UNCHECKED, 0);

    app.lblDisplayHz = mkCtrl(p4, L"STATIC", L"笔记本内屏当前：读取中...", SS_LEFTNOWORDWRAP, 34, 124, 214, 24, 0, FontRole::Bold);
    app.btnHz165     = mkCtrl(p4, L"BUTTON", L"切换 165Hz 高刷", BS_DEFPUSHBUTTON, 256, 118, 148, 34, kBtnHz165, FontRole::Regular);
    app.btnHz40      = mkCtrl(p4, L"BUTTON", L"切换 40Hz 省电", BS_PUSHBUTTON, 416, 118, 148, 34, kBtnHz40, FontRole::Regular);
    app.chkAutoHzDc  = mkCtrl(p4, L"BUTTON", L"离电自动切 40Hz 省电 / 插电恢复 165Hz",
                              BS_AUTOCHECKBOX, 580, 122, 360, 26, kChkAutoHzDc);
    SendMessageW(app.chkAutoHzDc, BM_SETCHECK, app.cfg.autoLowRefreshOnDc ? BST_CHECKED : BST_UNCHECKED, 0);

    app.lblColorCalib = mkCtrl(p4, L"STATIC", L"BOE0977 校色：读取中...", SS_LEFTNOWORDWRAP, 34, 174, 214, 24, 0, FontRole::Bold);
    app.btnColorOn    = mkCtrl(p4, L"BUTTON", L"启用出厂硬件校色 (.icm)", BS_DEFPUSHBUTTON, 256, 168, 214, 34, kBtnColorOn, FontRole::Regular);
    app.btnColorOff   = mkCtrl(p4, L"BUTTON", L"关闭校色 (恢复原生线性)", BS_PUSHBUTTON, 482, 168, 214, 34, kBtnColorOff, FontRole::Regular);
    mkCtrl(p4, L"STATIC", L"(已内嵌本机专属校色档，永不丢失)", SS_LEFTNOWORDWRAP, 706, 174, 244, 24, 0, FontRole::Small);

    mkCtrl(p4, L"BUTTON", L"重新扫描系统环境", BS_PUSHBUTTON, 16, 440, 190, 38, kBtnRescanEnv, FontRole::Regular, false, false, true);
    mkCtrl(p4, L"BUTTON", L"导出只读诊断报告", BS_PUSHBUTTON, 220, 440, 210, 38, kBtnExportDiag, FontRole::Regular, false, false, true);
    mkCtrl(p4, L"BUTTON", L"打开程序所在目录", BS_PUSHBUTTON, 444, 440, 220, 38, kBtnOpenDir, FontRole::Regular, false, false, true);

    // 3. Persistent Bottom Status Bar Text (inside R=8 rounded card painted by MainWindowChrome)
    app.lblStatus = mkCtrl(app.hwnd, L"STATIC", L"就绪：纯只读观测中（未向硬件写入任何字节）。",
                           SS_LEFTNOWORDWRAP, 28, 658, 964, 22, 0, FontRole::Regular, true, false, false);

    RelayoutAllControls(app);
}

} // namespace revolite
