# NoKelvin v1.0.0

Receive-only **Stratum-1 Cellular Quartz Micro-Calorimeter (`10.9–21.1 mK` NETD), Silicon-to-Crystal Thermal System Identifier, & Blind Deconvolved Thermal-Clock CPU Side-Channel Transceiver (`0.50` & `1.00 bps`, `30.9×` faster than `τ_th`)** for a bare **$5 ESP32-S3** using only its internal PCB antenna — no external SDR, no GPS receiver, no external temperature sensor, no transmit.

![NoKelvin v1.0.0 Live Bare ESP32-S3 Results](docs/figures/fig1_nokelvin_live.png)

Inside System-in-Package modules such as `ESP32-S3-PICO-1` (`7 × 7 mm`), the `40 MHz` AT-cut quartz reference crystal shares the molded substrate within millimetres of the dual-core Xtensa LX7 silicon die. Ambient 4G LTE base stations broadcast `Port-0` Cell-Specific Reference Signals (`CRS`) locked to GPS/Rubidium primary references (`|y_cell| < 5–50 ppb`). By tracking sub-millisecond `40 MS/s` wideband `l=0,7` `CRS` phase progression at `10 Hz` (`660` epochs over `66.0 s`) while cross-calibrating against the on-die CMOS `TSENS` ADC, **NoKelvin** turns the microcontroller's own reference crystal into a **Stratum-1 millikelvin thermometer and zero-ISI deconvolved thermal communication receiver** inside **`19,309 B` `.text+.rodata` and `0 B` mutable static `.data`/`.bss`** on Xtensa ESP32-S3 (`nokelvin_phy.c.obj` `4,487 B`, `nokelvin_cal.c.obj` `14,822 B`):

- **Stratum-1 millikelvin quartz thermometry:** Measures crystal thermo-frequency sensitivity `S_T = dy_RF / dT_die` (`-304.67 ppb/°C` live) and resolves **`NETD(0.1 s) = 10.90 mK`** / **`NETD(1.0 s) = 21.07 mK`** — **`47.5×` to `91.7×` finer** than the ESP32-S3's own `1.0 °C`-quantized CMOS `TSENS` peripheral.
- **On-package silicon-to-crystal thermal system identification:** Fits the 1st-order + diffusive-lag step-heating (`14 s`) and free-cooling (`14 s`) transfer function `H_th(s) = Δy_ss · e^{-s τ_lag} / (1 + s τ_th)` (`τ_th = 30.90 s`, `R² = 0.8755` live).
- **Zero-ISI inverse thermal deconvolution (`p_hat(t) = sgn(Δy_ss) · [τ_th · dy/dt + (y - y_trend)]`):** Cancels the `30.9 s` thermal low-pass tail in closed form to blindly demodulate dual-core FPU workload Manchester frames at **`0.50 bps` (`0xA5`, `8/8` bits, `+18.13 dB` SNR)** and **`1.00 bps` (`0x3C`, `8/8` bits, `+13.73 dB` SNR — `30.9×` faster than `τ_th`)**, during which the on-die CMOS `TSENS` sits completely flatlined at `47.00 °C`.
- **Built-in all-idle null control (`t = 58–66 s`):** Verifies absence of false bit detections when CPU heating ceases (`active = false`, `SNR = -12.50 dB`, `+26.2` to `+30.6 dB` below active packets).

- **License:** AGPL-3.0-or-later (`LICENSE`)
- **Receive-only enforcement:** `firmware/no_tx.cmake` verified post-link (`PASS`)
- **Engineering discipline:** Pure C11, NASA Power-of-Ten (`P10_FN_LEN_CHECK bad=0 while=0 alloc=0`, `<= 60` lines/fn, bounded `for` loops, zero `while`, zero heap in `src/`, `0 B` static `.data`/`.bss` on host and Xtensa), `-std=c11 -O2 -Wall -Wextra -Werror -Wconversion`, ASan/UBSan clean
- **Zero-PII:** Never parses, stores, or emits PLMN, TAC, CellID, IMSI, TMSI, C-RNTI, MAC, SSID, BSSID, or coordinates

---

## Live Bare `M5StickS3` Results (`data/nokelvin_v1.0.0_live.json`)

Captured over `66.0 s` (`660` contiguous `100 ms` epochs, **`660/660` (`100.0%`) unbroken epoch lock**) on an unmodified `ESP32-S3-PICO-1` (`M5StickS3`, internal PCB antenna, ESP-IDF `v6.1.1`) locked over the air to a live `1937.5 MHz` (`75 PRB`, `2-port` FDD, `PCI 156`, mean `CRS SINR = 14.85 dB`) LTE carrier via a non-destructive `ota_1`-only resident bench image (`piranesi-sdr.bin`, `663,280 B`, `no_tx.cmake` PASS, `k_dual_ota_canary` intact, SHA-256 `90984376e1d444d9afc93eae6af1efd50e321a6443fd74a89a362a3fb6274e9d`), with byte-for-byte restore of the prior `ota_1` image verified post-run (`RESTORE_VERIFIED=BYTE_EXACT`).

Standalone release asset: `nokelvin-v1.0.0-esp32s3-app.bin` (`287,328 B`, `0x46260`, `91%` free, `no_tx.cmake` PASS, SHA-256 `5e179c8bf0cc1e22f9db454480e73f3013cb79d9792e448e93b35ab67a3ef8e0`).

### 1. Stratum-1 Quartz Micro-Calorimetry & Thermal System ID (`1937.5 MHz` FDD, `75 PRB`)

| Metric | Live Bare `ESP32-S3-PICO-1` Value | Physical Interpretation |
|---|---:|---|
| Epoch lock (`0.100 s` cadence) | **`660 / 660` (`100.00%`)** | Unbroken `66.0 s` `40 MS/s` `l=0,7` Port-0 CRS tracking |
| Online `10 Hz` DSP time (`avg` / `max`) | **`67.90 ms` / `68.27 ms`** | `31.7%` real-time headroom inside `100.0 ms` epoch budget |
| RF-carrier vs timing-phase consistency | `27.52 ppb` | `y_RF` CFO tracker vs `240 MHz` cycle-counter timing slope |
| CMOS `TSENS` range / step quantum | `44.00 → 47.00 °C` / **`1.000 °C`** | Hardware `esp_driver_tsens` output quantized to `1 °C` steps |
| Crystal thermo-frequency slope `S_T` | **`-304.67 ppb/°C`** (`r = -0.8628`) | Steep negative upper-turnover AT-cut SiP thermal coupling |
| Baseline short-term jitter `σ_y(0.1 s)` / `σ_y(1.0 s)` | **`3.321 ppb` / `6.421 ppb`** | Stratum-1 cellular frequency-measurement floor |
| Noise-Equivalent Temp. Diff. `NETD(0.1 s)` / `NETD(1.0 s)` | **`10.90 mK` / `21.07 mK`** | **`91.7×` (`0.1 s`) / `47.5×` (`1.0 s`)** finer than `1.0 °C` `TSENS` |
| Die-to-crystal thermal time constant `τ_th` (`τ_lag`) | **`30.90 s`** (`0.00 s`) | Molded SiP package thermal relaxation constant |
| Step-heating shift `Δy_14s` / asymptotic `Δy_ss` | `-346.54 ppb` / `-951.17 ppb` | Initial step slope `-30.78 ppb/s` (`~101 mK/s` at crystal) |
| Step + free-cooling 1st-order model fit (`R²` / `RMSE`) | **`0.8755`** / `33.48 ppb` | Joint `28.0 s` (`280`-epoch) step-heat + free-cool fit |

### 2. Blind Deconvolved Thermal-Clock Manchester Side-Channel Recovery

| Phase (`t` window) | Bitrate (`×` vs `1/τ_th`) | TX Byte | Decoded RX Byte | Bit Accuracy | Matched-Filter SNR | Min Bit Margin (`ppb`-eq) | Bit Metrics `b7 .. b0` (`ppb`-eq) |
|---|---:|---:|---:|---:|---:|---:|---|
| Packet A (`34–50 s`) | **`0.50 bps`** (`15.5×`) | `0xA5` (`10100101₂`) | **`0xA5`** (`165`) | **`8 / 8` (`100%`)** | **`+18.13 dB`** | `2074.24` | `+2489, -2256, +2436, -2176, -2394, +2285, -2074, +2077` |
| Packet B (`50–58 s`) | **`1.00 bps`** (`30.9×`) | `0x3C` (`00111100₂`) | **`0x3C`** (`60`) | **`8 / 8` (`100%`)** | **`+13.73 dB`** | `1852.69` | `-2406, -2235, +2088, +1853, +2217, +2068, -2367, -2421` |
| Idle Null (`58–66 s`) | `0.50 bps` window | Idle (`0x00` off) | `active = false` | Null rejected | **`-12.50 dB`** | — | `+30.63 dB` below `0.50 bps`; `+26.23 dB` below `1.00 bps` |

During the entire `1.00 bps` transmission (`t = 50–58 s`), each `0.5 s` Manchester half-bit shifts the quartz crystal by only **`~15 ppb` (`~49 mK`)** — `20×` smaller than a single `1.0 °C` LSB of the ESP32-S3's internal CMOS temperature sensor (`TSENS` remained frozen at `47.00 °C` throughout). Zero-ISI inverse thermal deconvolution recovered all `16 / 16` bits across both rates with near-uniform bit decision margins (`1,853–2,489 ppb`-eq).

### 3. Candid Scientific Disclosures & Physical Limits

1. **Coarse `1.0 °C` hardware quantization of ESP32-S3 `TSENS` (`r = -0.8628`):** On live ESP32-S3 silicon, `temperature_sensor_get_celsius()` returned integer `1.000 °C` steps (`44.0, 45.0, 46.0, 47.0 °C`) across a `3.0 °C` excursion. Because `S_T` (`-304.67 ppb/°C`) is regressed across a `3 °C` quantized span (`±0.5 °C` endpoint quantization), absolute `mK` scale carries `~15–20%` systematic calibration uncertainty even though relative frequency sensitivity (`3.32 ppb` @ `0.1 s`) is exact and traceable to the Stratum-1 LTE carrier.
2. **RF front-end cold-start self-heating curvature (`R² = 0.8755` vs `1.0000` in steady-state simulation):** Enabling `40 MS/s` Wi-Fi BB I/Q capture at `t = 0 s` introduces an immediate background RF front-end warmup slope (`-35.95 ppb/s` during `t = 0–6 s`) that gradually curves toward thermal equilibrium across `t = 6–34 s`. Superimposing a single-pole step+cool model onto a non-equilibrated cold-booting radio yields `R² = 0.8755` (`RMSE = 33.48 ppb`); adding a `30–60 s` pre-soak before `t = 0` or a 2-pole (`RF + CPU`) model is the clean `v1.1.0` refinement. Notably, the inverse thermal filter is insensitive to moderate `τ_th` mismatch when `f_bit ≫ 1/(2π τ_th)` because the derivative term `τ_th · dy/dt` dominates over `(y - y_trend)` up to a scalar gain.
3. **Intra-chip vs air-gapped scope:** In `v1.0.0`, the CPU FPU heater and the `40 MHz` quartz crystal reside inside the same `ESP32-S3-PICO-1` package (demonstrating a hardware-free Stratum-1 micro-calorimeter and cross-core/cross-partition thermal-clock covert/side channel where an unprivileged compute thread modulates the RF reference clock without RF TX permissions). External board-to-board air-coupled thermal transmission is orders of magnitude weaker and is **not** claimed here.

---

## Independent Host & ASan/UBSan Cross-Validation (`make check`)

`tests/independent_kelvin_ref.py` implements an independent 2-node coupled die-to-crystal ODE + Bechmann AT-cut quartz model + quantized `TSENS` oracle sharing **zero C DSP code** with `src/`. Identical passing output under both `-std=c11 -O2 -Wall -Wextra -Werror -Wconversion` and `-fsanitize=address,undefined`:

- `P10_FN_LEN_CHECK bad=0 while=0 alloc=0 []`
- `STATIC_DATA_BSS_COUNT 0` (host & Xtensa: `0 B` mutable static `.data`/`.bss`)
- **`TEST 1 PASS (cal+sysid)`:** `S_T = -165.6 ppb/°C`, `NETD(1s) = 2.86 mK` (`139.6×` vs `0.4 °C` quantized `TSENS`), `τ_th = 12.05 s`, `τ_lag = 0.10 s`, `R² = 1.0000`
- **`TEST 2 PASS (0.50 bps Manchester)`:** `rx = 0xA5` (`exp 0xA5`, `8/8` bits), `SNR = 22.4 dB`, `min_margin = 1141.5`
- **`TEST 3 PASS (1.00 bps Manchester, 24× faster than τ_th)`:** `rx = 0x3C` (`exp 0x3C`, `8/8` bits), `SNR = 15.8 dB`
- **`TEST 4 PASS (idle null control)`:** `active = false`, `SNR = -0.51 dB`
- **`TEST 5 PASS (positive-slope +155 ppb/°C crystal + 12% RF dropouts)`:** `valid = 86.4%`, `rxA = 0x5A (0x5A)`, `rxB = 0xC3 (0xC3)` (`16/16` bits across inverted crystal turnover + bursty dropouts)
- **`TEST 6 PASS (edge_guards + strict RFC-8259 JSON)`:** invalid args `-1`, `<100` valid epochs `-2`, truncated buffer `-1`, `NAN/±INF` serialized as strict JSON `null`

## Live-Verified vs. Host-Synthetic-Only Matrix

| Capability | Status | Evidence |
|---|---|---|
| `100%` (`660/660`) `10 Hz` real-time `40 MS/s` LTE CRS tracking (`dsp_ms < 69 ms`) | Live-verified | `1937.5 MHz` (`75 PRB`, `14.85 dB` SINR, `67.90 ms` avg) |
| Cross-calibrated AT-cut `S_T` & millikelvin `NETD` (`10.9–21.1 mK`) | Live-verified | `-304.67 ppb/°C`, `47.5×–91.7×` finer than `1.0 °C` `TSENS` |
| Step-heating + free-cooling SiP thermal `H_th(s)` identification | Live-verified | `τ_th = 30.90 s`, `R² = 0.8755`, `RMSE = 33.48 ppb` |
| Blind deconvolved `0.50 bps` (`0xA5`) & `1.00 bps` (`0x3C`) Manchester recovery | Live-verified | `16/16` bits (`0%` BER), `+18.13 dB` & `+13.73 dB` SNR |
| All-idle null control false-positive rejection | Live-verified | `active = false`, `SNR = -12.50 dB` |
| Positive-slope (`+155 ppb/°C`) crystal turnover & `12%` RF dropout interpolation | Host-synthetic-only | `TEST 5` (`86.4%` valid, `0x5A` & `0xC3` `16/16` bits) |

---

## Build & Reproduce

```sh
# Host P10, 0 B static .data/.bss, -O2 and ASan/UBSan independent NumPy cross-validation
make check

# Regenerate 300-DPI figure from archived live JSON
uv run --with matplotlib --with numpy python3 scripts/plot_nokelvin.py \
  data/nokelvin_v1.0.0_live.json docs/figures/fig1_nokelvin_live.png

# Standalone ESP-IDF v6.1.1 firmware (ESP32-S3, receive-only)
. /path/to/esp-idf-v6.1.1/export.sh
cd firmware && idf.py set-target esp32s3 build
```

Flash layout (`firmware/build/flash_args`): `0x0` `bootloader.bin`, `0x8000` `partition-table.bin`, `0xf000` `ota_data_initial.bin`, `0x20000` `nokelvin_fw.bin` (8 MB DIO 80 MHz flash, dual-OTA `partitions.csv`).

---

## v1.0.1 — SenseCAP Watcher `ota_2` Trial-Slot Port (Indoor Lab)

Added dual-board `SDR_BOARD=sensecap-watcher` support (`watcher_trial.{h,c}`, `watcher_trial_model.h`, `partitions_sensecap_watcher_ota2.csv`, `sdkconfig.sensecap-watcher`) with fail-closed `ota_2` auto-return (`PIRANESI_TRIAL_SLOT_AUTO_RETURN_V2`), zero `nvs_flash_erase`, and clean heater-task + `tsens` teardown before `watcher_trial_finish`. Build with:

```sh
cd firmware && idf.py -B build-watcher -DSDR_BOARD=sensecap-watcher set-target esp32s3 build
```

Live indoor lab (USB-cabled SenseCAP Watcher) capture via `watcher-vui 2.11.29` (`seq=54`, `101.0 s`, `cb_tripped=false`, auto-returned to `ota_1`, archived at `data/nokelvin_v1.0.1_watcher_zlab.json`, `4,020 B` on SD, SHA-256 `2daad5dab1e1d26e178f7c88fa156d50cd6cba53e427a2ef6abe0d74c53a4eb5`):

- **Carrier lock & validity:** `1937.5 MHz` (`PCI 156`, `75` PRB `2`p FDD), `658/660` valid (`99.70%`), mean SINR `14.10 dB`, `rf_vs_time_ppb = 5.82 ppb`.
- **Quartz calorimeter & SysID (positive):** `t_die = 52.0–54.0 °C` (`ΔT = 2.0 °C`), `sens = -11.32 ppb/°C`, `r = -0.5304`, `σ(1.0 s) = 1.060 ppb`, **`NETD(1.0 s) = 93.65 mK`** (`10.7×` finer than `1.0 °C` TSENS step), `Δy_14s = -33.18 ppb`, `Δy_ss = -130.58 ppb`, **`τ_th = 47.75 s`**, `τ_lag = 1.20 s`, `R² = 0.8941`, `RMSE = 3.50 ppb`.
- **Manchester thermal-clock packets (null result on SenseCAP Watcher):** `pkt_0p5bps` (`active = false`, `SNR = -5.90 dB`), `pkt_1p0bps` (`active = false`, `SNR = -3.57 dB`), `null_ctrl` (`active = false`, `SNR = -6.67 dB`). Watcher's much larger board thermal mass (`τ_th = 47.75 s`) and weaker die-to-crystal coupling (`-11.32 ppb/°C`) prevented the `0.50/1.00 bps` thermal-modulation packets from exceeding the detection threshold during the `66 s` run.

`nokelvin-watcher-ota2-v1.0.1.bin`: `438,992 B`, SHA-256 `ca14263de7cc965f19f4ce9e69b3ec110a78349c198521a3ce5bd084a4805b45`, `no_tx.cmake` PASS.

---

## Receive-Only (Default) vs Opt-In SoftSIM-Gated `RX/TX` Variant (`v1.1.0`)

- **Default build (`-DSDR_ENABLE_TX=OFF`):** 100% receive-only, enforced post-link by `no_tx.cmake` (`0` `esp_sdr_tx_*` / `esp_sdr_dac_*` symbols).
- **Opt-in `RX/TX` build (`-DSDR_ENABLE_TX=ON`):** Links `nokelvin_tx_step.{h,c}` and `softsim_gate.{h,c}` (`0 B` static `.data/.bss`, zero compiled-in credentials). All TX operations **fail closed with `-EACCES`** until a valid 130-hex Onomondo/NoModem SoftSIM TLV is loaded into volatile RAM at runtime (e.g., via [`sim2softsim`](https://github.com/P1R4N351/sim2softsim) `uart_load.py`).
- **Capability:** Evaluates controlled PA TX burst thermal step-response transfer (`49 -> 53 °C`, `0 -> -3646 ppb` = `-911.5 ppb/°C` measured indoors).
- **Measured indoor bench benchmarks (SenseCAP Watcher, ESP32-S3, 8 MB Octal PSRAM, Band 2 / n25 `PCI 156`, `PLMN 302-720`):**
  - 4G LTE B2 (`1937.5 / 1857.5 MHz`): `rar_ta=23–24` (`1,795.6–1,873.7 m`), `0 -> -3646 -> -2460 ppb` (`49–53 °C`), `cal=-4..+9` (`lr=0`), `rar_us=14.30–14.98 ms`, `enc_us=3.07–3.22 ms`, `4/5` `ph=1, ul=1` (`snr=8.7–13.9 dB`). Honest null: `got_ip=false` (`rar_us` alone exceeds `k=1` `13.0 ms` and `k=0` `5.0 ms` budgets).
  - 5G NR n25 (`1975.450 / 1890.320 MHz`): `3/3` SIB1 (`101 B`, CRC `62c6008e`), `3/3` Octal-PSRAM PRACH TX (`gain=12, 15, 17`, `err=0`). Honest null: `rc=-116` (no NR RAR in `ra_win=10`).

```sh
# Host tests (ASan/UBSan + zero .data/.bss)
make tx_test

# Default receive-only firmware (no_tx.cmake enforced)
idf.py -C firmware -B build-rx -DIDF_TARGET=esp32s3 build

# Opt-in SoftSIM-gated RX/TX firmware
idf.py -C firmware -B build-tx -DIDF_TARGET=esp32s3 -DSDR_ENABLE_TX=ON build
```
