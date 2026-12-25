import ctypes
import json
import os
import struct
import subprocess
import threading
import time

BASE_DIR  = r"D:\Data Development\DSH PC analysis\RevoLite"
VRAM_EXE  = os.path.join(BASE_DIR, "tests", "gpu_vram_bench.exe")
OUT_JSON  = os.path.join(BASE_DIR, "tests", "out", "vram_sweep_results.json")
LIVE_LOG  = os.path.join(BASE_DIR, "tests", "out", "vram_sweep_live.log")
os.makedirs(os.path.dirname(OUT_JSON), exist_ok=True)

def log(msg):
    print(msg, flush=True)
    with open(LIVE_LOG, "a", encoding="utf-8") as f:
        f.write(msg + "\n")

nvapi = ctypes.WinDLL("nvapi64.dll")
nvml  = ctypes.WinDLL("nvml.dll")
qi    = nvapi.nvapi_QueryInterface
qi.restype  = ctypes.c_void_p
qi.argtypes = [ctypes.c_uint32]

def nv_fn(fid, res=ctypes.c_int, *args):
    p = qi(fid)
    return ctypes.CFUNCTYPE(res, *args)(p) if p else None

assert nv_fn(0x0150E828)() == 0
gpus = (ctypes.c_void_p * 64)()
gcnt = ctypes.c_uint32(0)
assert nv_fn(0xE5AC921F, ctypes.c_int, ctypes.POINTER(ctypes.c_void_p), ctypes.POINTER(ctypes.c_uint32))(gpus, ctypes.byref(gcnt)) == 0
H_GPU = gpus[0]

fn_get_pstates20 = nv_fn(0x6FF81213, ctypes.c_int, ctypes.c_void_p, ctypes.c_void_p)
fn_set_pstates20 = nv_fn(0x0F4DAE6B, ctypes.c_int, ctypes.c_void_p, ctypes.c_void_p)
fn_get_mask      = nv_fn(0x507B4B59, ctypes.c_int, ctypes.c_void_p, ctypes.c_void_p)
fn_get_vf_stat   = nv_fn(0x21537AD4, ctypes.c_int, ctypes.c_void_p, ctypes.c_void_p)
fn_get_vf_table  = nv_fn(0x23F1B133, ctypes.c_int, ctypes.c_void_p, ctypes.c_void_p)
fn_set_vf_table  = nv_fn(0x0733E009, ctypes.c_int, ctypes.c_void_p, ctypes.c_void_p)
fn_get_volt      = nv_fn(0x465F9BCF, ctypes.c_int, ctypes.c_void_p, ctypes.c_void_p)

assert nvml.nvmlInit_v2() == 0
H_NVML = ctypes.c_void_p()
assert nvml.nvmlDeviceGetHandleByIndex_v2(0, ctypes.byref(H_NVML)) == 0

def get_pstate_offsets():
    buf = ctypes.create_string_buffer(0x1CF8)
    struct.pack_into("<I", buf, 0, 0x00021CF8)
    assert fn_get_pstates20(H_GPU, buf) == 0
    _, _, _, c_khz = struct.unpack_from("<IIIi", buf, 0x1C)
    _, _, _, m_khz = struct.unpack_from("<IIIi", buf, 0x1C + 0x2C)
    return (c_khz // 1000, m_khz // 1000)

def set_pstate_offsets(core_mhz, mem_mhz):
    for dom, val in [(0, core_mhz), (4, mem_mhz)]:
        buf = ctypes.create_string_buffer(0x1CF8)
        struct.pack_into("<I", buf, 0x00, 0x00021CF8)
        struct.pack_into("<I", buf, 0x08, 1)
        struct.pack_into("<I", buf, 0x0C, 1)
        struct.pack_into("<I", buf, 0x14, 0)
        struct.pack_into("<I", buf, 0x1C, dom)
        struct.pack_into("<i", buf, 0x28, int(val) * 1000)
        st = fn_set_pstates20(H_GPU, buf)
        assert st == 0, f"SetPstates20 dom={dom} val={val} failed st={st}"

def get_vf_mask():
    mbuf = ctypes.create_string_buffer(6188)
    struct.pack_into("<I", mbuf, 0, 6188 | (1 << 16))
    assert fn_get_mask(H_GPU, mbuf) == 0
    return mbuf.raw[4:36]

def read_vf_curve():
    mask = get_vf_mask()
    sbuf = ctypes.create_string_buffer(7208)
    struct.pack_into("<I", sbuf, 0, 7208 | (1 << 16))
    ctypes.memmove(ctypes.addressof(sbuf) + 4, mask, 32)
    assert fn_get_vf_stat(H_GPU, sbuf) == 0

    cbuf = ctypes.create_string_buffer(9248)
    struct.pack_into("<I", cbuf, 0, 9248 | (1 << 16))
    ctypes.memmove(ctypes.addressof(cbuf) + 4, mask, 32)
    assert fn_get_vf_table(H_GPU, cbuf) == 0

    pts = []
    e = 0x40
    idx = 0
    while e + 28 <= 7208:
        etype, freq_khz, volt_uv = struct.unpack_from("<iii", sbuf, e + 4)
        if etype != 0 or volt_uv < 300000 or volt_uv > 1300000: break
        if pts and volt_uv <= pts[-1]["volt_uv"]: break
        delta_khz = 0
        if idx >= 1:
            pos = 0x64 + (idx - 1) * 36 + 0x18
            delta_khz = struct.unpack_from("<i", cbuf, pos)[0]
        pts.append({
            "volt_uv": volt_uv,
            "volt_mv": volt_uv / 1000.0,
            "delta_mhz": delta_khz // 1000,
            "stock_mhz": (freq_khz - delta_khz) // 1000,
        })
        e += 28
        idx += 1
    return pts

def write_vf_deltas_mhz(deltas_mhz):
    mask = get_vf_mask()
    cbuf = ctypes.create_string_buffer(9248)
    ver  = 9248 | (1 << 16)
    struct.pack_into("<I", cbuf, 0, ver)
    ctypes.memmove(ctypes.addressof(cbuf) + 4, mask, 32)
    assert fn_get_vf_table(H_GPU, cbuf) == 0
    for i in range(1, len(deltas_mhz)):
        pos = 0x64 + (i - 1) * 36 + 0x18
        struct.pack_into("<i", cbuf, pos, int(deltas_mhz[i]) * 1000)
    struct.pack_into("<I", cbuf, 0, ver)
    ctypes.memmove(ctypes.addressof(cbuf) + 4, mask, 32)
    assert fn_set_vf_table(H_GPU, cbuf) == 0

def apply_core_vf_and_vram(base_pts, core_off_mhz, cap_mv, mem_off_mhz):
    set_pstate_offsets(0, mem_off_mhz)
    cap_idx = min(range(len(base_pts)), key=lambda i: abs(base_pts[i]["volt_mv"] - cap_mv))
    target_cap_freq = base_pts[cap_idx]["stock_mhz"] + int(core_off_mhz)
    deltas = [0] * len(base_pts)
    prev_eff = base_pts[0]["stock_mhz"]
    for i in range(1, len(base_pts)):
        stock = base_pts[i]["stock_mhz"]
        eff = max(prev_eff, min(stock + int(core_off_mhz), target_cap_freq)) if i <= cap_idx else target_cap_freq
        deltas[i] = max(-1500, min(1000, eff - stock))
        prev_eff = stock + deltas[i]
    write_vf_deltas_mhz(deltas)

def read_sample():
    v_mv = 0.0
    if fn_get_volt:
        vb = ctypes.create_string_buffer(0x4C)
        struct.pack_into("<I", vb, 0, 0x4C | (1 << 16))
        if fn_get_volt(H_GPU, vb) == 0:
            v_mv = struct.unpack_from("<I", vb, 0x28)[0] / 1000.0
    pwr, tmp, cclk, mclk = ctypes.c_uint32(0), ctypes.c_uint32(0), ctypes.c_uint32(0), ctypes.c_uint32(0)
    nvml.nvmlDeviceGetPowerUsage(H_NVML, ctypes.byref(pwr))
    nvml.nvmlDeviceGetTemperature(H_NVML, 0, ctypes.byref(tmp))
    nvml.nvmlDeviceGetClockInfo(H_NVML, 0, ctypes.byref(cclk))
    nvml.nvmlDeviceGetClockInfo(H_NVML, 2, ctypes.byref(mclk))
    return {
        "volt_mv": v_mv,
        "power_w": pwr.value / 1000.0,
        "temp_c": int(tmp.value),
        "core_mhz": int(cclk.value),
        "mem_mhz": int(mclk.value),
    }

def run_pass(mode, duration_s, alu_iters=28):
    samples = []
    stop_ev = threading.Event()
    def sampler():
        time.sleep(1.8)
        while not stop_ev.is_set():
            samples.append(read_sample())
            time.sleep(0.20)
    th = threading.Thread(target=sampler, daemon=True)
    th.start()
    try:
        cp = subprocess.run([VRAM_EXE, str(mode), f"{duration_s:.1f}", str(alu_iters)],
                            capture_output=True, text=True, timeout=duration_s + 15)
    except subprocess.TimeoutExpired:
        stop_ev.set()
        return {"stable": False, "reason": "TIMEOUT"}
    finally:
        stop_ev.set()
        th.join(timeout=2.0)

    out = (cp.stdout or "").strip()
    if cp.returncode != 0 or not out.startswith("OK "):
        return {"stable": False, "reason": out or cp.stderr.strip()}
    kv = dict(x.split("=") for x in out.split()[1:])
    if not samples:
        samples.append(read_sample())
    return {
        "stable": True,
        "fps": round(float(kv["fps"]), 2),
        "gbps": round(float(kv["gbps"]), 2),
        "avg_power_w": round(sum(s["power_w"] for s in samples) / len(samples), 1),
        "max_power_w": round(max(s["power_w"] for s in samples), 1),
        "avg_core_mhz": round(sum(s["core_mhz"] for s in samples) / len(samples), 0),
        "avg_mem_mhz": round(sum(s["mem_mhz"] for s in samples) / len(samples), 0),
        "avg_volt_mv": round(sum(s["volt_mv"] for s in samples) / len(samples), 1),
        "max_temp_c": max(s["temp_c"] for s in samples),
    }

def main():
    if os.path.exists(LIVE_LOG): os.remove(LIVE_LOG)
    saved_core_pstate, saved_mem_pstate = get_pstate_offsets()
    init_pts = read_vf_curve()
    saved_vf_deltas = [p["delta_mhz"] for p in init_pts]
    log(f"[Init] Saved pre-test GPU state: Pstates=({saved_core_pstate}, {saved_mem_pstate}), VF_mid_delta={saved_vf_deltas[44]}")

    results = {"runs": []}
    try:
        # 1. Clear ALL existing Core & VRAM OC first!
        set_pstate_offsets(0, 0)
        write_vf_deltas_mhz([0] * len(init_pts))
        time.sleep(0.5)
        base_pts = read_vf_curve()

        # 2. Pre-warm GPU + GDDR6 for 10s at fixed Core +60MHz @ 950mV, Mem +0MHz
        apply_core_vf_and_vram(base_pts, 60, 950, 0)
        log("[Warmup] Pre-warming at fixed Core +60MHz @ 950mV, Mem +0MHz for 10s...")
        w = run_pass(1, 10.0, 28)
        log(f"  Warmup: {w}")
        time.sleep(2.0)

        # 3. Sweep VRAM Offsets under Fixed Core +60 MHz @ 950 mV:
        #    0, +200, +400, +600, +800, +1000 MHz (plus +1200 MHz ceiling check if +1000 is clean)
        log("\n=== VRAM Offset Sweep (Fixed Core +60 MHz @ 950 mV) ===")
        for mem_off in [0, 200, 400, 600, 800, 1000, 1200]:
            apply_core_vf_and_vram(base_pts, 60, 950, mem_off)
            time.sleep(0.5)
            r_bw   = run_pass(0, 4.8, 0)   # Pure GDDR6 Bandwidth + Bit-Exact Integrity Checksum
            time.sleep(0.8)
            r_tex  = run_pass(1, 4.8, 28)  if r_bw["stable"]  else {"stable": False} # Bandwidth-heavy 2K pass
            time.sleep(0.8)
            r_game = run_pass(1, 5.0, 110) if r_tex["stable"] else {"stable": False} # Balanced Core+VRAM 2K game pass
            rec = {"mem_offset_mhz": mem_off, "pure_bandwidth": r_bw, "bw_heavy": r_tex, "balanced_game": r_game}
            results["runs"].append(rec)
            log(f"  Mem +{mem_off:4d} MHz | BW: {r_bw} | TexHeavy: {r_tex} | GameBalanced: {r_game}")
            if not r_bw["stable"] or not r_tex["stable"] or not r_game["stable"]:
                log(f"  [!] Instability / Bit-Error at Mem +{mem_off} MHz -> stopping upward sweep!")
                break
            time.sleep(1.5)

    finally:
        log("\n[Restore] Restoring exact pre-test V/F curve and VRAM offset...")
        try:
            set_pstate_offsets(saved_core_pstate, saved_mem_pstate)
            write_vf_deltas_mhz(saved_vf_deltas)
        except Exception as e:
            log(f"  Restore err: {e}")
        after_ps = get_pstate_offsets()
        after_vf = read_vf_curve()[44]["delta_mhz"]
        log(f"[Restore] Verified post-test state: Pstates={after_ps}, VF_mid_delta={after_vf}")

    with open(OUT_JSON, "w", encoding="utf-8") as f:
        json.dump(results, f, indent=2, ensure_ascii=False)
    log(f"Saved VRAM sweep dataset to {OUT_JSON}")

if __name__ == "__main__":
    main()
