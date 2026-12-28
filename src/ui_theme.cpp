#include "ui_state.hpp"
#include <objidl.h>
#include <gdiplus.h>
#include <dwmapi.h>
#include <windowsx.h>
#include <cmath>

namespace revolite {

namespace {

constexpr COLORREF kBgMainPage    = RGB(243, 246, 250);
constexpr COLORREF kBgCardWhite   = RGB(255, 255, 255);
constexpr COLORREF kBgTabTrack    = RGB(230, 236, 245);
constexpr COLORREF kBdDefault     = RGB(203, 213, 225);
constexpr COLORREF kBdHover       = RGB(96, 165, 250);
constexpr COLORREF kPrimaryBlue   = RGB(37, 99, 235);
constexpr COLORREF kPrimaryHover  = RGB(29, 78, 216);
constexpr COLORREF kPrimaryPress  = RGB(30, 64, 175);
constexpr COLORREF kTextDark      = RGB(18, 28, 45);
constexpr COLORREF kTextMuted     = RGB(100, 116, 139);

Gdiplus::Color ToGpColor(COLORREF c, BYTE alpha = 255) noexcept {
    return Gdiplus::Color(alpha, GetRValue(c), GetGValue(c), GetBValue(c));
}

void BuildRoundedPath(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r) noexcept {
    float maxR = std::min(w, h) * 0.5f;
    if (r > maxR) r = maxR;
    if (r <= 0.5f) {
        path.AddRectangle(Gdiplus::RectF(x, y, w, h));
        return;
    }
    float d = r * 2.0f;
    path.AddArc(x, y, d, d, 180.0f, 90.0f);
    path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

struct SubclassMeta {
    AppContext* app       = nullptr;
    bool        isPrimary = false;
    bool        onPageBg  = false;
    bool        hovered   = false;
    bool        pressed   = false;
};

LRESULT CALLBACK RoundedButtonProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                   UINT_PTR uIdSubclass, DWORD_PTR dwRefData) {
    auto* meta = reinterpret_cast<SubclassMeta*>(dwRefData);
    if (!meta || !meta->app) return DefSubclassProc(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_ERASEBKGND:
        return 1;

    case WM_MOUSEMOVE:
        if (!meta->hovered) {
            meta->hovered = true;
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;

    case WM_MOUSELEAVE:
        meta->hovered = false;
        meta->pressed = false;
        InvalidateRect(hwnd, nullptr, FALSE);
        break;

    case WM_LBUTTONDOWN:
        meta->pressed = true;
        InvalidateRect(hwnd, nullptr, FALSE);
        break;

    case WM_LBUTTONUP:
        meta->pressed = false;
        InvalidateRect(hwnd, nullptr, FALSE);
        break;

    case BM_SETSTYLE: {
        // Suppress classic rectangular Win32 button direct-DC repaint on focus change
        LRESULT r = DefSubclassProc(hwnd, msg, wp, MAKELPARAM(FALSE, HIWORD(lp)));
        InvalidateRect(hwnd, nullptr, FALSE);
        return r;
    }

    case WM_ENABLE:
    case WM_SETTEXT: {
        LRESULT r = DefSubclassProc(hwnd, msg, wp, lp);
        InvalidateRect(hwnd, nullptr, FALSE);
        return r;
    }

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdcOut = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        int w = rc.right - rc.left, h = rc.bottom - rc.top;
        if (w > 0 && h > 0) {
            HDC hdc = CreateCompatibleDC(hdcOut);
            HBITMAP hbm = CreateCompatibleBitmap(hdcOut, w, h);
            HGDIOBJ oldBm = SelectObject(hdc, hbm);

            // Fill exterior corners with parent surface color so R=8 corners blend seamlessly!
            HBRUSH extBr = CreateSolidBrush(meta->onPageBg ? kBgMainPage : kBgCardWhite);
            FillRect(hdc, &rc, extBr);
            DeleteObject(extBr);

            bool enabled = IsWindowEnabled(hwnd) != FALSE;
            COLORREF fillCol, bdCol, txtCol;
            if (!enabled) {
                fillCol = RGB(236, 240, 246);
                bdCol   = RGB(214, 222, 232);
                txtCol  = RGB(154, 166, 184);
            } else if (meta->isPrimary) {
                fillCol = meta->pressed ? kPrimaryPress : (meta->hovered ? kPrimaryHover : kPrimaryBlue);
                bdCol   = fillCol;
                txtCol  = RGB(255, 255, 255);
            } else {
                fillCol = meta->pressed ? RGB(226, 234, 246) : (meta->hovered ? RGB(242, 247, 255) : kBgCardWhite);
                bdCol   = meta->hovered ? kBdHover : kBdDefault;
                txtCol  = kTextDark;
            }

            DrawRoundBoxAa(hdc, rc, fillCol, bdCol, 1.2f, meta->app->R());

            wchar_t txt[128] = {};
            GetWindowTextW(hwnd, txt, 127);
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, txtCol);
            HFONT hf = reinterpret_cast<HFONT>(SendMessageW(hwnd, WM_GETFONT, 0, 0));
            HFONT drawFont = meta->isPrimary ? meta->app->hBold : (hf ? hf : meta->app->hFont);
            HGDIOBJ oldF = SelectObject(hdc, drawFont);
            DrawTextW(hdc, txt, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            SelectObject(hdc, oldF);

            BitBlt(hdcOut, 0, 0, w, h, hdc, 0, 0, SRCCOPY);
            SelectObject(hdc, oldBm);
            DeleteObject(hbm);
            DeleteDC(hdc);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_NCDESTROY:
        RemoveWindowSubclass(hwnd, RoundedButtonProc, uIdSubclass);
        delete meta;
        return DefSubclassProc(hwnd, msg, wp, lp);
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

LRESULT CALLBACK RoundedComboProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                  UINT_PTR uIdSubclass, DWORD_PTR dwRefData) {
    auto* meta = reinterpret_cast<SubclassMeta*>(dwRefData);
    if (!meta || !meta->app) return DefSubclassProc(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_ERASEBKGND:
        return 1;

    case WM_MOUSEMOVE:
        if (!meta->hovered) {
            meta->hovered = true;
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;

    case WM_MOUSELEAVE:
        meta->hovered = false;
        InvalidateRect(hwnd, nullptr, FALSE);
        break;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdcOut = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        int w = rc.right - rc.left, h = rc.bottom - rc.top;
        if (w > 0 && h > 0) {
            HDC hdc = CreateCompatibleDC(hdcOut);
            HBITMAP hbm = CreateCompatibleBitmap(hdcOut, w, h);
            HGDIOBJ oldBm = SelectObject(hdc, hbm);

            HBRUSH extBr = CreateSolidBrush(meta->onPageBg ? kBgMainPage : kBgCardWhite);
            FillRect(hdc, &rc, extBr);
            DeleteObject(extBr);

            COLORREF bdCol = meta->hovered ? kBdHover : kBdDefault;
            DrawRoundBoxAa(hdc, rc, kBgCardWhite, bdCol, 1.2f, meta->app->R());

            wchar_t txt[128] = {};
            int sel = static_cast<int>(SendMessageW(hwnd, CB_GETCURSEL, 0, 0));
            if (sel >= 0 && SendMessageW(hwnd, CB_GETLBTEXTLEN, static_cast<WPARAM>(sel), 0) < 126) {
                SendMessageW(hwnd, CB_GETLBTEXT, static_cast<WPARAM>(sel), reinterpret_cast<LPARAM>(txt));
            } else {
                GetWindowTextW(hwnd, txt, 127);
            }

            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, kTextDark);
            HFONT hf = reinterpret_cast<HFONT>(SendMessageW(hwnd, WM_GETFONT, 0, 0));
            HGDIOBJ oldF = SelectObject(hdc, hf ? hf : meta->app->hFont);
            RECT rTxt = { meta->app->S(11), 0, w - meta->app->S(26), h };
            DrawTextW(hdc, txt, -1, &rTxt, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            SelectObject(hdc, oldF);

            // Smooth anti-aliased chevron arrow on right
            Gdiplus::Graphics g(hdc);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            Gdiplus::Pen chevPen(ToGpColor(kTextMuted), static_cast<float>(std::max(1, meta->app->S(1))) * 1.4f);
            float cx = static_cast<float>(w - meta->app->S(15));
            float cy = static_cast<float>(h) * 0.5f;
            float d  = static_cast<float>(meta->app->S(4));
            g.DrawLine(&chevPen, cx - d, cy - d * 0.5f, cx, cy + d * 0.6f);
            g.DrawLine(&chevPen, cx, cy + d * 0.6f, cx + d, cy - d * 0.5f);

            BitBlt(hdcOut, 0, 0, w, h, hdc, 0, 0, SRCCOPY);
            SelectObject(hdc, oldBm);
            DeleteObject(hbm);
            DeleteDC(hdc);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_NCDESTROY:
        RemoveWindowSubclass(hwnd, RoundedComboProc, uIdSubclass);
        delete meta;
        return DefSubclassProc(hwnd, msg, wp, lp);
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

LRESULT CALLBACK RoundedUpDownProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                   UINT_PTR uIdSubclass, DWORD_PTR dwRefData) {
    auto* meta = reinterpret_cast<SubclassMeta*>(dwRefData);
    if (!meta || !meta->app) return DefSubclassProc(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_ERASEBKGND:
        return 1;

    case WM_MOUSEMOVE:
        if (!meta->hovered) {
            meta->hovered = true;
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;

    case WM_MOUSELEAVE:
        meta->hovered = false;
        InvalidateRect(hwnd, nullptr, FALSE);
        break;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdcOut = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        int w = rc.right - rc.left, h = rc.bottom - rc.top;
        if (w > 0 && h > 0) {
            HDC hdc = CreateCompatibleDC(hdcOut);
            HBITMAP hbm = CreateCompatibleBitmap(hdcOut, w, h);
            HGDIOBJ oldBm = SelectObject(hdc, hbm);

            HBRUSH br = CreateSolidBrush(meta->hovered ? RGB(241, 245, 249) : kBgCardWhite);
            FillRect(hdc, &rc, br);
            DeleteObject(br);

            Gdiplus::Graphics g(hdc);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            Gdiplus::Pen sepPen(ToGpColor(RGB(226, 232, 240)), 1.0f);
            g.DrawLine(&sepPen, 0.0f, 2.0f, 0.0f, static_cast<float>(h - 2));
            g.DrawLine(&sepPen, 2.0f, static_cast<float>(h / 2), static_cast<float>(w - 2), static_cast<float>(h / 2));

            Gdiplus::Pen arrPen(ToGpColor(meta->hovered ? kPrimaryBlue : kTextMuted), 1.5f);
            float cx = static_cast<float>(w) * 0.5f;
            float d  = static_cast<float>(std::max(2, meta->app->S(3)));
            // Up chevron
            float uy = static_cast<float>(h) * 0.27f;
            g.DrawLine(&arrPen, cx - d, uy + d * 0.45f, cx, uy - d * 0.55f);
            g.DrawLine(&arrPen, cx, uy - d * 0.55f, cx + d, uy + d * 0.45f);
            // Down chevron
            float dy = static_cast<float>(h) * 0.73f;
            g.DrawLine(&arrPen, cx - d, dy - d * 0.45f, cx, dy + d * 0.55f);
            g.DrawLine(&arrPen, cx, dy + d * 0.55f, cx + d, dy - d * 0.45f);

            BitBlt(hdcOut, 0, 0, w, h, hdc, 0, 0, SRCCOPY);
            SelectObject(hdc, oldBm);
            DeleteObject(hbm);
            DeleteDC(hdc);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_NCDESTROY:
        RemoveWindowSubclass(hwnd, RoundedUpDownProc, uIdSubclass);
        delete meta;
        return DefSubclassProc(hwnd, msg, wp, lp);
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

} // namespace

void InitGdiplusTheme(AppContext& app) noexcept {
    if (app.gdiplusToken != 0) return;
    Gdiplus::GdiplusStartupInput gsi;
    Gdiplus::GdiplusStartup(&app.gdiplusToken, &gsi, nullptr);
}

void ShutdownGdiplusTheme(AppContext& app) noexcept {
    if (app.gdiplusToken != 0) {
        Gdiplus::GdiplusShutdown(app.gdiplusToken);
        app.gdiplusToken = 0;
    }
}

void EnableWin11RoundWindowCorners(HWND hwnd) noexcept {
    if (!hwnd) return;
    // DWMWA_WINDOW_CORNER_PREFERENCE = 33, DWMWCP_ROUND = 2 (exact 8 DIP radius on Windows 11)
    DWORD pref = 2u;
    DwmSetWindowAttribute(hwnd, 33u, &pref, sizeof(pref));
}

void DrawRoundBoxAa(HDC hdc, const RECT& rc, COLORREF fillCol, COLORREF borderCol, float borderPx, int radiusPx) noexcept {
    float x = static_cast<float>(rc.left) + 0.5f;
    float y = static_cast<float>(rc.top)  + 0.5f;
    float w = static_cast<float>(rc.right - rc.left) - 1.0f;
    float h = static_cast<float>(rc.bottom - rc.top) - 1.0f;
    if (w <= 1.0f || h <= 1.0f) return;

    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);

    Gdiplus::GraphicsPath path;
    BuildRoundedPath(path, x, y, w, h, static_cast<float>(radiusPx));

    Gdiplus::SolidBrush fillBr(ToGpColor(fillCol));
    g.FillPath(&fillBr, &path);

    if (borderPx > 0.05f) {
        Gdiplus::Pen pen(ToGpColor(borderCol), borderPx);
        g.DrawPath(&pen, &path);
    }
}

void InstallRoundedButtonSubclass(HWND hBtn, AppContext* app, bool isPrimary, bool onPageBg) noexcept {
    if (!hBtn || !app) return;
    auto* meta = new SubclassMeta{ app, isPrimary, onPageBg, false, false };
    SetWindowSubclass(hBtn, RoundedButtonProc, 1, reinterpret_cast<DWORD_PTR>(meta));
}

void SetRoundedButtonPrimary(HWND hBtn, bool isPrimary) noexcept {
    if (!hBtn) return;
    DWORD_PTR refData = 0;
    if (GetWindowSubclass(hBtn, RoundedButtonProc, 1, &refData) && refData != 0) {
        auto* meta = reinterpret_cast<SubclassMeta*>(refData);
        if (meta->isPrimary != isPrimary) {
            meta->isPrimary = isPrimary;
            InvalidateRect(hBtn, nullptr, FALSE);
            UpdateWindow(hBtn);
        }
    }
}

void InstallRoundedComboSubclass(HWND hCmb, AppContext* app, bool onPageBg) noexcept {
    if (!hCmb || !app) return;
    auto* meta = new SubclassMeta{ app, false, onPageBg, false, false };
    SetWindowSubclass(hCmb, RoundedComboProc, 2, reinterpret_cast<DWORD_PTR>(meta));
}

void InstallRoundedUpDownSubclass(HWND hSpn, AppContext* app) noexcept {
    if (!hSpn || !app) return;
    auto* meta = new SubclassMeta{ app, false, false, false, false };
    SetWindowSubclass(hSpn, RoundedUpDownProc, 3, reinterpret_cast<DWORD_PTR>(meta));
}

void PaintMainWindowChrome(AppContext& app, HDC hdcOut) noexcept {
    RECT rcCli;
    GetClientRect(app.hwnd, &rcCli);
    int w = rcCli.right - rcCli.left, h = rcCli.bottom - rcCli.top;
    if (w <= 0 || h <= 0) return;

    HDC hdc = CreateCompatibleDC(hdcOut);
    HBITMAP hbm = CreateCompatibleBitmap(hdcOut, w, h);
    HGDIOBJ oldBm = SelectObject(hdc, hbm);

    HBRUSH bgBr = CreateSolidBrush(kBgMainPage);
    FillRect(hdc, &rcCli, bgBr);
    DeleteObject(bgBr);

    const int rad = app.R();

    // 1. Segmented Rounded Tab Bar (R = 8 DIP)
    DrawRoundBoxAa(hdc, app.rcTabBar, kBgTabTrack, RGB(214, 222, 234), 1.0f, rad);

    static const wchar_t* kTabLabels[kTabCount] = {
        L"1. 概览与监控",
        L"2. 性能与电压",
        L"3. 固件降压",
        L"4. 键盘与灯带",
        L"5. 屏幕与策略"
    };
    SetBkMode(hdc, TRANSPARENT);
    HGDIOBJ oldF = SelectObject(hdc, app.hBold);
    for (int i = 0; i < kTabCount; ++i) {
        const RECT& tr = app.rcTabItems[i];
        if (i == app.currentTab) {
            DrawRoundBoxAa(hdc, tr, kBgCardWhite, kPrimaryBlue, 1.5f, rad);
            SetTextColor(hdc, kPrimaryBlue);
        } else if (i == app.hoverTab) {
            DrawRoundBoxAa(hdc, tr, RGB(241, 245, 252), RGB(196, 208, 226), 1.0f, rad);
            SetTextColor(hdc, kTextDark);
        } else {
            SetTextColor(hdc, RGB(71, 85, 105));
        }
        RECT txtRc = tr;
        DrawTextW(hdc, kTabLabels[i], -1, &txtRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
    SelectObject(hdc, oldF);

    // 2. Outer Page Frame (R = 8 DIP)
    DrawRoundBoxAa(hdc, app.rcPageFrame, kBgMainPage, RGB(212, 221, 233), 1.2f, rad);

    // 3. Bottom Status Bar Card (R = 8 DIP)
    DrawRoundBoxAa(hdc, app.rcStatusFrame, kBgCardWhite, RGB(212, 221, 233), 1.2f, rad);

    BitBlt(hdcOut, 0, 0, w, h, hdc, 0, 0, SRCCOPY);
    SelectObject(hdc, oldBm);
    DeleteObject(hbm);
    DeleteDC(hdc);
}

int HitTestSegmentedTab(const AppContext& app, POINT pt) noexcept {
    for (int i = 0; i < kTabCount; ++i) {
        if (PtInRect(&app.rcTabItems[i], pt)) return i;
    }
    return -1;
}

} // namespace revolite
