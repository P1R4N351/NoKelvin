/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* NoKelvin v1.0.0: Receive-only Stratum-1 cellular quartz micro-calorimeter,
 * silicon-to-crystal thermal system identifier, and blind deconvolved
 * thermal-clock Manchester side-channel demodulator for bare ESP32-S3.
 * Zero heap in src/, 0 B static .data/.bss, strict zero-PII. */
#ifndef NOKELVIN_H
#define NOKELVIN_H

#include "novsa.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NOKELVIN_RX_ONLY   1
#define NOKELVIN_VERSION   "1.0.0"
#define NOKELVIN_DT_S      0.100f
#define NOKELVIN_EP_BASE   60
#define NOKELVIN_EP_HEAT   140
#define NOKELVIN_EP_COOL   140
#define NOKELVIN_EP_PKT_A  160
#define NOKELVIN_EP_PKT_B  80
#define NOKELVIN_EP_NULL   80
#define NOKELVIN_N_EPOCHS  660

#define NOKELVIN_OFF_BASE  0
#define NOKELVIN_OFF_HEAT  60
#define NOKELVIN_OFF_COOL  200
#define NOKELVIN_OFF_PKT_A 340
#define NOKELVIN_OFF_PKT_B 500
#define NOKELVIN_OFF_NULL  580

#define NOKELVIN_PKT_BITS  8
#define NOKELVIN_TX_BYTE_A 0xA5U
#define NOKELVIN_TX_BYTE_B 0x3CU

typedef struct {
	bool   ok;
	int    nprb;
	double sym0_pos_40m;
	float  cfo_hz;
	float  rs_sinr_db;
	float  crs_coh;
} nokelvin_obs_t;

typedef struct {
	bool  tsens_ok;
	float t_die_min_c;
	float t_die_max_c;
	float dt_die_c;
	float tsens_step_c;
	float sens_ppb_per_c;
	float r_corr;
	float sigma_y_0p1s_ppb;
	float sigma_y_1p0s_ppb;
	float netd_0p1s_mk;
	float netd_1p0s_mk;
	float res_gain_x;
} nokelvin_thermo_t;

typedef struct {
	float y_base_ppb;
	float base_drift_ppb_s;
	float dy_peak_14s_ppb;
	float dy_ss_ppb;
	float tau_th_s;
	float tau_lag_s;
	float init_slope_ppb_s;
	float step_sign;
	float r2_fit;
	float rmse_ppb;
} nokelvin_sysid_t;

typedef struct {
	bool    active;
	int     ep_per_bit;
	float   bitrate_bps;
	uint8_t rx_byte;
	float   snr_db;
	float   min_margin_ppb;
	float   bit_metrics[NOKELVIN_PKT_BITS];
} nokelvin_pkt_t;

typedef struct {
	bool              ok;
	uint32_t          carrier_khz;
	int               pci;
	int               nprb;
	int               ports;
	bool              tdd;
	int               gain;
	int32_t           corr_ppb;
	int32_t           lo_res_hz;
	int               n_epochs;
	int               n_valid;
	float             valid_pct;
	float             mean_sinr_db;
	float             dsp_ms_avg;
	float             dsp_ms_max;
	float             rf_vs_time_ppb;
	nokelvin_thermo_t thermo;
	nokelvin_sysid_t  sysid;
	nokelvin_pkt_t    pkt_a;
	nokelvin_pkt_t    pkt_b;
	float             null_snr_db;
	bool              null_active;
} nokelvin_res_t;

typedef struct {
	bool       ready;
	novsa_ws_t lte_ws;
	float      y_rf_ppb[NOKELVIN_N_EPOCHS];
	float      x_time_s[NOKELVIN_N_EPOCHS];
	float      t_die_c[NOKELVIN_N_EPOCHS];
	uint8_t    rf_valid[NOKELVIN_N_EPOCHS];
	uint8_t    ts_valid[NOKELVIN_N_EPOCHS];
	float      y_clean[NOKELVIN_N_EPOCHS];
	float      y_smooth[NOKELVIN_N_EPOCHS];
	float      p_deconv[NOKELVIN_N_EPOCHS];
	float      fit_curve[NOKELVIN_EP_HEAT + NOKELVIN_EP_COOL];
	float      sort_tmp[NOKELVIN_N_EPOCHS];
} nokelvin_ws_t;

/* Fast 40 MS/s l=0,7 Port-0 CRS frequency & timing estimator (nokelvin_phy.c). */
void    nokelvin_ws_init(nokelvin_ws_t *ws);
uint8_t nokelvin_schedule_heater(int epoch, uint8_t tx_a, uint8_t tx_b);
double  nokelvin_y_rf_ppb(uint32_t carrier_khz, int32_t corr_ppb,
			  int32_t lo_res_hz, double cfo_hz);
int     nokelvin_lte_obs_40m(nokelvin_ws_t *ws, const int16_t *iq40, int n_samp,
			     const novsa_cell_t *cell, double lead_40m,
			     bool narrow_search, nokelvin_obs_t *out);

/* Calorimetry, die-to-crystal SysID, blind thermal demod & JSON (nokelvin_cal.c). */
void    nokelvin_demod_manchester(const float *y_clean, int n_total,
				  int start_ep, int ep_per_bit, float dt_s,
				  float tau_th_s, float tau_lag_s,
				  float step_sign, float null_var_floor,
				  nokelvin_pkt_t *pkt);
int     nokelvin_analyze(nokelvin_ws_t *ws, float dt_s, nokelvin_res_t *out);
int     nokelvin_format_json(const nokelvin_ws_t *ws, const nokelvin_res_t *r,
			     char *buf, int max_len);

#ifdef __cplusplus
}
#endif

#endif /* NOKELVIN_H */
