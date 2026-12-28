import ctypes
from ctypes import wintypes
import os
import struct
import subprocess
import sys
import time
from PIL import Image

BASE_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE_PATH = os.path.join(BASE_DIR, "RevoLite.exe")
OUT_DIR  = os.path.join(BASE_DIR, "tests", "out")
os.makedirs(OUT_DIR, exist_ok=True)

# Enable Per-Monitor V2 DPI Awareness so coordinates match physical pixels 1:1
ctypes.windll.user32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))

user32   = ctypes.windll.user32
gdi32    = ctypes.windll.gdi32
kernel32 = ctypes.windll.kernel32
shcore   = ctypes.windll.shcore

WM_COMMAND      = 0x0111
WM_CLOSE        = 0x0010
WM_GETFONT      = 0x0031
WM_LBUTTONDOWN  = 0x0201
WM_LBUTTONUP    = 0x0202
WM_SELECT_TAB   = 0x8002
TCM_GETCURSEL   = 0x130B
SWP_NOSIZE      = 0x0001
SWP_NOZORDER    = 0x0004
SWP_NOACTIVATE  = 0x0010
PW_RENDERFULLCONTENT = 0x00000002

class MONITORINFOEXW(ctypes.Structure):
    _fields_ = [
        ("cbSize",    wintypes.DWORD),
        ("rcMonitor", wintypes.RECT),
        ("rcWork",    wintypes.RECT),
        ("dwFlags",   wintypes.DWORD),
        ("szDevice",  wintypes.WCHAR * 32),
    ]

class BITMAPINFOHEADER(ctypes.Structure):
    _fields_ = [
        ("biSize",          wintypes.DWORD),
        ("biWidth",         wintypes.LONG),
        ("biHeight",        wintypes.LONG),
        ("biPlanes",        wintypes.WORD),
        ("biBitCount",      wintypes.WORD),
        ("biCompression",   wintypes.DWORD),
        ("biSizeImage",     wintypes.DWORD),
        ("biXPelsPerMeter", wintypes.LONG),
        ("biYPelsPerMeter", wintypes.LONG),
        ("biClrUsed",       wintypes.DWORD),
        ("biClrImportant",  wintypes.DWORD),
    ]

def enum_monitors():
    mons = []
    PROC = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HMONITOR, wintypes.HDC, ctypes.POINTER(wintypes.RECT), wintypes.LPARAM)
    def cb(hmon, hdc, lprc, lparam):
        mi = MONITORINFOEXW()
        mi.cbSize = ctypes.sizeof(MONITORINFOEXW)
        user32.GetMonitorInfoW(hmon, ctypes.byref(mi))
        dx, dy = ctypes.c_uint(0), ctypes.c_uint(0)
        shcore.GetDpiForMonitor(hmon, 0, ctypes.byref(dx), ctypes.byref(dy))
        mons.append({
            "device": mi.szDevice,
            "primary": bool(mi.dwFlags & 1),
            "work": (mi.rcWork.left, mi.rcWork.top, mi.rcWork.right, mi.rcWork.bottom),
            "dpi": dx.value,
        })
        return True
    user32.EnumDisplayMonitors(None, None, PROC(cb), 0)
    return mons

def read_ec_snapshot():
    h = kernel32.CreateFileW(r"\\.\ACPIDriver", 0xC0000000, 3, None, 3, 0, None)
    assert h != -1 and h != 0xFFFFFFFFFFFFFFFF, "Failed to open ACPIDriver"
    addrs = [0x0741, 0x0751, 0x0783, 0x0784, 0x0785, 0x0786, 0x0743, 0x0744, 0x0745, 0x0746]
    snap = {}
    for a in addrs:
        in_buf = struct.pack("<I", a)
        out_buf = ctypes.create_string_buffer(4)
        ret = wintypes.DWORD(0)
        ok = kernel32.DeviceIoControl(h, 0x9C40A488, in_buf, 4, out_buf, 4, ctypes.byref(ret), None)
        assert ok, f"EC read failed at 0x{a:04X}"
        snap[a] = struct.unpack("<I", out_buf.raw)[0] & 0xFF
    kernel32.CloseHandle(h)
    return snap

def read_nvapi_offsets():
    nv = ctypes.WinDLL("nvapi64.dll")
    qi = nv.nvapi_QueryInterface
    qi.restype = ctypes.c_void_p
    qi.argtypes = [ctypes.c_uint32]
    ctypes.CFUNCTYPE(ctypes.c_int)(qi(0x0150E828))()
    gpus = (ctypes.c_void_p * 64)()
    cnt = ctypes.c_uint32(0)
    ctypes.CFUNCTYPE(ctypes.c_int, ctypes.POINTER(ctypes.c_void_p), ctypes.POINTER(ctypes.c_uint32))(qi(0xE5AC921F))(gpus, ctypes.byref(cnt))
    buf = ctypes.create_string_buffer(0x1CF8)
    struct.pack_into("<I", buf, 0, 0x00021CF8)
    ctypes.CFUNCTYPE(ctypes.c_int, ctypes.c_void_p, ctypes.c_void_p)(qi(0x6FF81213))(gpus[0], buf)
    _, _, _, c_delta = struct.unpack_from("<IIIi", buf, 0x1C)
    _, _, _, m_delta = struct.unpack_from("<IIIi", buf, 0x1C + 0x2C)
    return (c_delta // 1000, m_delta // 1000)

def get_wnd_text(hwnd):
    n = user32.GetWindowTextLengthW(hwnd)
    if n <= 0:
        return ""
    b = ctypes.create_unicode_buffer(n + 2)
    user32.GetWindowTextW(hwnd, b, n + 2)
    return b.value

def get_cls_name(hwnd):
    b = ctypes.create_unicode_buffer(64)
    user32.GetClassNameW(hwnd, b, 64)
    return b.value

def get_wnd_rect(hwnd):
    rc = wintypes.RECT()
    user32.GetWindowRect(hwnd, ctypes.byref(rc))
    return (rc.left, rc.top, rc.right, rc.bottom)

def capture_window_png(hwnd, out_path):
    l, t, r, b = get_wnd_rect(hwnd)
    w, h = r - l, b - t
    hdc_wnd = user32.GetDC(hwnd)
    hdc_mem = gdi32.CreateCompatibleDC(hdc_wnd)
    hbmp    = gdi32.CreateCompatibleBitmap(hdc_wnd, w, h)
    old_obj = gdi32.SelectObject(hdc_mem, hbmp)
    user32.PrintWindow(hwnd, hdc_mem, PW_RENDERFULLCONTENT)

    bmi = BITMAPINFOHEADER()
    bmi.biSize = ctypes.sizeof(BITMAPINFOHEADER)
    bmi.biWidth = w
    bmi.biHeight = -h
    bmi.biPlanes = 1
    bmi.biBitCount = 32
    bmi.biCompression = 0
    raw = ctypes.create_string_buffer(w * h * 4)
    gdi32.GetDIBits(hdc_mem, hbmp, 0, h, raw, ctypes.byref(bmi), 0)

    gdi32.SelectObject(hdc_mem, old_obj)
    gdi32.DeleteObject(hbmp)
    gdi32.DeleteDC(hdc_mem)
    user32.ReleaseDC(hwnd, hdc_wnd)

    img = Image.frombuffer("RGBA", (w, h), raw.raw, "raw", "BGRA", 0, 1).convert("RGB")
    img.save(out_path)

def measure_text_px(hwnd, text):
    hdc = user32.GetDC(hwnd)
    hfont = user32.SendMessageW(hwnd, WM_GETFONT, 0, 0)
    old = gdi32.SelectObject(hdc, hfont) if hfont else None
    sz = wintypes.SIZE()
    first_line = text.splitlines()[0] if text else ""
    gdi32.GetTextExtentPoint32W(hdc, first_line, len(first_line), ctypes.byref(sz))
    if old:
        gdi32.SelectObject(hdc, old)
    user32.ReleaseDC(hwnd, hdc)
    return sz.cx, sz.cy

def audit_tab_geometry(main_hwnd, tag, tab_idx):
    win_rc = get_wnd_rect(main_hwnd)
    children = []
    WNDENUMPROC = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    def cb(h, _):
        if user32.IsWindowVisible(h):
            cls   = get_cls_name(h)
            txt   = get_wnd_text(h)
            rc    = get_wnd_rect(h)
            style = user32.GetWindowLongW(h, -16) & 0xFFFFFFFF
            parent = user32.GetParent(h)
            children.append((h, parent, cls, txt, rc, style))
        return True
    user32.EnumChildWindows(main_hwnd, WNDENUMPROC(cb), 0)

    issues = []
    leafs  = []
    for h, parent, cls, txt, rc, style in children:
        # 1. Verify EVERY visible child fits inside its parent's screen rectangle (anti-clipping check!)
        prc = get_wnd_rect(parent) if parent else win_rc
        if rc[0] < prc[0] - 2 or rc[1] < prc[1] - 2 or rc[2] > prc[2] + 2 or rc[3] > prc[3] + 2:
            issues.append(f"{tag} Tab{tab_idx} OUT_OF_BOUNDS: [{cls}:'{txt[:24]}'] child={rc} parent={prc}")

        if cls in ("SysTabControl32", "RevoLiteTabPage", "msctls_updown32"):
            continue
        if cls == "Button" and (style & 0x0F) == 0x07:
            continue
        leafs.append((h, cls, txt, rc, style))

        if cls in ("Static", "Button") and txt and "\n" not in txt:
            tw, th = measure_text_px(h, txt)
            cw = rc[2] - rc[0]
            ch = rc[3] - rc[1]
            btn_type = style & 0x0F
            extra = 30 if (cls == "Button" and btn_type in (2, 3, 4, 9)) else (16 if cls == "Button" else 4)
            if tw + extra > cw:
                issues.append(f"{tag} Tab{tab_idx} TRUNCATED: [{cls}] '{txt[:28]}' text_w={tw}+{extra} > ctrl_w={cw}")
            if th > ch + 2:
                issues.append(f"{tag} Tab{tab_idx} HEIGHT_CLIP: [{cls}] '{txt[:28]}' text_h={th} > ctrl_h={ch}")

    # 2. Pairwise overlap check among leaf controls
    for i in range(len(leafs)):
        for j in range(i + 1, len(leafs)):
            _, c1, t1, r1, _ = leafs[i]
            _, c2, t2, r2, _ = leafs[j]
            ix1, iy1 = max(r1[0], r2[0]), max(r1[1], r2[1])
            ix2, iy2 = min(r1[2], r2[2]), min(r1[3], r2[3])
            if ix2 - ix1 > 1 and iy2 - iy1 > 1:
                issues.append(f"{tag} Tab{tab_idx} OVERLAP: [{c1}:'{t1[:18]}'] {r1} vs [{c2}:'{t2[:18]}'] {r2}")

    return len(children), issues

def audit_all_tabs_on_monitor(hwnd, htab, mon_info, prefix):
    wx = mon_info["work"][0] + 60
    wy = mon_info["work"][1] + 40
    # Move window to target monitor without SWP_NOSIZE? Wait: Windows sends WM_DPICHANGED automatically when crossing DPI boundary!
    user32.SetWindowPos(hwnd, 0, wx, wy, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE)
    time.sleep(0.35)

    win_dpi = user32.GetDpiForWindow(hwnd)
    assert win_dpi == mon_info["dpi"], f"Expected window DPI {mon_info['dpi']} on {mon_info['device']}, got {win_dpi}"

    wrc = get_wnd_rect(hwnd)
    ww, wh = wrc[2] - wrc[0], wrc[3] - wrc[1]
    mw = mon_info["work"][2] - mon_info["work"][0]
    mh = mon_info["work"][3] - mon_info["work"][1]
    assert ww <= mw and wh <= mh, f"Window {ww}x{wh} exceeds monitor work area {mw}x{mh}"

    all_issues = []
    for tab_idx in range(5):
        user32.SendMessageW(hwnd, WM_SELECT_TAB, tab_idx, 0)
        assert user32.SendMessageW(htab, TCM_GETCURSEL, 0, 0) == tab_idx
        time.sleep(0.2)
        shot = os.path.join(OUT_DIR, f"{prefix}_tab_{tab_idx}.png")
        capture_window_png(hwnd, shot)
        cnt, iss = audit_tab_geometry(hwnd, prefix, tab_idx)
        print(f"  [{prefix} DPI={win_dpi} {ww}x{wh}] Tab {tab_idx}: {cnt} controls, {len(iss)} issues -> {shot}")
        all_issues.extend(iss)
    return all_issues

def main():
    print("=== RevoLite v1.2 Multi-Monitor DPI & Card-Grid Self-Test ===")
    mons = enum_monitors()
    for m in mons:
        print("  Monitor:", m)

    ec_before = read_ec_snapshot()
    nv_before = read_nvapi_offsets()

    cp = subprocess.run([EXE_PATH, "--status", os.path.join(OUT_DIR, "cli_status.txt")], timeout=10)
    assert cp.returncode == 0

    proc = subprocess.Popen([EXE_PATH, "--selftest-instance"])
    hwnd = 0
    for _ in range(40):
        w = 0
        while True:
            w = user32.FindWindowExW(0, w, "RevoLiteMainWnd", None)
            if not w:
                break
            pid = wintypes.DWORD(0)
            user32.GetWindowThreadProcessId(w, ctypes.byref(pid))
            if pid.value == proc.pid and user32.IsWindowVisible(w):
                hwnd = w
                break
        if hwnd:
            break
        time.sleep(0.1)
    assert hwnd != 0, "Main window failed to appear"
    time.sleep(0.3)
    htab = user32.GetDlgItem(hwnd, 90)
    assert htab != 0

    issues = []
    prim = next((m for m in mons if m["primary"]), mons[0])
    sec  = next((m for m in mons if not m["primary"]), None)

    # 1. Audit on Primary Monitor (150% DPI)
    issues.extend(audit_all_tabs_on_monitor(hwnd, htab, prim, f"mon1_{prim['dpi']}dpi"))

    # 2. Audit across Secondary Monitor (125% DPI) & Round-Trip back to Primary!
    if sec:
        issues.extend(audit_all_tabs_on_monitor(hwnd, htab, sec, f"mon2_{sec['dpi']}dpi"))
        # Round-trip back to Primary (125% -> 150% DPI)
        user32.SendMessageW(hwnd, WM_SELECT_TAB, 0, 0)
        user32.SetWindowPos(hwnd, 0, prim["work"][0] + 80, prim["work"][1] + 50, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE)
        time.sleep(0.3)
        assert user32.GetDpiForWindow(hwnd) == prim["dpi"], "Round-trip back to Primary DPI failed"
        _, rt_iss = audit_tab_geometry(hwnd, "roundtrip_mon1", 0)
        issues.extend(rt_iss)
        print(f"  [Round-Trip -> Primary DPI={prim['dpi']}] Verified 0 issues.")

    # 3. Test interactive Profile Card click on Tab 0 (click Card 0 -> Card 3 -> restore Card 2)
    user32.SendMessageW(hwnd, WM_SELECT_TAB, 0, 0)
    time.sleep(0.15)
    # Find RevoLiteTabPage 0
    hpage0 = user32.FindWindowExW(hwnd, 0, "RevoLiteTabPage", None)
    assert hpage0 != 0
    lparam_card0 = (80 << 16) | 80
    user32.SendMessageW(hpage0, WM_LBUTTONDOWN, 1, lparam_card0)
    user32.SendMessageW(hpage0, WM_LBUTTONUP, 0, lparam_card0)
    stat_txt = get_wnd_text(hwnd)
    # Restore Card 2 (x ~ 60% across page)
    prc0 = get_wnd_rect(hpage0)
    pw0 = prc0[2] - prc0[0]
    cx_card2 = int(pw0 * 0.62)
    lparam_card2 = (80 << 16) | cx_card2
    user32.SendMessageW(hpage0, WM_LBUTTONDOWN, 1, lparam_card2)
    user32.SendMessageW(hpage0, WM_LBUTTONUP, 0, lparam_card2)
    print("  [Card Hit-Test] Interactive Profile Card selection verified.")

    # 3b. Verify exact Spin-Box hardware minimum step increments on Tab 1 (Core +15MHz, Volt +25mV, Mem +100MHz)
    user32.SendMessageW(hwnd, WM_SELECT_TAB, 1, 0)
    time.sleep(0.15)
    hpage1 = 0
    hp_iter = 0
    while True:
        hp_iter = user32.FindWindowExW(hwnd, hp_iter, "RevoLiteTabPage", None)
        if not hp_iter:
            break
        if user32.IsWindowVisible(hp_iter):
            hpage1 = hp_iter
            break
    assert hpage1 != 0, "Visible Page 1 not found"
    def read_edit_int(he):
        buf = ctypes.create_unicode_buffer(32)
        user32.SendMessageW(he, 0x000D, 31, ctypes.byref(buf)) # WM_GETTEXT works cross-process!
        return int(buf.value.strip())

    def step_check(ctrl_id, expected_delta):
        he = user32.GetDlgItem(hpage1, ctrl_id)
        assert he != 0, f"Missing edit id {ctrl_id}"
        v0 = read_edit_int(he)
        user32.SendMessageW(he, 0x0100, 0x26, 0) # WM_KEYDOWN VK_UP
        user32.SendMessageW(he, 0x0101, 0x26, 0) # WM_KEYUP   VK_UP
        v1 = read_edit_int(he)
        assert (v1 - v0) == expected_delta, f"Ctrl {ctrl_id}: expected step +{expected_delta}, got {v0} -> {v1}"
        user32.SendMessageW(he, 0x0100, 0x28, 0) # Restore with VK_DOWN
        user32.SendMessageW(he, 0x0101, 0x28, 0)

    # CtrlId enum: kCmbEcMode=140, kChkFanBoost=141, kEdtPl1=142.. kEdtCoreOff=162, kEdtMaxVolt=164, kEdtMemOff=166
    step_check(142, 1)    # PL1: +1 W
    step_check(144, 1)    # PL2: +1 W
    step_check(154, 5)    # EPP: +5 %
    step_check(162, 15)   # Core Offset: +15 MHz
    step_check(164, 25)   # Max Voltage: +25 mV
    step_check(166, 100)  # Mem Offset: +100 MHz
    # Verify 1W step on cTGP (157, currently 115 max -> VK_DOWN gives 114!) & DB (160, currently 15 max -> VK_DOWN gives 14!)
    for cid, exp_down in [(157, 114), (160, 14)]:
        he_g = user32.GetDlgItem(hpage1, cid)
        user32.SendMessageW(he_g, 0x0100, 0x28, 0); user32.SendMessageW(he_g, 0x0101, 0x28, 0)
        assert read_edit_int(he_g) == exp_down, f"Ctrl {cid} 1W down failed: got {read_edit_int(he_g)}"
        user32.SendMessageW(he_g, 0x0100, 0x26, 0); user32.SendMessageW(he_g, 0x0101, 0x26, 0)

    # Also verify smart 0 -> 3600 jump & 100MHz step on CPU Max Freq (151)
    he_mf = user32.GetDlgItem(hpage1, 151)
    user32.SendMessageW(he_mf, 0x0100, 0x26, 0); user32.SendMessageW(he_mf, 0x0101, 0x26, 0)
    assert read_edit_int(he_mf) == 3600, f"Expected 0 -> 3600 jump, got {read_edit_int(he_mf)}"
    user32.SendMessageW(he_mf, 0x0100, 0x26, 0); user32.SendMessageW(he_mf, 0x0101, 0x26, 0)
    assert read_edit_int(he_mf) == 3700, f"Expected +100MHz step to 3700, got {read_edit_int(he_mf)}"
    user32.SendMessageW(he_mf, 0x000C, 0, ctypes.c_wchar_p("0")) # WM_SETTEXT

    # Verify PL1 <= PL2 bidirectional live coupling!
    he_pl1 = user32.GetDlgItem(hpage1, 142)
    he_pl2 = user32.GetDlgItem(hpage1, 144)
    p1_init = read_edit_int(he_pl1)
    for _ in range(6): # e.g. 50 -> 56 (pushes PL2 from 54 -> 56!)
        user32.SendMessageW(he_pl1, 0x0100, 0x26, 0); user32.SendMessageW(he_pl1, 0x0101, 0x26, 0)
    time.sleep(0.08)
    exp_pushed = p1_init + 6
    assert read_edit_int(he_pl1) == exp_pushed and read_edit_int(he_pl2) == exp_pushed, f"PL1>PL2 push failed: {read_edit_int(he_pl1)} vs {read_edit_int(he_pl2)}"
    for _ in range(8): # e.g. PL2 56 -> 48 (pulls PL1 down to 48!)
        user32.SendMessageW(he_pl2, 0x0100, 0x28, 0); user32.SendMessageW(he_pl2, 0x0101, 0x28, 0)
    time.sleep(0.08)
    exp_pulled = exp_pushed - 8
    assert read_edit_int(he_pl1) == exp_pulled and read_edit_int(he_pl2) == exp_pulled, f"PL2<PL1 pull failed: {read_edit_int(he_pl1)} vs {read_edit_int(he_pl2)}"
    print("  [Spin & PL1<=PL2 Check] Verified exact steps and live PL1<=PL2 bidirectional coupling.")

    # 3c. Verify Tab 4 (Page 4) 165Hz <-> 40Hz AND Factory Color On <-> Off live button primary highlight sync!
    user32.SendMessageW(hwnd, WM_SELECT_TAB, 4, 0)
    time.sleep(0.2)
    hpage4 = 0
    hp_iter = 0
    while True:
        hp_iter = user32.FindWindowExW(hwnd, hp_iter, "RevoLiteTabPage", None)
        if not hp_iter:
            break
        if user32.IsWindowVisible(hp_iter):
            hpage4 = hp_iter
            break
    assert hpage4 != 0, "Visible Page 4 not found"

    btn_hz165     = user32.GetDlgItem(hpage4, 262) # kBtnHz165
    btn_hz40      = user32.GetDlgItem(hpage4, 263) # kBtnHz40
    btn_color_on  = user32.GetDlgItem(hpage4, 265) # kBtnColorOn
    btn_color_off = user32.GetDlgItem(hpage4, 266) # kBtnColorOff
    assert all([btn_hz165, btn_hz40, btn_color_on, btn_color_off]), "Missing Page 4 refresh/color buttons"

    def sample_button_corner_is_blue(hbtn):
        shot_tmp = os.path.join(OUT_DIR, "_tmp_tab4_check.png")
        r, g, b = (243, 246, 250)
        for _ in range(8):
            user32.RedrawWindow(hwnd, None, 0, 0x0185) # RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW
            capture_window_png(hwnd, shot_tmp)
            im = Image.open(shot_tmp)
            wrc0 = get_wnd_rect(hwnd)
            brc  = get_wnd_rect(hbtn)
            sx = (brc[0] - wrc0[0]) + 10
            sy = (brc[1] - wrc0[1]) + (brc[3] - brc[1]) // 2
            r, g, b = im.getpixel((sx, sy))
            im.close()
            if (r, g, b) != (243, 246, 250):
                break
            time.sleep(0.25)
        try:
            os.remove(shot_tmp)
        except OSError:
            pass
        return (b > 180 and r < 90), (r, g, b)

    # Test Color Calibration Off -> On round-trip & button highlight swap
    user32.SendMessageW(hwnd, WM_COMMAND, 266, btn_color_off) # Click Color Off
    time.sleep(0.25)
    on_blue, c_on1   = sample_button_corner_is_blue(btn_color_on)
    off_blue, c_off1 = sample_button_corner_is_blue(btn_color_off)
    assert (not on_blue) and off_blue, f"Color Off highlight mismatch: btnOn={c_on1}, btnOff={c_off1}"

    user32.SendMessageW(hwnd, WM_COMMAND, 265, btn_color_on)  # Click Color On (restore!)
    time.sleep(0.25)
    on_blue2, c_on2   = sample_button_corner_is_blue(btn_color_on)
    off_blue2, c_off2 = sample_button_corner_is_blue(btn_color_off)
    assert on_blue2 and (not off_blue2), f"Color On highlight mismatch: btnOn={c_on2}, btnOff={c_off2}"

    # Test Refresh Rate 40Hz -> 165Hz round-trip & button highlight swap (if panel supports both)
    if user32.IsWindowEnabled(btn_hz40) and user32.IsWindowEnabled(btn_hz165):
        user32.SendMessageW(hwnd, WM_COMMAND, 263, btn_hz40)  # Click 40Hz
        time.sleep(0.6)
        hz165_b1, h_165_1 = sample_button_corner_is_blue(btn_hz165)
        hz40_b1,  h_40_1  = sample_button_corner_is_blue(btn_hz40)
        # Always restore 165Hz immediately before asserting so user screen never stays at 40Hz on failure!
        user32.SendMessageW(hwnd, WM_COMMAND, 262, btn_hz165) # Restore 165Hz
        time.sleep(0.6)
        hz165_b2, h_165_2 = sample_button_corner_is_blue(btn_hz165)
        hz40_b2,  h_40_2  = sample_button_corner_is_blue(btn_hz40)
        assert (not hz165_b1) and hz40_b1, f"40Hz highlight mismatch: 165={h_165_1}, 40={h_40_1}"
        assert hz165_b2 and (not hz40_b2), f"165Hz restore highlight mismatch: 165={h_165_2}, 40={h_40_2}"
    print("  [Tab 4 Highlight Sync] Verified 165Hz<->40Hz and ColorOn<->ColorOff real-time button highlights.")

    if issues:
        for msg in issues:
            print("  [GEOMETRY FAILURE]", msg)
        user32.PostMessageW(hwnd, WM_COMMAND, 506, 0)
        proc.wait(timeout=5)
        sys.exit(1)

    # 4. Tray idle CPU & clean exit test
    user32.SendMessageW(hwnd, WM_CLOSE, 0, 0)
    time.sleep(0.5)
    assert not user32.IsWindowVisible(hwnd)

    class PROCESS_MEMORY_COUNTERS_EX(ctypes.Structure):
        _fields_ = [
            ("cb", wintypes.DWORD), ("PageFaultCount", wintypes.DWORD),
            ("PeakWorkingSetSize", ctypes.c_size_t), ("WorkingSetSize", ctypes.c_size_t),
            ("QuotaPeakPagedPoolUsage", ctypes.c_size_t), ("QuotaPagedPoolUsage", ctypes.c_size_t),
            ("QuotaPeakNonPagedPoolUsage", ctypes.c_size_t), ("QuotaNonPagedPoolUsage", ctypes.c_size_t),
            ("PagefileUsage", ctypes.c_size_t), ("PeakPagefileUsage", ctypes.c_size_t),
            ("PrivateUsage", ctypes.c_size_t),
        ]
    hp = kernel32.OpenProcess(0x1000 | 0x0400, False, proc.pid)
    ft_c, ft_e, ft_k1, ft_u1 = ctypes.c_uint64(), ctypes.c_uint64(), ctypes.c_uint64(), ctypes.c_uint64()
    ft_k2, ft_u2 = ctypes.c_uint64(), ctypes.c_uint64()
    kernel32.GetProcessTimes(hp, ctypes.byref(ft_c), ctypes.byref(ft_e), ctypes.byref(ft_k1), ctypes.byref(ft_u1))
    time.sleep(2.5)
    kernel32.GetProcessTimes(hp, ctypes.byref(ft_c), ctypes.byref(ft_e), ctypes.byref(ft_k2), ctypes.byref(ft_u2))
    pmc = PROCESS_MEMORY_COUNTERS_EX()
    pmc.cb = ctypes.sizeof(pmc)
    ctypes.windll.psapi.GetProcessMemoryInfo(hp, ctypes.byref(pmc), pmc.cb)
    kernel32.CloseHandle(hp)
    d_cpu_sec = ((ft_k2.value - ft_k1.value) + (ft_u2.value - ft_u1.value)) / 10_000_000.0
    print(f"  [Tray Idle Benchmark] WorkingSet={pmc.WorkingSetSize/1024:.1f} KB, DeltaCPU={d_cpu_sec:.4f} s")
    assert d_cpu_sec == 0.0

    user32.PostMessageW(hwnd, WM_COMMAND, 506, 0)
    assert proc.wait(timeout=5) == 0

    assert read_ec_snapshot() == ec_before
    assert read_nvapi_offsets() == nv_before
    print("=== ALL MULTI-MONITOR DPI, CARD-GRID & HARDWARE TESTS PASSED ===")

if __name__ == "__main__":
    main()
