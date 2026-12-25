import ctypes
from ctypes import wintypes
import json
import os
import struct
import subprocess
import sys
import threading
import time

BASE_DIR   = r"D:\Data Development\DSH PC analysis\RevoLite"
BENCH_EXE  = os.path.join(BASE_DIR, "tests", "gpu_d3d11_bench.exe")
OUT_JSON   = os.path.join(BASE_DIR, "tests", "out", "vf_sweep_results.json")
LIVE_LOG   = os.path.join(BASE_DIR, "tests", "out", "vf_sweep_live.log")
os.makedirs(os.path.dirname(OUT_JSON), exist_ok=True)

def log(msg):
    print(msg, flush=True)
    with open(LIVE_LOG, "a", encoding="utf-8") as lf:
        lf.write(msg + "\n")

# ============================================================================
# NVAPI + NVML Direct Hardware Interface
# ============================================================================
nvapi = ctypes.WinDLL("nvapi64.dll")
nvml  = ctypes.WinDLL("nvml.dll")

qi = nvapi.nvapi_QueryInterface
qi.restype  = ctypes.c_void_p
qi.argtypes = [ctypes.c_uint32]

def nv_fn(fid, res=ctypes.c_int, *args):
    p = qi(fid)
    return ctypes.CFUNCTYPE(res, *args)(p) if p else None

assert nv_fn(0x0150E828)() == 0, "NvAPI_Initialize failed"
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

assert nvml.nvmlInit_v2() == 0, "nvmlInit_v2 failed"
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
        if etype != 0 or volt_uv < 300000 or volt_uv > 1300000:
            break
        if pts and volt_uv <= pts[-1]["volt_uv"]:
            break
        delta_khz = 0
        if idx >= 1:
            pos = 0x64 + (idx - 1) * 36 + 0x18
            delta_khz = struct.unpack_from("<i", cbuf, pos)[0]
        pts.append({
            "idx": idx,
            "volt_uv": volt_uv,
            "volt_mv": volt_uv / 1000.0,
            "eff_mhz": freq_khz // 1000,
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
    st = fn_set_vf_table(H_GPU, cbuf)
    assert st == 0, f"SetClockBoostTable failed st={st}"

def apply_vf_profile(base_pts, offset_mhz, cap_mv=None):
    # Always ensure Pstates20 Core & Mem offsets are 0 to avoid double-stacking!
    set_pstate_offsets(0, 0)
    if cap_mv is None and offset_mhz == 0:
        write_vf_deltas_mhz([0] * len(base_pts))
        return

    if cap_mv is None:
        # Pure curve shift across all anchors (uncapped voltage)
        deltas = [0] + [int(offset_mhz)] * (len(base_pts) - 1)
        write_vf_deltas_mhz(deltas)
        return

    # Find anchor closest to cap_mv
    cap_idx = min(range(len(base_pts)), key=lambda i: abs(base_pts[i]["volt_mv"] - cap_mv))
    target_cap_freq = base_pts[cap_idx]["stock_mhz"] + int(offset_mhz)

    deltas = [0] * len(base_pts)
    prev_eff = base_pts[0]["stock_mhz"]
    for i in range(1, len(base_pts)):
        stock = base_pts[i]["stock_mhz"]
        if i <= cap_idx:
            eff = max(prev_eff, min(stock + int(offset_mhz), target_cap_freq))
        else:
            eff = target_cap_freq
        deltas[i] = max(-1200, min(1000, eff - stock))
        prev_eff = stock + deltas[i]

    write_vf_deltas_mhz(deltas)

def read_live_gpu_sample():
    v_mv = 0.0
    if fn_get_volt:
        vb = ctypes.create_string_buffer(0x4C)
        struct.pack_into("<I", vb, 0, 0x4C | (1 << 16))
        if fn_get_volt(H_GPU, vb) == 0:
            v_mv = struct.unpack_from("<I", vb, 0x28)[0] / 1000.0

    pwr_mw   = ctypes.c_uint32(0)
    temp_c   = ctypes.c_uint32(0)
    clk_mhz  = ctypes.c_uint32(0)
    mem_mhz  = ctypes.c_uint32(0)
    lim_mw   = ctypes.c_uint32(0)
    reasons  = ctypes.c_uint64(0)
    nvml.nvmlDeviceGetPowerUsage(H_NVML, ctypes.byref(pwr_mw))
    nvml.nvmlDeviceGetTemperature(H_NVML, 0, ctypes.byref(temp_c))
    nvml.nvmlDeviceGetClockInfo(H_NVML, 0, ctypes.byref(clk_mhz))
    nvml.nvmlDeviceGetClockInfo(H_NVML, 2, ctypes.byref(mem_mhz))
    nvml.nvmlDeviceGetEnforcedPowerLimit(H_NVML, ctypes.byref(lim_mw))
    nvml.nvmlDeviceGetCurrentClocksThrottleReasons(H_NVML, ctypes.byref(reasons))
    return {
        "volt_mv": v_mv,
        "power_w": pwr_mw.value / 1000.0,
        "temp_c": int(temp_c.value),
        "core_mhz": int(clk_mhz.value),
        "mem_mhz": int(mem_mhz.value),
        "limit_w": lim_mw.value / 1000.0,
        "throttle_mask": int(reasons.value),
    }

def run_workload(iters, duration_s, sleep_us):
    samples = []
    stop_flag = threading.Event()

    def sampler():
        time.sleep(2.0) # Skip 1.8s NVML power-averaging ramp-up so avg_power_w is pure steady-state
        while not stop_flag.is_set():
            samples.append(read_live_gpu_sample())
            time.sleep(0.20)

    th = threading.Thread(target=sampler, daemon=True)
    th.start()
    try:
        cp = subprocess.run(
            [BENCH_EXE, str(iters), f"{duration_s:.1f}", str(sleep_us)],
            capture_output=True, text=True, timeout=duration_s + 15
        )
    except subprocess.TimeoutExpired:
        stop_flag.set()
        return {"stable": False, "reason": "TIMEOUT", "fps": 0.0}
    finally:
        stop_flag.set()
        th.join(timeout=2.0)

    out_line = (cp.stdout or "").strip()
    if cp.returncode != 0 or not out_line.startswith("OK "):
        return {"stable": False, "reason": out_line or cp.stderr.strip(), "fps": 0.0}

    parts = dict(kv.split("=") for kv in out_line.split()[1:])
    fps = float(parts["fps"])
    if not samples:
        samples.append(read_live_gpu_sample())

    avg_w   = sum(s["power_w"] for s in samples) / len(samples)
    max_w   = max(s["power_w"] for s in samples)
    avg_mhz = sum(s["core_mhz"] for s in samples) / len(samples)
    avg_mv  = sum(s["volt_mv"] for s in samples) / len(samples)
    max_t   = max(s["temp_c"] for s in samples)
    pwr_cap_pct = sum(1 for s in samples if (s["throttle_mask"] & 0x04)) * 100.0 / len(samples)

    return {
        "stable": True,
        "fps": round(fps, 2),
        "avg_power_w": round(avg_w, 1),
        "max_power_w": round(max_w, 1),
        "avg_core_mhz": round(avg_mhz, 0),
        "avg_volt_mv": round(avg_mv, 1),
        "max_temp_c": max_t,
        "pwr_cap_pct": round(pwr_cap_pct, 0),
        "samples": len(samples),
    }

def main():
    if os.path.exists(LIVE_LOG):
        os.remove(LIVE_LOG)
    saved_core_off, saved_mem_off = get_pstate_offsets()
    initial_pts = read_vf_curve()
    init_sample = read_live_gpu_sample()
    log(f"[Init] Saved user GPU state: CoreOff={saved_core_off} MHz, MemOff={saved_mem_off} MHz, PowerLimit={init_sample['limit_w']}W")

    results = {
        "saved_state": {"core_off": saved_core_off, "mem_off": saved_mem_off, "enforced_limit_w": init_sample["limit_w"]},
        "stock_vf_anchors_sample": [
            {"mv": p["volt_mv"], "stock_mhz": p["stock_mhz"]}
            for p in initial_pts if int(p["volt_mv"] * 100) % 2500 == 0
        ],
        "runs": [],
    }

    try:
        # 1. Eliminate ALL existing Core & Memory OC interference!
        set_pstate_offsets(0, 0)
        write_vf_deltas_mhz([0] * len(initial_pts))
        time.sleep(0.5)
        base_pts = read_vf_curve()
        assert get_pstate_offsets() == (0, 0), "Failed to zero Pstates20 offsets"

        # 2. Thermal warm-up (12s) so GPU reaches steady thermal state (~60-65C)
        log("[Warmup] Pre-warming GPU at pure stock (0/0 MHz) for 12s...")
        w_res = run_workload(220, 12.0, 0)
        log(f"  Warmup result: {w_res}")
        time.sleep(2.5)

        # Calibrate Heavy (130W Power-Wall) vs Boost-Bound (~100-115W High-Clock) workloads:
        # Heavy: iters=260, sleep_us=0 -> saturates shader/FMA pipeline near 120-130W
        # Boost: iters=96,  sleep_us=3500 -> mimics high-FPS DX11/12 game loop (~95-115W, high boost mV)

        # Phase A: Stepwise Offset Stability Discovery (Uncapped) -> 0, +30, +45, +60, +75, +90, +105
        max_clean_offset = 0
        log("\n=== Phase A: Uncapped Core Offset Scaling & Silicon Stability Probe ===")
        for off in [0, 30, 45, 60, 75, 90, 105]:
            apply_vf_profile(base_pts, off, None)
            time.sleep(0.4)
            r_heavy = run_workload(260, 6.2, 0)
            time.sleep(1.2)
            r_boost = run_workload(96, 5.5, 3500) if r_heavy["stable"] else {"stable": False, "reason": "Skipped"}
            rec = {"phase": "offset_probe", "offset_mhz": off, "cap_mv": None, "heavy": r_heavy, "boost": r_boost}
            results["runs"].append(rec)
            log(f"  Offset +{off:3d} MHz (Uncapped) | Heavy: {r_heavy} | Boost: {r_boost}")
            if not r_heavy["stable"] or not r_boost["stable"]:
                log(f"  [!] Instability detected at +{off} MHz -> stopping upward offset probe immediately!")
                apply_vf_profile(base_pts, 0, None)
                time.sleep(3.0)
                break
            max_clean_offset = off
            time.sleep(2.0)

        # Choose 2 safe, conservative-to-sweet-spot offsets (with safety margin!) + 0 MHz for Voltage Cap Matrix
        cand_offsets = sorted(list(set([
            0,
            min(45, max_clean_offset),
            min(60, max(30, max_clean_offset - 15)),
            min(75, max(45, max_clean_offset - 15)),
        ])))
        log(f"\n=== Phase B: Voltage Cap Sweep across Validated Offsets {cand_offsets} ===")
        for off in cand_offsets:
            for cap in [975, 950, 925, 900, 875, 850]:
                apply_vf_profile(base_pts, off, cap)
                time.sleep(0.4)
                r_heavy = run_workload(260, 6.2, 0)
                time.sleep(1.0)
                r_boost = run_workload(96, 5.5, 3500) if r_heavy["stable"] else {"stable": False}
                rec = {"phase": "cap_matrix", "offset_mhz": off, "cap_mv": cap, "heavy": r_heavy, "boost": r_boost}
                results["runs"].append(rec)
                log(f"  Offset +{off:2d} MHz @ Cap {cap:3d} mV | Heavy: {r_heavy} | Boost: {r_boost}")
                time.sleep(1.8)

    finally:
        log("\n[Restore] Zeroing custom V/F curve and restoring user's original GPU offsets...")
        try:
            write_vf_deltas_mhz([0] * len(initial_pts))
        except Exception as e:
            log(f"  VF zero err: {e}")
        try:
            set_pstate_offsets(saved_core_off, saved_mem_off)
        except Exception as e:
            log(f"  Pstate restore err: {e}")
        restored = get_pstate_offsets()
        vf_after = sorted(list(set(p["delta_mhz"] for p in read_vf_curve()[1:])))
        log(f"[Restore] Verified post-test GPU offsets: Pstates={restored}, VF_deltas={vf_after}")

    with open(OUT_JSON, "w", encoding="utf-8") as f:
        json.dump(results, f, indent=2, ensure_ascii=False)
    log(f"\nSaved complete sweep dataset to {OUT_JSON}")

if __name__ == "__main__":
    main()
