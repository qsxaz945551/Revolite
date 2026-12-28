#include "ui_state.hpp"
#include <windowsx.h>
#include <commdlg.h>
#include <shellapi.h>
#include <cstdio>
#include <cwchar>

namespace {

using namespace revolite;

AppContext* g_app = nullptr;

bool PickRgbColorDialog(AppContext& app, COLORREF& ioColor) {
    CHOOSECOLORW cc = {};
    cc.lStructSize  = sizeof(cc);
    cc.hwndOwner    = app.hwnd;
    cc.lpCustColors = app.customColors;
    cc.rgbResult    = ioColor;
    cc.Flags        = CC_FULLOPEN | CC_RGBINIT;
    if (ChooseColorW(&cc)) {
        ioColor = cc.rgbResult;
        return true;
    }
    return false;
}

void ShowOsdBanner(AppContext& app, const std::wstring& text) {
    if (!app.hOsd) return;
    app.osdText = text;
    int w = app.S(440), h = app.S(52);
    int sx = GetSystemMetrics(SM_CXSCREEN);
    SetWindowPos(app.hOsd, HWND_TOPMOST, (sx - w) / 2, app.S(40), w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(app.hOsd, nullptr, TRUE);
    SetTimer(app.hOsd, kTimerOsdHide, 1600, nullptr);
}

LRESULT CALLBACK OsdWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_TIMER && wp == kTimerOsdHide) {
        KillTimer(hwnd, kTimerOsdHide);
        ShowWindow(hwnd, SW_HIDE);
        return 0;
    }
    if (msg == WM_PAINT && g_app) {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        DrawRoundBoxAa(hdc, rc, RGB(24, 30, 42), RGB(59, 130, 246), 2.0f, g_app->R());

        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(244, 248, 255));
        HGDIOBJ oldF = SelectObject(hdc, g_app->hOsdFont ? g_app->hOsdFont : g_app->hBold);
        DrawTextW(hdc, g_app->osdText.c_str(), -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(hdc, oldF);
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

bool ApplyActiveProfileToHardware(AppContext& app, bool interactiveConfirm, bool skipOcByGuard);
void RunElevatedSelf(AppContext& app, const wchar_t* args, bool exitSelfAfter);

LRESULT CALLBACK PageWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (!g_app) return DefWindowProcW(hwnd, msg, wp, lp);
    auto& app = *g_app;
    int pageIdx = static_cast<int>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        PaintTabPageCards(app, pageIdx, hwnd, hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            if ((pageIdx == 0 && HitTestProfileCard(app, pt) >= 0) ||
                (pageIdx == 3 && HitTestLightingSwatch(app, pt) >= 0)) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
        }
        break;

    case WM_MOUSEMOVE:
        if (pageIdx == 0) {
            POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            int hit = HitTestProfileCard(app, pt);
            if (hit != app.hoverProfileCard) {
                app.hoverProfileCard = hit;
                InvalidateRect(hwnd, nullptr, FALSE);
                TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
                TrackMouseEvent(&tme);
            }
        }
        return 0;

    case WM_MOUSELEAVE:
        if (pageIdx == 0 && app.hoverProfileCard != -1) {
            app.hoverProfileCard = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;

    case WM_LBUTTONDOWN:
        if (pageIdx == 0) {
            POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            int hit = HitTestProfileCard(app, pt);
            if (hit >= 0) {
                app.cfg.activeProfile = hit;
                PopulateEditorFromProfile(app, hit);
                wchar_t msgBuf[160];
                swprintf(msgBuf, 160, L"已选中【%ls (~%dW)】— 点击“立即应用选中档位”或双击卡片即可写入硬件。",
                         app.cfg.profiles[hit].name.c_str(), app.cfg.profiles[hit].TotalPeakWatts());
                SetWindowTextW(app.lblStatus, msgBuf);
                return 0;
            }
        } else if (pageIdx == 3) {
            POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            int sw = HitTestLightingSwatch(app, pt);
            if (sw == 0) {
                COLORREF col = app.cfg.lighting.kbColor;
                if (PickRgbColorDialog(app, col)) {
                    app.cfg.lighting.kbColor = col;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            } else if (sw == 1) {
                COLORREF col = app.cfg.lighting.lbColor;
                if (PickRgbColorDialog(app, col)) {
                    app.cfg.lighting.lbColor = col;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            }
        }
        break;

    case WM_LBUTTONDBLCLK:
        if (pageIdx == 0) {
            POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            int hit = HitTestProfileCard(app, pt);
            if (hit >= 0) {
                app.cfg.activeProfile = hit;
                PopulateEditorFromProfile(app, hit);
                SaveSettings(app.paths.iniPath, app.cfg);
                ApplyActiveProfileToHardware(app, true, false);
                return 0;
            }
        }
        break;

    case WM_COMMAND:
    case WM_NOTIFY:
        if (app.hwnd) return SendMessageW(app.hwnd, msg, wp, lp);
        break;

    case WM_CTLCOLOREDIT: {
        HDC hdc = reinterpret_cast<HDC>(wp);
        SetBkMode(hdc, OPAQUE);
        SetBkColor(hdc, RGB(255, 255, 255));
        SetTextColor(hdc, RGB(18, 28, 45));
        return reinterpret_cast<LRESULT>(app.hCardBrush);
    }

    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN: {
        HDC hdc = reinterpret_cast<HDC>(wp);
        HWND hChild = reinterpret_cast<HWND>(lp);
        bool onPageBg = (GetWindowLongPtrW(hChild, GWLP_USERDATA) == 1);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(18, 28, 45));
        return reinterpret_cast<LRESULT>(onPageBg ? app.hPageBrush : app.hCardBrush);
    }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void SyncHotkeyTakeoverState(AppContext& app) {
    app.conflicts = SystemEnvironment::InspectConflicts();
    if (app.identity.verified) {
        if (app.ec.SetApExistBit(true)) app.holdsApExist = true;
        if (NvramController::IsProcessElevated()) {
            app.wmi.Start(app.hwnd);
        }
    }
}

void SetTelemetryTimer(AppContext& app, bool enable) {
    if (enable && !app.telemetryTimerOn) {
        SetTimer(app.hwnd, kTimerTelemetry, 1500, nullptr);
        app.telemetryTimerOn = true;
    } else if (!enable) {
        if (app.telemetryTimerOn) {
            KillTimer(app.hwnd, kTimerTelemetry);
            app.telemetryTimerOn = false;
        }
        app.nv.Shutdown();
        app.sysMon.Close();
        SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
    }
}

void RecordAppliedExpectation(AppContext& app, const PowerProfile& p, bool gpuOk) {
    auto& la = app.cfg.lastApplied;
    la.hasBaseline       = true;
    la.profileIndex      = app.cfg.activeProfile;
    la.ecMode            = p.ecMode;
    la.fanBoost          = p.fanBoost;
    la.pl1Watts          = p.cpuPl1Watts;
    la.pl2Watts          = p.cpuPl2Watts;
    la.tccEnabled        = p.cpuTccEnabled;
    la.tccOffset         = p.cpuTccOffset;
    la.cpuMaxFreqMhz     = p.cpuMaxFreqMhz;
    la.cpuBoostMode      = p.cpuBoostMode;
    la.cpuEppPercent     = p.cpuEppPercent;
    la.gpuExpectedLimitW = p.EffectiveGpuMaxWatts();
    if (gpuOk) {
        la.gpuCoreOffsetMhz = p.gpuCoreOffsetMhz;
        la.gpuMaxVoltMv     = p.gpuMaxVoltMv;
        la.gpuMemOffsetMhz  = p.gpuMemOffsetMhz;
    }
    if (app.nvramState.readable) {
        la.hasBiosUvBaseline = true;
        la.biosUndervoltMv   = app.nvramState.csEffectiveMv;
    }
    SaveSettings(app.paths.iniPath, app.cfg);
}

bool ApplyActiveProfileToHardware(AppContext& app, bool interactiveConfirm, bool skipOcByGuard) {
    if (!app.identity.verified) {
        SetWindowTextW(app.lblStatus, L"安全拒绝：机型指纹未通过校验，禁止写入硬件。");
        return false;
    }
    app.conflicts = SystemEnvironment::InspectConflicts();

    LiveTelemetry t;
    app.ec.ReadTelemetry(t);
    app.lastAcState = t.acOnline;
    const auto& p = app.cfg.profiles[app.cfg.activeProfile];

    std::wstring ecLog, ppmLog, nvLog;
    bool okEc  = app.ec.ApplyProfileToEc(p, t.acOnline, ecLog);
    bool okPpm = WindowsPpmController::ApplyPolicy(p.cpuMaxFreqMhz, p.cpuBoostMode, p.cpuEppPercent, ppmLog);

    int coreOff = skipOcByGuard ? 0 : p.gpuCoreOffsetMhz;
    int maxVolt = p.gpuMaxVoltMv;
    int memOff  = skipOcByGuard ? 0 : p.gpuMemOffsetMhz;
    bool needGuard = (coreOff != 0 || memOff != 0);
    if (needGuard) {
        ArmOcGuard(app.paths.ocGuardPath);
        SetTimer(app.hwnd, kTimerOcGuard, 15000, nullptr);
    }

    app.nv.Initialize();
    bool needElevation = false;
    bool okNv = app.nv.ApplyGpuTuning(coreOff, maxVolt, memOff, p.gpuTargetTempC, nvLog, &needElevation);
    if (!okNv && needGuard) {
        DisarmOcGuard(app.paths.ocGuardPath);
        KillTimer(app.hwnd, kTimerOcGuard);
    }

    if (needElevation && interactiveConfirm) {
        int ask = MessageBoxW(app.hwnd,
            L"EC 功耗墙与 Windows 处理器策略已写入成功！\n\n"
            L"但 NVIDIA 驱动要求【管理员权限】才能写入显卡核心偏移与最高电压限制 (错误码 -137)。\n"
            L"是否立即以管理员权限重新打开 RevoLite 并自动完成全部下发？",
            L"需要管理员权限写入显卡设置", MB_ICONQUESTION | MB_YESNO);
        if (ask == IDYES) {
            RunElevatedSelf(app, L"--apply-active", true);
            return false;
        }
    }

    // Allow ACPI _Q83/_Q84 -> NVDA0820 (NPCF) 240ms to update NVML Enforced Power Limit before readback!
    if (okEc && IsWindowVisible(app.hwnd) && !IsIconic(app.hwnd)) {
        Sleep(240);
    }

    RecordAppliedExpectation(app, p, okNv);
    SyncHotkeyTakeoverState(app);

    if (IsWindowVisible(app.hwnd) && !IsIconic(app.hwnd)) {
        RefreshLiveReadback(app, false);
    } else {
        app.nv.Shutdown();
        app.sysMon.Close();
    }

    std::wstring combined = (skipOcByGuard ? L"[防崩保护跳过超频] " : L"[已生效] ") +
                            ecLog + L" | " + ppmLog + L" | " + nvLog;
    SetWindowTextW(app.lblStatus, combined.c_str());
    return okEc && okPpm && okNv;
}

void RefreshProfileComboItems(AppContext& app) {
    if (!app.cmbProfSel) return;
    SendMessageW(app.cmbProfSel, CB_RESETCONTENT, 0, 0);
    for (int i = 0; i < 4; ++i) {
        wchar_t opt[64];
        swprintf(opt, 64, L"%ls (~%dW)", app.cfg.profiles[i].name.c_str(), app.cfg.profiles[i].TotalPeakWatts());
        SendMessageW(app.cmbProfSel, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(opt));
    }
    SendMessageW(app.cmbProfSel, CB_SETCURSEL, static_cast<WPARAM>(app.cfg.activeProfile), 0);
    InvalidateRect(app.cmbProfSel, nullptr, FALSE);
}

bool ManageTrayIcon(AppContext& app, bool add) {
    if (!app.hwnd) return false;
    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd   = app.hwnd;
    nid.uID    = 1;
    if (!add) {
        app.trayIconWanted = false;
        app.trayIconAdded  = false;
        app.trayRetryCount = 0;
        KillTimer(app.hwnd, kTimerTrayRetry);
        Shell_NotifyIconW(NIM_DELETE, &nid);
        return true;
    }
    app.trayIconWanted = true;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = kWmTrayIcon;
    nid.hIcon  = LoadIconW(nullptr, IDI_SHIELD);
    wcscpy_s(nid.szTip, L"RevoLite v2.6 - GM7MG0M 极简硬件控制台");

    BOOL ok = FALSE;
    if (app.trayIconAdded) {
        ok = Shell_NotifyIconW(NIM_MODIFY, &nid);
    }
    if (!ok) {
        ok = Shell_NotifyIconW(NIM_ADD, &nid);
        if (!ok) {
            // If icon slot already exists after explorer hiccup, try modify once
            ok = Shell_NotifyIconW(NIM_MODIFY, &nid);
        }
    }
    if (ok) {
        app.trayIconAdded  = true;
        app.trayRetryCount = 0;
        KillTimer(app.hwnd, kTimerTrayRetry);
        return true;
    }
    // Explorer Shell_TrayWnd may not exist yet at T+0ms of ONLOGON task; retry every 1s until added, then stop timer!
    app.trayIconAdded = false;
    SetTimer(app.hwnd, kTimerTrayRetry, 1000, nullptr);
    return false;
}

void ShowTrayMenu(AppContext& app) {
    HMENU hMenu = CreatePopupMenu();
    AppendMenuW(hMenu, MF_STRING, kMenuShow, L"打开 RevoLite 主面板");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    for (int i = 0; i < 4; ++i) {
        wchar_t item[96];
        swprintf(item, 96, L"%ls (~%dW)", app.cfg.profiles[i].name.c_str(), app.cfg.profiles[i].TotalPeakWatts());
        UINT flags = MF_STRING | ((app.cfg.activeProfile == i) ? MF_CHECKED : 0);
        AppendMenuW(hMenu, flags, kMenuProf0 + i, item);
    }
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    bool fb = app.cfg.profiles[app.cfg.activeProfile].fanBoost;
    AppendMenuW(hMenu, MF_STRING | (fb ? MF_CHECKED : 0), kMenuFanBoost, L"一键强冷 (Fan Boost)");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMenu, MF_STRING, kMenuExit, L"彻底退出程序 (保持已下发功耗墙与灯光持续生效)");

    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(app.hwnd);
    TrackPopupMenu(hMenu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, app.hwnd, nullptr);
    DestroyMenu(hMenu);
}

void RunElevatedSelf(AppContext& app, const wchar_t* args, bool exitSelfAfter) {
    if (exitSelfAfter) {
        SetTelemetryTimer(app, false);
        ManageTrayIcon(app, false);
        if (app.hInstanceMutex) {
            ReleaseMutex(app.hInstanceMutex);
            CloseHandle(app.hInstanceMutex);
            app.hInstanceMutex = nullptr;
        }
    }
    SHELLEXECUTEINFOW sei = {};
    sei.cbSize       = sizeof(sei);
    sei.fMask        = SEE_MASK_NOCLOSEPROCESS;
    sei.hwnd         = app.hwnd;
    sei.lpVerb       = L"runas";
    sei.lpFile       = app.paths.exePath.c_str();
    sei.lpParameters = args;
    sei.nShow        = SW_SHOWNORMAL;
    if (ShellExecuteExW(&sei)) {
        if (exitSelfAfter) {
            if (sei.hProcess) CloseHandle(sei.hProcess);
            DestroyWindow(app.hwnd);
            return;
        }
        if (sei.hProcess) {
            WaitForSingleObject(sei.hProcess, 15000);
            CloseHandle(sei.hProcess);
        }
        SyncHotkeyTakeoverState(app);
        RefreshLiveReadback(app, true);
    } else if (exitSelfAfter) {
        app.hInstanceMutex = CreateMutexW(nullptr, TRUE, L"Local\\RevoLite_GM7MG0M_Instance");
        ManageTrayIcon(app, true);
        if (IsWindowVisible(app.hwnd) && !IsIconic(app.hwnd)) {
            SetTelemetryTimer(app, true);
        }
    }
}

LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (!g_app) return DefWindowProcW(hwnd, msg, wp, lp);
    auto& app = *g_app;

    if (app.wmTaskbarCreated != 0 && msg == app.wmTaskbarCreated) {
        app.trayIconAdded = false;
        if (app.trayIconWanted) {
            ManageTrayIcon(app, true);
        }
        return 0;
    }

    switch (msg) {
    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        PaintMainWindowChrome(app, hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            if (HitTestSegmentedTab(app, pt) >= 0) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
        }
        break;

    case WM_MOUSEMOVE: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        int hit = HitTestSegmentedTab(app, pt);
        if (hit != app.hoverTab) {
            app.hoverTab = hit;
            InvalidateRect(hwnd, &app.rcTabBar, FALSE);
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        if (app.hoverTab != -1) {
            app.hoverTab = -1;
            InvalidateRect(hwnd, &app.rcTabBar, FALSE);
        }
        return 0;

    case WM_LBUTTONDOWN: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        int hit = HitTestSegmentedTab(app, pt);
        if (hit >= 0 && hit != app.currentTab) {
            SwitchActiveTab(app, hit);
            return 0;
        }
        break;
    }

    case kWmSelectTab:
        SwitchActiveTab(app, static_cast<int>(wp));
        UpdateWindow(hwnd);
        return 0;

    case kWmSyncPlCoupling:
        SyncCpuPlCoupling(app, static_cast<int>(wp), true);
        return 0;

    case kWmWakeUpWindow:
        ShowWindow(hwnd, SW_SHOWNORMAL);
        if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
        SetForegroundWindow(hwnd);
        BringWindowToTop(hwnd);
        return 0;

    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
        RECT mr = { 0, 0, app.S(960), app.S(664) };
        DWORD st = static_cast<DWORD>(GetWindowLongW(hwnd, GWL_STYLE));
        AdjustWindowRectEx(&mr, st ? st : WS_OVERLAPPEDWINDOW, FALSE, 0);
        mmi->ptMinTrackSize.x = mr.right - mr.left;
        mmi->ptMinTrackSize.y = mr.bottom - mr.top;
        return 0;
    }

    case WM_DPICHANGED: {
        int newDpi = HIWORD(wp);
        auto* sug  = reinterpret_cast<const RECT*>(lp);
        RebuildFontsForDpi(app, newDpi);
        if (sug) {
            RECT target = *sug;
            HMONITOR hMon = MonitorFromRect(&target, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi = {};
            mi.cbSize = sizeof(mi);
            if (hMon && GetMonitorInfoW(hMon, &mi)) {
                int maxW = mi.rcWork.right - mi.rcWork.left;
                int maxH = mi.rcWork.bottom - mi.rcWork.top;
                int w = std::min<int>(target.right - target.left, maxW);
                int h = std::min<int>(target.bottom - target.top, maxH);
                int x = std::clamp<int>(target.left, mi.rcWork.left, std::max<int>(mi.rcWork.left, mi.rcWork.right - w));
                int y = std::clamp<int>(target.top,  mi.rcWork.top,  std::max<int>(mi.rcWork.top,  mi.rcWork.bottom - h));
                SetWindowPos(hwnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
            } else {
                SetWindowPos(hwnd, nullptr, target.left, target.top,
                             target.right - target.left, target.bottom - target.top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            }
        }
        RelayoutAllControls(app);
        return 0;
    }

    case WM_CTLCOLORSTATIC: {
        HDC hdc = reinterpret_cast<HDC>(wp);
        HWND hChild = reinterpret_cast<HWND>(lp);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(18, 28, 45));
        return reinterpret_cast<LRESULT>((hChild == app.lblStatus) ? app.hCardBrush : app.hPageBrush);
    }

    case WM_NOTIFY: {
        auto* nm = reinterpret_cast<NMHDR*>(lp);
        if (nm && nm->idFrom == kTabMain && nm->code == TCN_SELCHANGE) {
            SwitchActiveTab(app, TabCtrl_GetCurSel(app.hTab));
            return 0;
        }
        if (nm && nm->idFrom == kSpnCpuMaxMhz && nm->code == UDN_DELTAPOS) {
            auto* ud = reinterpret_cast<NMUPDOWN*>(lp);
            int cur = GetWndInt(app.edtCpuMaxMhz, 0);
            if (cur <= 0 && ud->iDelta > 0) {
                SetWndInt(app.edtCpuMaxMhz, 3600);
                return 1;
            }
            if (cur > 0 && cur <= limits::kCpuMaxFreqMin && ud->iDelta < 0) {
                SetWndInt(app.edtCpuMaxMhz, 0);
                return 1;
            }
        }
        if (nm && nm->code == UDN_DELTAPOS &&
            (nm->idFrom == kSpnPl1 || nm->idFrom == kSpnPl2 || nm->idFrom == kSpnPl4)) {
            PostMessageW(hwnd, kWmSyncPlCoupling, static_cast<WPARAM>(nm->idFrom), 0);
        }
        break;
    }

    case WM_TIMER:
        if (wp == kTimerTelemetry) {
            if (IsWindowVisible(hwnd) && !IsIconic(hwnd)) RefreshLiveReadback(app, false);
            else SetTelemetryTimer(app, false);
        } else if (wp == kTimerOcGuard) {
            KillTimer(hwnd, kTimerOcGuard);
            DisarmOcGuard(app.paths.ocGuardPath);
        } else if (wp == kTimerTrayRetry) {
            ++app.trayRetryCount;
            if (!app.trayIconWanted || ManageTrayIcon(app, true) || app.trayRetryCount >= 60) {
                KillTimer(hwnd, kTimerTrayRetry);
            }
        }
        return 0;

    case WM_SIZE:
        if (wp == SIZE_MINIMIZED) {
            SetTelemetryTimer(app, false);
        } else {
            RelayoutAllControls(app);
            if (IsWindowVisible(hwnd)) {
                RefreshLiveReadback(app, false);
                SetTelemetryTimer(app, true);
            }
        }
        return 0;

    case WM_SHOWWINDOW:
        if (wp) { RefreshLiveReadback(app, true); SetTelemetryTimer(app, true); }
        else    { SetTelemetryTimer(app, false); }
        return 0;

    case WM_DISPLAYCHANGE:
        if (IsWindowVisible(hwnd) && !IsIconic(hwnd)) {
            RefreshLiveReadback(app, false);
            RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
        }
        return 0;

    case WM_POWERBROADCAST:
        if (wp == PBT_APMRESUMEAUTOMATIC || wp == PBT_APMPOWERSTATUSCHANGE) {
            LiveTelemetry pt;
            app.ec.ReadTelemetry(pt);
            bool acChanged = (pt.acOnline != app.lastAcState);
            app.lastAcState = pt.acOnline;

            if (app.cfg.autoLowRefreshOnDc && acChanged) {
                std::wstring hzMsg;
                DisplayRefreshController::SetInternalRefreshRate(pt.acOnline ? 165 : 40, false, hzMsg);
            }
            if ((app.cfg.lighting.autoOffOnDc && acChanged) || wp == PBT_APMRESUMEAUTOMATIC) {
                std::wstring ltMsg;
                LightingController::ApplyAll(app.ec, app.cfg.lighting, pt.acOnline, ltMsg);
            }
            ApplyActiveProfileToHardware(app, false, false);
        }
        return TRUE;

    case WmiHotkeyListener::kWmHotkeyEvent:
        if (wp == ec::kWmiEvtModeSwitch) {
            int next = (app.cfg.activeProfile + 1) % 4;
            app.cfg.activeProfile = next;
            PopulateEditorFromProfile(app, next);
            SaveSettings(app.paths.iniPath, app.cfg);
            if (ApplyActiveProfileToHardware(app, false, false)) {
                wchar_t toast[128];
                swprintf(toast, 128, L"模式切换: %ls (~%dW)",
                         app.cfg.profiles[next].name.c_str(), app.cfg.profiles[next].TotalPeakWatts());
                ShowOsdBanner(app, toast);
            }
        } else if (wp == ec::kWmiEvtFanBoost) {
            RefreshLiveReadback(app, false);
            ShowOsdBanner(app, app.lastTele.fanBoostActive ? L"一键强冷: 已开启" : L"一键强冷: 已关闭");
        }
        return 0;

    case kWmTrayIcon:
        if (lp == WM_LBUTTONUP || lp == WM_LBUTTONDBLCLK) {
            ShowWindow(hwnd, SW_SHOWNORMAL);
            SetForegroundWindow(hwnd);
        } else if (lp == WM_RBUTTONUP) {
            ShowTrayMenu(app);
        }
        return 0;

    case WM_COMMAND: {
        int id   = LOWORD(wp);
        int code = HIWORD(wp);

        if (id == kEdtPl1 || id == kEdtPl2 || id == kEdtPl4) {
            if (code == EN_KILLFOCUS) {
                SyncCpuPlCoupling(app, id, true);
            } else if (code == EN_CHANGE && id == kEdtPl1) {
                SyncCpuPlCoupling(app, kEdtPl1, false);
            }
            return 0;
        }
        if (id == kCmbProfileSelect && code == CBN_SELCHANGE) {
            int sel = static_cast<int>(SendMessageW(app.cmbProfSel, CB_GETCURSEL, 0, 0));
            if (sel >= 0 && sel < 4) {
                app.cfg.activeProfile = sel;
                PopulateEditorFromProfile(app, sel);
            }
            return 0;
        }
        if ((id == kCmbEcMode || id == kCmbCpuBoost || id == kCmbKbEffect || id == kCmbLbEffect) && code == CBN_SELCHANGE) {
            InvalidateRect(reinterpret_cast<HWND>(lp), nullptr, FALSE);
            return 0;
        }
        if (id >= kMenuProf0 && id <= kMenuProf3) {
            app.cfg.activeProfile = id - kMenuProf0;
            PopulateEditorFromProfile(app, app.cfg.activeProfile);
            SaveSettings(app.paths.iniPath, app.cfg);
            ApplyActiveProfileToHardware(app, true, false);
            return 0;
        }

        switch (id) {
        case kMenuShow:
            ShowWindow(hwnd, SW_SHOWNORMAL);
            SetForegroundWindow(hwnd);
            break;
        case kChkDb:
            if (code == BN_CLICKED) SyncDbCtgpRange(app);
            break;
        case kChkQuickBoost: {
            bool fb = (SendMessageW(app.chkQuickBoost, BM_GETCHECK, 0, 0) == BST_CHECKED);
            app.cfg.profiles[app.cfg.activeProfile].fanBoost = fb;
            SendMessageW(app.chkBoost, BM_SETCHECK, fb ? BST_CHECKED : BST_UNCHECKED, 0);
            break;
        }
        case kChkFanBoost: {
            bool fb = (SendMessageW(app.chkBoost, BM_GETCHECK, 0, 0) == BST_CHECKED);
            SendMessageW(app.chkQuickBoost, BM_SETCHECK, fb ? BST_CHECKED : BST_UNCHECKED, 0);
            break;
        }
        case kBtnResetPeaks:
            app.peaks.Reset();
            RefreshLiveReadback(app, false);
            SetWindowTextW(app.lblStatus, L"已清零本次会话的温度与功耗峰值记录。");
            break;
        case kBtnQuickApply:
            SaveSettings(app.paths.iniPath, app.cfg);
            ApplyActiveProfileToHardware(app, true, false);
            break;
        case kBtnQuickRefresh:
        case kBtnRescanEnv:
            RefreshLiveReadback(app, true);
            SetWindowTextW(app.lblStatus, L"已刷新实时硬件读数（零写入）。");
            break;
        case kMenuFanBoost: {
            auto& p = app.cfg.profiles[app.cfg.activeProfile];
            p.fanBoost = !p.fanBoost;
            PopulateEditorFromProfile(app, app.cfg.activeProfile);
            SaveSettings(app.paths.iniPath, app.cfg);
            ApplyActiveProfileToHardware(app, true, false);
            break;
        }
        case kMenuExit:
            DestroyWindow(hwnd);
            break;
        case kBtnElevate:
            RunElevatedSelf(app, L"--apply-active --no-elevate-prompt", true);
            break;
        case kBtnRestoreDefaultProf:
            app.cfg.profiles[app.cfg.activeProfile] = MakeFactoryProfile(app.cfg.activeProfile);
            RefreshProfileComboItems(app);
            PopulateEditorFromProfile(app, app.cfg.activeProfile);
            SaveSettings(app.paths.iniPath, app.cfg);
            SetWindowTextW(app.lblStatus, L"已将该档位恢复为实测推荐预设参数（点击保存并应用后写入硬件）。");
            break;
        case kBtnApplySave: {
            auto& p = app.cfg.profiles[app.cfg.activeProfile];
            ReadEditorIntoProfile(app, p);
            RefreshProfileComboItems(app);
            PopulateEditorFromProfile(app, app.cfg.activeProfile);
            SaveSettings(app.paths.iniPath, app.cfg);
            ApplyActiveProfileToHardware(app, true, false);
            break;
        }
        case kBtnApplyUv: {
            int mv = GetWndInt(app.edtUv, -80);
            if (mv < -100 || mv > 0) {
                MessageBoxW(hwnd, L"安全限制：仅允许输入 -100 至 0 之间的整数毫伏值（例如 -80）。", L"范围校验", MB_ICONWARNING);
                break;
            }
            wchar_t ask[320];
            swprintf(ask, 320,
                L"即将备份原始 CpuSetup / UniWillVariable 到 backups 目录，并将 CPU 核心电压偏移设为 %d mV。\n\n"
                L"• 您的 AC Loadline 与内存时序将经过逐字节校验，100%% 原样保留不动；\n"
                L"• 同步写入双变量，重启电脑 1 次即可生效。\n\n确定继续吗？", mv);
            if (MessageBoxW(hwnd, ask, L"确认写入固件降压", MB_ICONQUESTION | MB_YESNO) == IDYES) {
                std::wstring outMsg;
                bool ok = NvramController::ApplyCpuUndervolt(mv, true, app.paths.backupDir, outMsg);
                if (ok) {
                    app.cfg.lastApplied.hasBiosUvBaseline = true;
                    app.cfg.lastApplied.biosUndervoltMv   = mv;
                    SaveSettings(app.paths.iniPath, app.cfg);
                }
                RefreshLiveReadback(app, true);
                SetWindowTextW(app.lblStatus, outMsg.c_str());
                MessageBoxW(hwnd, outMsg.c_str(), ok ? L"写入成功" : L"写入中止", ok ? MB_ICONINFORMATION : MB_ICONERROR);
            }
            break;
        }
        case kBtnKbPickColor: {
            COLORREF col = app.cfg.lighting.kbColor;
            if (PickRgbColorDialog(app, col)) {
                app.cfg.lighting.kbColor = col;
                SendMessageW(app.cmbKbEff, CB_SETCURSEL, 0, 0);
                InvalidateRect(app.cmbKbEff, nullptr, FALSE);
                if (app.hPage[3]) InvalidateRect(app.hPage[3], nullptr, FALSE);
            }
            break;
        }
        case kBtnKbPresetCyan:
        case kBtnKbPresetWhite:
        case kBtnKbPresetGold:
        case kBtnKbPresetRed: {
            app.cfg.lighting.kbColor = (id == kBtnKbPresetCyan)  ? RGB(0, 255, 255)
                                     : (id == kBtnKbPresetWhite) ? RGB(255, 255, 255)
                                     : (id == kBtnKbPresetGold)  ? RGB(255, 180, 0) : RGB(255, 32, 32);
            SendMessageW(app.cmbKbEff, CB_SETCURSEL, 0, 0);
            InvalidateRect(app.cmbKbEff, nullptr, FALSE);
            if (app.hPage[3]) InvalidateRect(app.hPage[3], nullptr, FALSE);
            break;
        }
        case kBtnLbPickColor: {
            COLORREF col = app.cfg.lighting.lbColor;
            if (PickRgbColorDialog(app, col)) {
                app.cfg.lighting.lbColor = col;
                if (SendMessageW(app.cmbLbEff, CB_GETCURSEL, 0, 0) >= 2) {
                    SendMessageW(app.cmbLbEff, CB_SETCURSEL, 0, 0);
                    InvalidateRect(app.cmbLbEff, nullptr, FALSE);
                }
                if (app.hPage[3]) InvalidateRect(app.hPage[3], nullptr, FALSE);
            }
            break;
        }
        case kBtnLbCopyKbColor:
            app.cfg.lighting.lbColor = app.cfg.lighting.kbColor;
            if (SendMessageW(app.cmbLbEff, CB_GETCURSEL, 0, 0) >= 2) {
                SendMessageW(app.cmbLbEff, CB_SETCURSEL, 0, 0);
                InvalidateRect(app.cmbLbEff, nullptr, FALSE);
            }
            if (app.hPage[3]) InvalidateRect(app.hPage[3], nullptr, FALSE);
            break;
        case kChkLightAutoDc:
            app.cfg.lighting.autoOffOnDc = (SendMessageW(app.chkLightAutoDc, BM_GETCHECK, 0, 0) == BST_CHECKED);
            SaveSettings(app.paths.iniPath, app.cfg);
            break;
        case kBtnApplyLighting: {
            ReadLightingControls(app, app.cfg.lighting);
            SaveSettings(app.paths.iniPath, app.cfg);
            LiveTelemetry ltTele;
            app.ec.ReadTelemetry(ltTele);
            std::wstring ltMsg;
            LightingController::ApplyAll(app.ec, app.cfg.lighting, ltTele.acOnline, ltMsg);
            SetWindowTextW(app.lblStatus, ltMsg.c_str());
            break;
        }
        case kChkCloseTray:
            app.cfg.closeToTray = (SendMessageW(app.chkTray, BM_GETCHECK, 0, 0) == BST_CHECKED);
            SaveSettings(app.paths.iniPath, app.cfg);
            break;
        case kChkAutostart: {
            bool en = (SendMessageW(app.chkAuto, BM_GETCHECK, 0, 0) == BST_CHECKED);
            std::wstring err;
            if (!SystemEnvironment::SetAutostart(app.paths.exePath, en, err)) {
                MessageBoxW(hwnd, err.c_str(), L"自启设置失败", MB_ICONERROR);
            }
            break;
        }
        case kBtnHz165:
        case kBtnHz40: {
            std::wstring hzMsg;
            DisplayRefreshController::SetInternalRefreshRate((id == kBtnHz165) ? 165 : 40, true, hzMsg);
            RefreshLiveReadback(app, false);
            SetWindowTextW(app.lblStatus, hzMsg.c_str());
            break;
        }
        case kChkAutoHzDc:
            app.cfg.autoLowRefreshOnDc = (SendMessageW(app.chkAutoHzDc, BM_GETCHECK, 0, 0) == BST_CHECKED);
            SaveSettings(app.paths.iniPath, app.cfg);
            break;
        case kBtnColorOn:
        case kBtnColorOff: {
            std::wstring cMsg;
            FactoryColorController::SetFactoryCalibration(id == kBtnColorOn, app.paths.backupDir, cMsg);
            RefreshLiveReadback(app, false);
            SetWindowTextW(app.lblStatus, cMsg.c_str());
            break;
        }
        case kBtnExportDiag: {
            app.nv.Initialize();
            std::wstring outFile = app.paths.baseDir + L"\\RevoLite-status-report.txt";
            std::wstring rep = BuildFullStatusReport(app.ec, app.nv, app.sysMon, app.identity, app.nvramState, app.conflicts);
            if (WriteUtf8File(outFile, rep)) {
                SetWindowTextW(app.lblStatus, (L"已导出只读诊断报告: " + outFile).c_str());
                ShellExecuteW(hwnd, L"open", outFile.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }
            break;
        }
        case kBtnOpenDir:
            ShellExecuteW(hwnd, L"open", app.paths.baseDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            break;
        }
        return 0;
    }

    case WM_CLOSE:
        if (app.cfg.closeToTray) {
            SetTelemetryTimer(app, false);
            ShowWindow(hwnd, SW_HIDE);
            return 0;
        }
        DestroyWindow(hwnd);
        return 0;

    case WM_ENDSESSION:
    case WM_DESTROY:
        SetTelemetryTimer(app, false);
        DisarmOcGuard(app.paths.ocGuardPath);
        app.wmi.Stop();
        ManageTrayIcon(app, false);
        if (msg == WM_DESTROY) PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int nCmdShow) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);

    AppContext app;
    app.hInst = hInst;
    app.paths = ResolveAppPaths();

    bool modeStatus = false, modeTray = false;
    bool modeApplyActive = false, replaceInstance = false, selfTestNoMutex = false, noElevatePrompt = false;
    std::wstring statusOutPath = app.paths.baseDir + L"\\RevoLite-status-report.txt";

    for (int i = 1; i < argc; ++i) {
        if (_wcsicmp(argv[i], L"--status") == 0) {
            modeStatus = true;
            if (i + 1 < argc && argv[i + 1][0] != L'-') statusOutPath = argv[++i];
        } else if (_wcsicmp(argv[i], L"--tray") == 0) {
            modeTray = true;
        } else if (_wcsicmp(argv[i], L"--apply-active") == 0) {
            modeApplyActive = true;
            replaceInstance = true;
        } else if (_wcsicmp(argv[i], L"--replace-instance") == 0) {
            replaceInstance = true;
        } else if (_wcsicmp(argv[i], L"--selftest-instance") == 0) {
            selfTestNoMutex = true;
        } else if (_wcsicmp(argv[i], L"--no-elevate-prompt") == 0) {
            noElevatePrompt = true;
        }
    }
    if (argv) LocalFree(argv);

    if (!app.ec.Open() && NvramController::IsProcessElevated()) {
        std::wstring drvMsg;
        if (SystemEnvironment::InstallBundledUwAcpiDriver(app.paths.baseDir, drvMsg)) {
            app.ec.Open();
        }
    }

    app.identity   = app.ec.VerifyIdentity();
    app.nvramState = NvramController::ReadState();
    app.conflicts  = SystemEnvironment::InspectConflicts();

    if (modeStatus) {
        app.nv.Initialize();
        app.sysMon.Open();
        Sleep(120);
        std::wstring rep = BuildFullStatusReport(app.ec, app.nv, app.sysMon, app.identity, app.nvramState, app.conflicts);
        WriteUtf8File(statusOutPath, rep);
        return 0;
    }

    if (replaceInstance) {
        for (int waitIdx = 0; waitIdx < 35; ++waitIdx) {
            HWND hOld = FindWindowW(L"RevoLiteMainWnd", nullptr);
            if (!hOld) break;
            PostMessageW(hOld, WM_COMMAND, kMenuExit, 0);
            Sleep(80);
        }
    }

    HANDLE hMutex = nullptr;
    bool alreadyExists = false;
    if (!selfTestNoMutex) {
        const int maxTries = replaceInstance ? 40 : 1;
        for (int attempt = 0; attempt < maxTries; ++attempt) {
            hMutex = CreateMutexW(nullptr, TRUE, L"Local\\RevoLite_GM7MG0M_Instance");
            alreadyExists = (hMutex && GetLastError() == ERROR_ALREADY_EXISTS);
            if (!alreadyExists) break;
            if (attempt + 1 < maxTries) {
                CloseHandle(hMutex);
                hMutex = nullptr;
                Sleep(80);
            }
        }
    }
    if (alreadyExists) {
        HWND hExisting = FindWindowW(L"RevoLiteMainWnd", nullptr);
        if (hExisting) {
            AllowSetForegroundWindow(ASFW_ANY);
            PostMessageW(hExisting, kWmWakeUpWindow, 0, 0);
            ShowWindow(hExisting, SW_SHOWNORMAL);
            SetForegroundWindow(hExisting);
        }
        if (hMutex) CloseHandle(hMutex);
        return 0;
    }
    app.hInstanceMutex = hMutex;

    std::wstring apExistBootMsg;
    std::wstring memOcBootMsg;
    if (!selfTestNoMutex) {
        SystemEnvironment::RepairAutostartPathIfMoved(app.paths.exePath);
        if (app.nvramState.isElevated && app.identity.verified) {
            bool changed = NvramController::EnsureApExistFlag(app.paths.backupDir, apExistBootMsg);
            changed = NvramController::EnsureMemOcSwitch(app.paths.backupDir, memOcBootMsg) || changed;
            if (changed) {
                app.nvramState = NvramController::ReadState();
            }
        }
    }

    InitGdiplusTheme(app);
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_WIN95_CLASSES | ICC_STANDARD_CLASSES | ICC_TAB_CLASSES | ICC_UPDOWN_CLASS };
    InitCommonControlsEx(&icc);

    LoadSettings(app.paths.iniPath, app.cfg);
    LiveTelemetry initTele;
    app.ec.ReadTelemetry(initTele);
    app.nv.Initialize();
    app.nv.ReadTelemetry(initTele);
    app.lastAcState = initTele.acOnline;

    // Detect fresh Windows cold-boot state (EC PL1/PL2 == 0/0W) OR uninitialized GPU V/F curve
    const bool isFreshBoot = (initTele.ecOnline && initTele.acOnline &&
                              initTele.ecPl1Watts == 0 && initTele.ecPl2Watts == 0);
    const auto& initProf = app.cfg.profiles[app.cfg.activeProfile];
    const bool isGpuVfUninitialized = (initTele.nvAvailable &&
                                       initTele.gpuMaxVoltCapMv == 0 &&
                                       initTele.gpuCoreOffsetMhz == 0 &&
                                       initTele.gpuMemOffsetMhz == 0 &&
                                       (initProf.gpuMaxVoltMv > 0 ||
                                        initProf.gpuCoreOffsetMhz != 0 ||
                                        initProf.gpuMemOffsetMhz != 0));
    const bool hasUncleanGuardPeek = HasUncleanOcGuard(app.paths.ocGuardPath);

    // When opened interactively as Standard User while EC or GPU V/F curve is uninitialized,
    // automatically request UAC elevation up front so NVAPI V/F lock is applied without leaving a red card!
    bool userDeclinedEarlyUac = false;
    if (!modeTray && !selfTestNoMutex && !app.nvramState.isElevated && !noElevatePrompt &&
        !hasUncleanGuardPeek && app.identity.verified &&
        (isFreshBoot || isGpuVfUninitialized)) {
        if (app.hInstanceMutex) {
            ReleaseMutex(app.hInstanceMutex);
            CloseHandle(app.hInstanceMutex);
            app.hInstanceMutex = nullptr;
        }
        SHELLEXECUTEINFOW sei = {};
        sei.cbSize       = sizeof(sei);
        sei.lpVerb       = L"runas";
        sei.lpFile       = app.paths.exePath.c_str();
        sei.lpParameters = L"--apply-active --no-elevate-prompt";
        sei.nShow        = nCmdShow;
        if (ShellExecuteExW(&sei)) {
            ShutdownGdiplusTheme(app);
            return 0;
        }
        userDeclinedEarlyUac = true;
        app.hInstanceMutex = CreateMutexW(nullptr, TRUE, L"Local\\RevoLite_GM7MG0M_Instance");
    }

    app.dpi = QueryWindowDpi(nullptr);
    RebuildFontsForDpi(app, app.dpi);

    g_app = &app;

    WNDCLASSEXW wcOsd = { sizeof(wcOsd), CS_HREDRAW | CS_VREDRAW, OsdWndProc, 0, 0, hInst,
                          nullptr, LoadCursorW(nullptr, IDC_ARROW), nullptr, nullptr, L"RevoLiteOsdWnd", nullptr };
    RegisterClassExW(&wcOsd);
    app.hOsd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                               L"RevoLiteOsdWnd", L"", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, hInst, nullptr);
    EnableWin11RoundWindowCorners(app.hOsd);

    WNDCLASSEXW wc = {};
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = MainWndProc;
    wc.hInstance     = hInst;
    wc.hIcon         = LoadIconW(nullptr, IDI_SHIELD);
    wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = L"RevoLiteMainWnd";
    RegisterClassExW(&wc);

    DWORD wndStyle = WS_OVERLAPPEDWINDOW;
    RECT wr = { 0, 0, app.S(kBaseClientW), app.S(kBaseClientH) };
    AdjustWindowRectEx(&wr, wndStyle, FALSE, 0);
    app.hwnd = CreateWindowExW(0, L"RevoLiteMainWnd",
                               L"RevoLite v2.6 · 机械革命 GM7MG0M 专属原生极简控制台",
                               wndStyle,
                               CW_USEDEFAULT, CW_USEDEFAULT, wr.right - wr.left, wr.bottom - wr.top,
                               nullptr, nullptr, hInst, nullptr);
    EnableWin11RoundWindowCorners(app.hwnd);

    app.wmTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    if (app.wmTaskbarCreated != 0) {
        ChangeWindowMessageFilterEx(app.hwnd, app.wmTaskbarCreated, MSGFLT_ALLOW, nullptr);
    }
    ChangeWindowMessageFilterEx(app.hwnd, kWmWakeUpWindow, MSGFLT_ALLOW, nullptr);

    int realDpi = QueryWindowDpi(app.hwnd);
    if (realDpi != app.dpi) {
        RebuildFontsForDpi(app, realDpi);
        RECT wr2 = { 0, 0, app.S(kBaseClientW), app.S(kBaseClientH) };
        AdjustWindowRectEx(&wr2, wndStyle, FALSE, 0);
        SetWindowPos(app.hwnd, nullptr, 0, 0, wr2.right - wr2.left, wr2.bottom - wr2.top,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    BuildTabbedGuiControls(app, PageWndProc);
    PopulateEditorFromProfile(app, app.cfg.activeProfile);
    PopulateLightingControls(app);
    SwitchActiveTab(app, 0);
    if (!selfTestNoMutex) ManageTrayIcon(app, true);

    const bool hadUncleanOc = HasUncleanOcGuard(app.paths.ocGuardPath);
    if (hadUncleanOc) DisarmOcGuard(app.paths.ocGuardPath);

    if (!selfTestNoMutex) SyncHotkeyTakeoverState(app);

    if (modeTray) {
        ShowWindow(app.hwnd, SW_HIDE);
        SetTelemetryTimer(app, false);
        if (app.identity.verified) {
            ApplyActiveProfileToHardware(app, false, hadUncleanOc);
            std::wstring ltMsg;
            LightingController::ApplyAll(app.ec, app.cfg.lighting, initTele.acOnline, ltMsg);
        }
        SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
    } else {
        // Automatically restore EC/PPM/GPU/Lighting on fresh boot, uninitialized GPU V/F curve, or explicit --apply-active
        const bool canAutoApply = (!hadUncleanOc && app.identity.verified);
        if (!selfTestNoMutex && (modeApplyActive || (canAutoApply && (isFreshBoot || (app.nvramState.isElevated && isGpuVfUninitialized))))) {
            std::wstring ltMsg;
            LightingController::ApplyAll(app.ec, app.cfg.lighting, initTele.acOnline, ltMsg);
            ApplyActiveProfileToHardware(app, !modeApplyActive && !noElevatePrompt && !userDeclinedEarlyUac, hadUncleanOc);
            if (!IsWindowUnicode(app.hwnd)) return 0; // Destroyed due to UAC auto-elevation handoff
        }

        app.sysMon.Open();
        Sleep(80);
        RefreshLiveReadback(app, true);
        ShowWindow(app.hwnd, nCmdShow);
        UpdateWindow(app.hwnd);
        SetTelemetryTimer(app, true);
        if (hadUncleanOc) {
            SetWindowTextW(app.lblStatus, L"防崩保护提醒：检测到上次 GPU 超频后未正常退出，本次未自动加载超频。");
        } else if (!app.nvramState.isElevated && app.drift.gpuCoreVfDrifted) {
            SetWindowTextW(app.lblStatus, L"提示：当前为标准用户权限，NVIDIA 驱动要求点击右上角【管理员重开】以写入显卡锁压曲线。");
        }
    }

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(app.hwnd, &m)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }

    if (app.hOsd) DestroyWindow(app.hOsd);
    DestroyAppGdiObjects(app);
    ShutdownGdiplusTheme(app);
    g_app = nullptr;
    if (app.hInstanceMutex) {
        CloseHandle(app.hInstanceMutex);
        app.hInstanceMutex = nullptr;
    }
    return 0;
}
