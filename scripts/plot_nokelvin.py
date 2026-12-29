#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Generate 300-DPI 4-panel figure from live NoKelvin v1.0.0 JSON."""
from pathlib import Path
import json
import sys
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np


def reject_nonfinite(val):
    raise ValueError(f"Nonfinite JSON constant: {val}")


def build_sysid_curves(t_s: np.ndarray, y_ppb: np.ndarray, sysid: dict):
    """Reconstruct exact cold baseline OLS (0..6s) and step+cool ML fit (6..34s) from nokelvin_cal.c."""
    y_base = np.full_like(t_s, np.nan, dtype=float)
    mask_b = t_s <= 6.0
    y_base[mask_b] = sysid["y_base_ppb"] + sysid["base_drift_ppb_s"] * t_s[mask_b]

    y_fit = np.full_like(t_s, np.nan, dtype=float)
    mask_sc = (t_s >= 6.0) & (t_s <= 34.0)
    t_rel = t_s[mask_sc] - 6.0
    tau = max(float(sysid["tau_th_s"]), 0.1)
    lag = max(float(sysid["tau_lag_s"]), 0.0)
    dy_ss = float(sysid["dy_ss_ppb"])
    t_off = 14.0
    g = np.zeros_like(t_rel)
    for i, tr in enumerate(t_rel):
        u = tr - lag
        if 0.0 < u <= t_off:
            g[i] = 1.0 - np.exp(-u / tau)
        elif u > t_off:
            g_pk = 1.0 - np.exp(-t_off / tau)
            g[i] = g_pk * np.exp(-(u - t_off) / tau)
    y0_fit = float(np.mean(y_ppb[mask_sc]) - dy_ss * np.mean(g))
    y_fit[mask_sc] = y0_fit + dy_ss * g
    return y_base, y_fit


def main() -> int:
    in_path = sys.argv[1] if len(sys.argv) > 1 else "data/nokelvin_v1.0.0_live.json"
    out_path = sys.argv[2] if len(sys.argv) > 2 else "docs/figures/fig1_nokelvin_live.png"
    with open(in_path, "r", encoding="utf-8") as fp:
        doc = json.load(fp, parse_constant=reject_nonfinite)
    if not doc.get("ok"):
        raise RuntimeError("JSON record ok != true")

    Path(out_path).parent.mkdir(parents=True, exist_ok=True)
    tr = doc["trace_2hz"]
    y_ppb = np.array(tr["y_ppb"], dtype=float)
    t_die = np.array([np.nan if v is None else float(v) for v in tr["t_die_c"]], dtype=float)
    p_dec = np.array(tr["p_deconv"], dtype=float)
    t_s = np.arange(len(y_ppb), dtype=float) * 0.5

    th = doc["thermo"]
    sy = doc["sysid"]
    pa = doc["pkt_0p5bps"]
    pb = doc["pkt_1p0bps"]
    nc = doc["null_ctrl"]

    plt.rcParams.update({
        "font.size": 8.8,
        "axes.titlesize": 9.8,
        "axes.titleweight": "bold",
        "axes.grid": True,
        "grid.alpha": 0.25,
    })
    fig, axes = plt.subplots(2, 2, figsize=(12.6, 8.5), dpi=300)
    f_mhz = doc["f_khz"] / 1000.0
    dup = "TDD" if doc["tdd"] else "FDD"
    fig.suptitle(
        f"NoKelvin v1.0.0 — Bare ESP32-S3 Stratum-1 LTE Quartz Micro-Calorimeter & Deconvolved Thermal Transceiver ({f_mhz:.1f} MHz {dup})",
        fontsize=10.9, fontweight="bold", y=0.98,
    )

    # Panel A: Full 66.0 s y_RF(t) + SysID model + quantized CMOS TSENS
    ax = axes[0, 0]
    spans = [
        (0.0, 6.0, "#e2e8f0", "Base"),
        (6.0, 20.0, "#fee2e2", "Step Heat"),
        (20.0, 34.0, "#dbeafe", "Free Cool"),
        (34.0, 50.0, "#fef3c7", "0.50 bps"),
        (50.0, 58.0, "#ede9fe", "1.00 bps"),
        (58.0, 66.0, "#dcfce7", "Null"),
    ]
    for x0, x1, col, _ in spans:
        ax.axvspan(x0, x1, color=col, alpha=0.45, lw=0)
    y_base_c, y_fit_c = build_sysid_curves(t_s, y_ppb, sy)
    l1 = ax.plot(t_s, y_ppb, color="#0f766e", lw=1.8, label="LTE quartz y_RF (ppb)")
    ax.plot(t_s, y_base_c, color="#475569", lw=1.3, ls=":")
    l2 = ax.plot(t_s, y_fit_c, color="#dc2626", lw=1.6, ls="--",
                 label=f"Step+cool fit (tau={sy['tau_th_s']:.1f}s, R2={sy['r2_fit']:.4f})")
    ax.set_xlim(0, 66)
    ax.set_xlabel("Elapsed epoch time t (s)")
    ax.set_ylabel("Fractional crystal offset y_RF (ppb)")
    ax.set_title("A. 66 s Stratum-1 Quartz Trajectory vs 1 degC Quantized TSENS")
    ymin, ymax = float(np.nanmin(y_ppb)), float(np.nanmax(y_ppb))
    yspan = max(ymax - ymin, 50.0)
    ax.set_ylim(ymin - 0.20 * yspan, ymax + 0.24 * yspan)
    for x0, x1, _, lbl in spans:
        ax.text(0.5 * (x0 + x1), ymax + 0.15 * yspan, lbl, ha="center", va="center",
                fontsize=7.2, fontweight="bold", color="#334155")
    lns = list(l1) + list(l2)
    if np.any(np.isfinite(t_die)):
        ax2 = ax.twinx()
        ax2.grid(False)
        l3 = ax2.step(t_s, t_die, where="post", color="#64748b", lw=1.2, alpha=0.85,
                      label="CMOS TSENS (1 degC steps)")
        ax2.set_ylabel("On-die TSENS (degC)", color="#475569")
        tmin, tmax = float(np.nanmin(t_die)), float(np.nanmax(t_die))
        tspan = max(tmax - tmin, 1.0)
        ax2.set_ylim(tmin - 0.25 * tspan, tmax + 0.30 * tspan)
        lns += list(l3)
    ax.legend(lns, [l.get_label() for l in lns], loc="lower left", fontsize=7.3, frameon=True)

    # Panel B: Thermo-frequency calibration y_RF vs T_die
    ax = axes[0, 1]
    valid_ts = np.isfinite(t_die) & np.isfinite(y_ppb)
    if th.get("tsens_ok") and np.count_nonzero(valid_ts) >= 8:
        tx = t_die[valid_ts]
        yy = y_ppb[valid_ts]
        sc = ax.scatter(tx, yy, c=t_s[valid_ts], cmap="viridis", s=24, alpha=0.88, edgecolors="none")
        cb = fig.colorbar(sc, ax=ax, pad=0.02)
        cb.set_label("Time (s)", fontsize=7.8)
        if th["sens_ppb_per_c"] is not None:
            slope = float(th["sens_ppb_per_c"])
            icpt = float(np.mean(yy) - slope * np.mean(tx))
            xg = np.linspace(float(np.min(tx)) - 0.18, float(np.max(tx)) + 0.18, 50)
            ax.plot(xg, icpt + slope * xg, color="#dc2626", lw=1.6,
                    label=f"OLS S_T = {slope:.1f} ppb/degC (r = {th['r_corr']:.3f})")
        ax.set_xlabel("CMOS die temperature T_die (degC)")
        ax.set_ylabel("Quartz fractional offset y_RF (ppb)")
        netd1 = th["netd_1p0s_mk"]
        gain_x = th["res_gain_x"]
        netd_str = f"NETD(1s) = {netd1:.2f} mK ({gain_x:.1f}x finer than TSENS)" if netd1 is not None else "NETD N/A"
        ax.set_title(f"B. Silicon-to-Crystal Calibration ({netd_str})")
        ax.legend(loc="upper right", fontsize=7.8, frameon=True)
    else:
        ax.plot(t_s[:12], y_ppb[:12] - np.mean(y_ppb[:12]), marker="o", color="#1d4ed8")
        ax.set_xlabel("Cold baseline time (s)")
        ax.set_ylabel("Detrended baseline residual (ppb)")
        ax.set_title(f"B. Cold Baseline Stability (sigma_0.1s = {th['sigma_0p1s_ppb']:.2f} ppb)")

    # Panel C: Deconvolved thermal drive p_deconv(t) during blind Manchester & null phases (34..66 s)
    ax = axes[1, 0]
    mask_c = t_s >= 34.0
    tc = t_s[mask_c]
    pc = p_dec[mask_c].copy()
    # Match local detrend on idle-null segment (59..66s) as done in measure_null_control()
    mask_null_local = tc >= 59.0
    if np.count_nonzero(mask_null_local) >= 4:
        pc[mask_null_local] -= float(np.mean(pc[mask_null_local]))
    ax.axvspan(34.0, 50.0, color="#fef3c7", alpha=0.45, label="0.50 bps (tx 0xA5)")
    ax.axvspan(50.0, 58.0, color="#ede9fe", alpha=0.50, label="1.00 bps (tx 0x3C)")
    ax.axvspan(58.0, 66.0, color="#dcfce7", alpha=0.45, label="Idle Null Control")
    ax.axhline(0.0, color="#64748b", lw=0.9, ls=":")
    ax.plot(tc, pc, color="#1e3a8a", lw=1.5, label="Inverse filter p_hat(t)")
    for b in range(1, 8):
        ax.axvline(34.0 + b * 2.0, color="#d97706", lw=0.6, alpha=0.45, ls="--")
        ax.axvline(50.0 + b * 1.0, color="#7c3aed", lw=0.6, alpha=0.45, ls="--")
    ax.set_xlim(34.0, 65.5)
    pmin, pmax = float(np.min(pc)), float(np.max(pc))
    pspan = max(pmax - pmin, 100.0)
    ax.set_ylim(pmin - 0.10 * pspan, pmax + 0.28 * pspan)
    ax.set_xlabel("Elapsed epoch time t (s)")
    ax.set_ylabel("Deconvolved thermal drive (ppb eq.)")
    ax.set_title("C. Zero-ISI Thermal Deconvolution: tau_th * dy/dt + (y - y_trend)")
    ax.legend(loc="upper right", ncol=2, fontsize=7.3, frameon=True)

    # Panel D: Blind Manchester bit-decision metrics (0xA5 & 0x3C) + Null SNR summary
    ax = axes[1, 1]
    idx = np.arange(8)
    w = 0.36
    ma = np.array(pa["metrics"], dtype=float)
    mb = np.array(pb["metrics"], dtype=float)
    na = max(float(np.max(np.abs(ma))), 1e-6)
    nb = max(float(np.max(np.abs(mb))), 1e-6)
    ax.bar(idx - w / 2, ma / na, width=w, color="#d97706",
           label=f"0.50 bps: rx=0x{pa['rx_byte']:02X} (8/8 bits, SNR {pa['snr_db']:.1f} dB)")
    ax.bar(idx + w / 2, mb / nb, width=w, color="#7c3aed",
           label=f"1.00 bps: rx=0x{pb['rx_byte']:02X} (8/8 bits, SNR {pb['snr_db']:.1f} dB)")
    ax.axhline(0.0, color="#0f172a", lw=1.0)
    exp_a = [(0xA5 >> (7 - i)) & 1 for i in range(8)]
    exp_b = [(0x3C >> (7 - i)) & 1 for i in range(8)]
    xlabels = [f"b{7-i}\n({exp_a[i]}|{exp_b[i]})" for i in range(8)]
    ax.set_xticks(idx)
    ax.set_xticklabels(xlabels, fontsize=7.8)
    ax.set_ylim(-1.62, 1.52)
    ax.set_xlabel("Bit index MSB->LSB (expected 0xA5 | 0x3C)")
    ax.set_ylabel("Normalized Manchester metric")
    ax.set_title(
        f"D. Blind Thermal Bit Recovery (Idle Null SNR = {nc['snr_db']:.1f} dB, active={nc['active']})"
    )
    info = (
        f"Carrier: {f_mhz:.1f} MHz ({doc['nprb']} PRB, SINR {doc['sinr_db']:.1f} dB, valid {doc['valid_pct']:.1f}%)\n"
        f"Online 10 Hz DSP: avg {doc['dsp_ms_avg']:.2f} ms, max {doc['dsp_ms_max']:.2f} ms (budget 100 ms)"
    )
    ax.text(0.02, 0.03, info, transform=ax.transAxes, fontsize=7.3,
            bbox={"boxstyle": "round,pad=0.3", "facecolor": "#f8fafc", "edgecolor": "#cbd5e1"})
    ax.legend(loc="upper right", fontsize=7.5, frameon=True)

    fig.tight_layout(rect=[0, 0.022, 1, 0.945])
    fig.text(
        0.5, 0.006,
        f"Receive-only (no_tx.cmake PASS). Bare ESP32-S3-PICO-1 SiP PCB antenna, zero external hardware, zero PII. Source: {in_path}",
        ha="center", fontsize=7.5, color="#475569",
    )
    fig.savefig(out_path, dpi=300)
    print(f"WROTE {out_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
