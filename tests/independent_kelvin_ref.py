#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Independent 2-node thermal ODE + Bechmann cubic AT-cut quartz physics
cross-validation for NoKelvin v1.0.0. Shares ZERO C DSP code with src/.
"""
import json
import math
import os
import struct
import subprocess
import sys
import tempfile
import numpy as np

N_EP = 660
DT = 0.100


def reject_nonfinite(val):
    raise ValueError(f"Nonfinite JSON constant: {val}")


def make_schedule(tx_a: int, tx_b: int) -> np.ndarray:
    u = np.zeros(N_EP, dtype=np.float64)
    u[60:200] = 1.0
    for b in range(8):
        bit = (tx_a >> (7 - b)) & 1
        st = 340 + b * 20
        if bit:
            u[st:st + 10] = 1.0
        else:
            u[st + 10:st + 20] = 1.0
    for b in range(8):
        bit = (tx_b >> (7 - b)) & 1
        st = 500 + b * 10
        if bit:
            u[st:st + 5] = 1.0
        else:
            u[st + 5:st + 10] = 1.0
    return u


def sim_coupled_sip(
    u: np.ndarray,
    rng: np.random.Generator,
    sens_ppb_per_c: float = -165.0,
    dt_ss_c: float = 9.5,
    tau_pkg_s: float = 12.0,
    tau_diff_s: float = 0.22,
    rf_noise_ppb: float = 1.4,
    tsens_quant_c: float = 0.40,
    drop_prob: float = 0.0,
):
    # Fine 5 ms Euler integration of 2-node (die -> crystal) thermal RC network
    sub = 20
    h = DT / sub
    t_amb = 41.0
    t_die = t_amb
    t_xtal = t_amb
    y_rf = np.zeros(N_EP, dtype=np.float32)
    x_tm = np.zeros(N_EP, dtype=np.float32)
    t_ts = np.zeros(N_EP, dtype=np.float32)
    v_rf = np.ones(N_EP, dtype=np.uint8)
    v_ts = np.ones(N_EP, dtype=np.uint8)
    phase_s = 0.0
    y0_ppb = -3450.0
    for k in range(N_EP):
        p_in = u[k] * dt_ss_c
        for _ in range(sub):
            # Die heats toward t_amb + p_in with time constant tau_pkg_s; crystal follows die with diffusive lag tau_diff_s
            dt_d = ((t_amb + p_in) - t_die) / tau_pkg_s
            dt_x = (t_die - t_xtal) / tau_diff_s
            t_die += h * dt_d
            t_xtal += h * dt_x
        # Slight Bechmann quadratic curvature + linear sensitivity
        dtx = t_xtal - t_amb
        y_true = y0_ppb + sens_ppb_per_c * dtx - 0.12 * (dtx ** 2)
        phase_s += (y_true * 1e-9) * DT
        y_rf[k] = float(y_true + rng.normal(0.0, rf_noise_ppb))
        x_tm[k] = float(phase_s + rng.normal(0.0, 2.5e-9))
        # Quantized CMOS bandgap sensor on die
        t_ts[k] = float(round((t_die + rng.normal(0.0, 0.06)) / tsens_quant_c) * tsens_quant_c)
        if drop_prob > 0.0 and rng.random() < drop_prob:
            v_rf[k] = 0
            y_rf[k] = float("nan")
    return y_rf, x_tm, t_ts, v_rf, v_ts


def run_cli(exe: str, y_rf, x_tm, t_ts, v_rf, v_ts) -> dict:
    with tempfile.NamedTemporaryFile(suffix=".bin", delete=False) as tf:
        path = tf.name
        tf.write(struct.pack("<4i", 1937500, 156, 75, 2))
        tf.write(y_rf.astype(np.float32).tobytes())
        tf.write(x_tm.astype(np.float32).tobytes())
        tf.write(t_ts.astype(np.float32).tobytes())
        tf.write(v_rf.astype(np.uint8).tobytes())
        tf.write(v_ts.astype(np.uint8).tobytes())
    try:
        out = subprocess.check_output([exe, path], text=True)
    finally:
        os.unlink(path)
    return json.loads(out.strip(), parse_constant=reject_nonfinite)


def test_1_2_3_full_sip(exe: str) -> None:
    # Verify C schedule matches independent Python schedule bit-for-bit
    c_sched = subprocess.check_output([exe, "--schedule"], text=True).strip()
    py_sched = "".join(str(int(v)) for v in make_schedule(0xA5, 0x3C))
    assert c_sched == py_sched, "Schedule mismatch between C and Python"

    rng = np.random.default_rng(20261229)
    u = make_schedule(0xA5, 0x3C)
    y_rf, x_tm, t_ts, v_rf, v_ts = sim_coupled_sip(u, rng)
    r = run_cli(exe, y_rf, x_tm, t_ts, v_rf, v_ts)
    assert r["ok"], r
    th = r["thermo"]
    sy = r["sysid"]
    pa = r["pkt_0p5bps"]
    pb = r["pkt_1p0bps"]
    nc = r["null_ctrl"]

    assert th["tsens_ok"], th
    assert -200.0 <= th["sens_ppb_per_c"] <= -135.0, th
    assert th["netd_1p0s_mk"] < 15.0, th
    assert th["res_gain_x"] > 25.0, th
    assert abs(sy["tau_th_s"] - 12.0) < 2.0, sy
    assert sy["r2_fit"] > 0.99, sy
    print(f"TEST 1 PASS (cal+sysid): S_T={th['sens_ppb_per_c']:.1f}ppb/C NETD_1s={th['netd_1p0s_mk']:.2f}mK ({th['res_gain_x']:.1f}x vs TSENS) tau={sy['tau_th_s']:.2f}s lag={sy['tau_lag_s']:.2f}s R2={sy['r2_fit']:.4f}")

    assert pa["active"] and pa["rx_byte"] == 0xA5, pa
    assert pa["snr_db"] > 18.0, pa
    print(f"TEST 2 PASS (0.50 bps Manchester): rx=0x{pa['rx_byte']:02X} (exp 0xA5, 8/8 bits) snr={pa['snr_db']:.1f}dB min_margin={pa['min_margin']:.1f}")

    assert pb["active"] and pb["rx_byte"] == 0x3C, pb
    assert pb["snr_db"] > 12.0, pb
    print(f"TEST 3 PASS (1.00 bps Manchester, 24x faster than tau_th): rx=0x{pb['rx_byte']:02X} (exp 0x3C, 8/8 bits) snr={pb['snr_db']:.1f}dB")

    assert not nc["active"] and nc["snr_db"] < 6.0, nc
    print(f"TEST 4 PASS (idle null control): active={nc['active']} snr={nc['snr_db']:.2f}dB")


def test_5_pos_crystal_and_dropouts(exe: str) -> None:
    rng = np.random.default_rng(777)
    u = make_schedule(0x5A, 0xC3)
    y_rf, x_tm, t_ts, v_rf, v_ts = sim_coupled_sip(
        u, rng, sens_ppb_per_c=+155.0, tau_pkg_s=9.5, drop_prob=0.12
    )
    r = run_cli(exe, y_rf, x_tm, t_ts, v_rf, v_ts)
    assert r["ok"], r
    assert r["pkt_0p5bps"]["active"] and r["pkt_0p5bps"]["rx_byte"] == 0x5A, r["pkt_0p5bps"]
    assert r["pkt_1p0bps"]["active"] and r["pkt_1p0bps"]["rx_byte"] == 0xC3, r["pkt_1p0bps"]
    assert not r["null_ctrl"]["active"], r["null_ctrl"]
    print(f"TEST 5 PASS (pos-slope +155ppb/C + 12% dropouts): valid={r['valid_pct']:.1f}% rxA=0x{r['pkt_0p5bps']['rx_byte']:02X}(0x5A) rxB=0x{r['pkt_1p0bps']['rx_byte']:02X}(0xC3)")


def test_6_edge_guards(exe: str) -> None:
    out = subprocess.check_output([exe, "--edge-guards"], text=True)
    j = json.loads(out.strip(), parse_constant=reject_nonfinite)
    assert j["thermo"]["netd_1p0s_mk"] is None
    assert j["sysid"]["r2_fit"] is None
    assert j["null_ctrl"]["snr_db"] is None
    print("TEST 6 PASS (edge_guards + strict RFC-8259 JSON null serialization)")


def main() -> int:
    exe = sys.argv[1] if len(sys.argv) > 1 else "./nokelvin_verify"
    test_1_2_3_full_sip(exe)
    test_5_pos_crystal_and_dropouts(exe)
    test_6_edge_guards(exe)
    print("ALL 6 NOKELVIN INDEPENDENT CHECKS PASSED")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
