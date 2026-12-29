/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* NoKelvin v1.0.0: Millikelvin AT-cut quartz thermometry, 1st-order + lag
 * silicon-to-crystal thermal system identification, blind zero-ISI inverse
 * thermal deconvolution Manchester demodulator, and strict RFC-8259 JSON.
 * Zero heap, 0 B static .data/.bss. */
#include "nokelvin.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static void interp_clean_series(nokelvin_ws_t *ws, int n, int *nv_out)
{
	int first = -1, last = -1, nv = 0;
	for (int k = 0; k < n; k++) {
		if (ws->rf_valid[k] && isfinite(ws->y_rf_ppb[k])) {
			if (first < 0) first = k;
			last = k;
			ws->y_clean[k] = ws->y_rf_ppb[k];
			nv++;
		}
	}
	*nv_out = nv;
	if (first < 0) return;
	int prev = first;
	for (int k = 0; k < n; k++) {
		if (ws->rf_valid[k] && isfinite(ws->y_rf_ppb[k])) { prev = k; continue; }
		if (k < first) { ws->y_clean[k] = ws->y_clean[first]; continue; }
		if (k > last) { ws->y_clean[k] = ws->y_clean[last]; continue; }
		int nxt = last;
		for (int j = k + 1; j <= last; j++) {
			if (ws->rf_valid[j] && isfinite(ws->y_rf_ppb[j])) { nxt = j; break; }
		}
		const float a = (float)(k - prev) / (float)(nxt - prev);
		ws->y_clean[k] = (1.0f - a) * ws->y_clean[prev] + a * ws->y_clean[nxt];
	}
}

static float adev_tau_m(const float *y, int n, int m)
{
	if (2 * m > n || m <= 0) return NAN;
	double s2 = 0.0;
	int cnt = 0;
	for (int i = 0; i + 2 * m <= n; i++) {
		double a = 0.0, b = 0.0;
		for (int j = 0; j < m; j++) {
			a += (double)y[i + j];
			b += (double)y[i + m + j];
		}
		const double d = (b - a) / (double)m;
		s2 += d * d;
		cnt++;
	}
	return (cnt > 0) ? (float)sqrt(s2 / (2.0 * (double)cnt)) : NAN;
}

static void ols_line(const float *y, int start, int len, float dt_s,
		     float *a_out, float *b_out)
{
	if (len < 2) { *a_out = (len == 1) ? y[start] : 0.0f; *b_out = 0.0f; return; }
	double st = 0.0, sy = 0.0, stt = 0.0, sty = 0.0;
	for (int i = 0; i < len; i++) {
		const double t = (double)i * (double)dt_s;
		const double v = (double)y[start + i];
		st += t; sy += v; stt += t * t; sty += t * v;
	}
	const double mt = st / (double)len, my = sy / (double)len;
	const double den = stt - (double)len * mt * mt;
	const double b = (den > 1e-12) ? ((sty - (double)len * mt * my) / den) : 0.0;
	*b_out = (float)b;
	*a_out = (float)(my - b * mt);
}

static void compute_thermo_cal(nokelvin_ws_t *ws, float dt_s, nokelvin_thermo_t *th)
{
	memset(th, 0, sizeof(*th));
	float a0 = 0.0f, b0 = 0.0f;
	ols_line(ws->y_clean, NOKELVIN_OFF_BASE, NOKELVIN_EP_BASE, dt_s, &a0, &b0);
	for (int i = 0; i < NOKELVIN_EP_BASE; i++) {
		ws->sort_tmp[i] = ws->y_clean[i] - (a0 + b0 * (float)i * dt_s);
	}
	th->sigma_y_0p1s_ppb = adev_tau_m(ws->sort_tmp, NOKELVIN_EP_BASE, 1);
	th->sigma_y_1p0s_ppb = adev_tau_m(ws->sort_tmp, NOKELVIN_EP_BASE, 10);
	int n_ts = 0;
	float tmin = 1e9f, tmax = -1e9f, min_step = 1e9f, prev_t = NAN;
	double sx = 0.0, sy = 0.0, sxx = 0.0, syy = 0.0, sxy = 0.0;
	for (int k = 0; k < NOKELVIN_OFF_PKT_A; k++) {
		if (!ws->ts_valid[k] || !isfinite(ws->t_die_c[k])) continue;
		const float tc = ws->t_die_c[k], yv = ws->y_clean[k];
		if (tc < tmin) tmin = tc;
		if (tc > tmax) tmax = tc;
		if (isfinite(prev_t)) {
			const float d = fabsf(tc - prev_t);
			if (d > 0.02f && d < min_step) min_step = d;
		}
		prev_t = tc;
		sx += tc; sy += yv; sxx += (double)tc * tc;
		syy += (double)yv * yv; sxy += (double)tc * yv;
		n_ts++;
	}
	if (n_ts < 20 || (tmax - tmin) < 0.3f) {
		th->t_die_min_c = NAN; th->t_die_max_c = NAN; th->dt_die_c = NAN;
		th->tsens_step_c = NAN; th->sens_ppb_per_c = NAN; th->r_corr = NAN;
		th->netd_0p1s_mk = NAN; th->netd_1p0s_mk = NAN; th->res_gain_x = NAN;
		return;
	}
	th->tsens_ok = true;
	th->t_die_min_c = tmin; th->t_die_max_c = tmax; th->dt_die_c = tmax - tmin;
	th->tsens_step_c = (min_step < 100.0f) ? min_step : NAN;
	const double mx = sx / n_ts, my = sy / n_ts;
	const double vx = sxx - n_ts * mx * mx, vy = syy - n_ts * my * my;
	const double cov = sxy - n_ts * mx * my;
	th->sens_ppb_per_c = (vx > 1e-9) ? (float)(cov / vx) : NAN;
	th->r_corr = (vx > 1e-9 && vy > 1e-9) ? (float)(cov / sqrt(vx * vy)) : NAN;
	const float as = fabsf(th->sens_ppb_per_c);
	th->netd_0p1s_mk = (isfinite(as) && as > 1.0f) ? (1000.0f * th->sigma_y_0p1s_ppb / as) : NAN;
	th->netd_1p0s_mk = (isfinite(as) && as > 1.0f) ? (1000.0f * th->sigma_y_1p0s_ppb / as) : NAN;
	th->res_gain_x = (isfinite(th->tsens_step_c) && isfinite(th->netd_1p0s_mk) && th->netd_1p0s_mk > 1e-4f) ?
		(1000.0f * th->tsens_step_c / th->netd_1p0s_mk) : NAN;
}

static double eval_step_cool_sse(const float *y_sc, int n_heat, int n_cool,
				 float dt_s, double tau_s, double lag_s,
				 float *y0_out, float *dy_ss_out, float *fit_out)
{
	const int n_tot = n_heat + n_cool;
	const double t_off = (double)n_heat * (double)dt_s;
	float g[NOKELVIN_EP_HEAT + NOKELVIN_EP_COOL];
	double sg = 0.0, sy = 0.0, sgg = 0.0, sgy = 0.0;
	for (int i = 0; i < n_tot; i++) {
		const double t = (double)i * (double)dt_s - lag_s;
		double gi = 0.0;
		if (t > 0.0 && t <= t_off) {
			gi = 1.0 - exp(-t / tau_s);
		} else if (t > t_off) {
			const double g_pk = 1.0 - exp(-t_off / tau_s);
			gi = g_pk * exp(-(t - t_off) / tau_s);
		}
		g[i] = (float)gi;
		sg += gi; sy += (double)y_sc[i];
		sgg += gi * gi; sgy += gi * (double)y_sc[i];
	}
	const double mg = sg / (double)n_tot, my = sy / (double)n_tot;
	const double den = sgg - (double)n_tot * mg * mg;
	const double dy_ss = (den > 1e-12) ? ((sgy - (double)n_tot * mg * my) / den) : 0.0;
	const double y0 = my - dy_ss * mg;
	double sse = 0.0;
	for (int i = 0; i < n_tot; i++) {
		const float yh = (float)(y0 + dy_ss * (double)g[i]);
		if (fit_out) fit_out[i] = yh;
		const double e = (double)y_sc[i] - (double)yh;
		sse += e * e;
	}
	if (y0_out) *y0_out = (float)y0;
	if (dy_ss_out) *dy_ss_out = (float)dy_ss;
	return sse;
}

static void identify_step_sysid(nokelvin_ws_t *ws, float dt_s, nokelvin_sysid_t *id)
{
	memset(id, 0, sizeof(*id));
	ols_line(ws->y_clean, NOKELVIN_OFF_BASE, NOKELVIN_EP_BASE, dt_s,
		 &id->y_base_ppb, &id->base_drift_ppb_s);
	const float *y_sc = &ws->y_clean[NOKELVIN_OFF_HEAT];
	const int n_tot = NOKELVIN_EP_HEAT + NOKELVIN_EP_COOL;
	double best_sse = 1e30, best_tau = 10.0, best_lag = 0.0;
	for (int li = 0; li <= 12; li++) {
		const double lag = (double)li * 0.10;
		for (int ti = 15; ti <= 450; ti += 5) {
			const double tau = (double)ti * 0.10;
			const double sse = eval_step_cool_sse(y_sc, NOKELVIN_EP_HEAT,
							      NOKELVIN_EP_COOL, dt_s,
							      tau, lag, NULL, NULL, NULL);
			if (sse < best_sse) { best_sse = sse; best_tau = tau; best_lag = lag; }
		}
	}
	for (int fi = -10; fi <= 10; fi++) {
		const double tau = fmax(0.5, best_tau + (double)fi * 0.05);
		const double sse = eval_step_cool_sse(y_sc, NOKELVIN_EP_HEAT, NOKELVIN_EP_COOL,
						      dt_s, tau, best_lag, NULL, NULL, NULL);
		if (sse < best_sse) { best_sse = sse; best_tau = tau; }
	}
	float y0_fit = 0.0f, dy_ss = 0.0f;
	best_sse = eval_step_cool_sse(y_sc, NOKELVIN_EP_HEAT, NOKELVIN_EP_COOL, dt_s,
				      best_tau, best_lag, &y0_fit, &dy_ss, ws->fit_curve);
	double my = 0.0, sst = 0.0;
	for (int i = 0; i < n_tot; i++) my += (double)y_sc[i];
	my /= (double)n_tot;
	for (int i = 0; i < n_tot; i++) sst += ((double)y_sc[i] - my) * ((double)y_sc[i] - my);
	id->tau_th_s = (float)best_tau;
	id->tau_lag_s = (float)best_lag;
	id->dy_ss_ppb = dy_ss;
	id->dy_peak_14s_ppb = (float)((double)dy_ss * (1.0 - exp(-14.0 / best_tau)));
	id->init_slope_ppb_s = dy_ss / (float)best_tau;
	id->step_sign = (dy_ss >= 0.0f) ? 1.0f : -1.0f;
	id->r2_fit = (sst > 1e-9) ? (float)(1.0 - best_sse / sst) : 0.0f;
	id->rmse_ppb = (float)sqrt(best_sse / (double)n_tot);
}

static void build_deconv_trace(const float *y_clean, int n_total, int start_ep,
			       int span_ep, float dt_s, float tau_th_s,
			       float step_sign, float *y_sm, float *p_out)
{
	for (int k = 0; k < n_total; k++) {
		const int km = (k > 0) ? (k - 1) : 0;
		const int kp = (k + 1 < n_total) ? (k + 1) : (n_total - 1);
		y_sm[k] = 0.25f * y_clean[km] + 0.50f * y_clean[k] + 0.25f * y_clean[kp];
	}
	float a_tr = 0.0f, b_tr = 0.0f;
	const int fit_len = (start_ep + span_ep <= n_total) ? span_ep : (n_total - start_ep);
	ols_line(y_sm, start_ep, fit_len, dt_s, &a_tr, &b_tr);
	for (int k = 0; k < n_total; k++) {
		const int km = (k > 0) ? (k - 1) : 0;
		const int kp = (k + 1 < n_total) ? (k + 1) : (n_total - 1);
		const float dt_span = (float)(kp - km) * dt_s;
		const float dydt = (dt_span > 1e-6f) ? ((y_sm[kp] - y_sm[km]) / dt_span) : 0.0f;
		const float y_tr = a_tr + b_tr * (float)(k - start_ep) * dt_s;
		p_out[k] = step_sign * (tau_th_s * dydt + (y_sm[k] - y_tr));
	}
}

void nokelvin_demod_manchester(const float *y_clean, int n_total,
			       int start_ep, int ep_per_bit, float dt_s,
			       float tau_th_s, float tau_lag_s,
			       float step_sign, float null_var_floor,
			       nokelvin_pkt_t *pkt)
{
	memset(pkt, 0, sizeof(*pkt));
	if (!y_clean || ep_per_bit < 4 || (ep_per_bit & 1) || dt_s <= 0.0f) return;
	const int h = ep_per_bit / 2;
	const int span_ep = NOKELVIN_PKT_BITS * ep_per_bit;
	if (start_ep < 0 || start_ep + span_ep > n_total) return;
	float y_sm[NOKELVIN_N_EPOCHS], p_hat[NOKELVIN_N_EPOCHS];
	build_deconv_trace(y_clean, n_total, start_ep, span_ep, dt_s, tau_th_s, step_sign, y_sm, p_hat);
	int lag_ep = (int)lroundf(tau_lag_s / dt_s);
	if (lag_ep < 0) lag_ep = 0;
	if (lag_ep > 4) lag_ep = 4;
	uint8_t rx = 0U;
	double sig_e = 0.0, w_var = 0.0;
	int w_cnt = 0;
	float min_m = 1e9f;
	for (int b = 0; b < NOKELVIN_PKT_BITS; b++) {
		double s0 = 0.0, s1 = 0.0;
		for (int i = 0; i < h; i++) {
			int idx0 = start_ep + b * ep_per_bit + i + lag_ep;
			int idx1 = start_ep + b * ep_per_bit + h + i + lag_ep;
			if (idx0 >= n_total) idx0 = n_total - 1;
			if (idx1 >= n_total) idx1 = n_total - 1;
			s0 += (double)p_hat[idx0];
			s1 += (double)p_hat[idx1];
		}
		const float m0 = (float)(s0 / (double)h), m1 = (float)(s1 / (double)h);
		const float mb = m0 - m1;
		pkt->bit_metrics[b] = mb;
		if (fabsf(mb) < min_m) min_m = fabsf(mb);
		sig_e += (double)mb * mb;
		rx = (uint8_t)((rx << 1) | ((mb >= 0.0f) ? 1U : 0U));
		for (int i = 1; i + 1 < h; i++) {
			int idx0 = start_ep + b * ep_per_bit + i + lag_ep;
			int idx1 = start_ep + b * ep_per_bit + h + i + lag_ep;
			if (idx0 < n_total && idx1 < n_total) {
				const double d0 = (double)p_hat[idx0] - m0, d1 = (double)p_hat[idx1] - m1;
				w_var += d0 * d0 + d1 * d1;
				w_cnt += 2;
			}
		}
	}
	const double in_var = (w_cnt > 2) ? (5.0 * (w_var / (double)w_cnt) / (double)h) : 1.0;
	const double n_flr = fmax(fmax(in_var, (double)null_var_floor), 1e-9);
	pkt->ep_per_bit = ep_per_bit;
	pkt->bitrate_bps = 1.0f / ((float)ep_per_bit * dt_s);
	pkt->rx_byte = rx;
	pkt->min_margin_ppb = min_m;
	pkt->snr_db = 10.0f * log10f((float)((sig_e / (double)NOKELVIN_PKT_BITS) / n_flr));
	pkt->active = (pkt->snr_db >= 8.0f);
}

static float measure_null_control(nokelvin_ws_t *ws, float dt_s,
				  const nokelvin_sysid_t *id, float *null_snr_out)
{
	const int off = NOKELVIN_OFF_NULL + 10;
	const int len = NOKELVIN_EP_NULL - 10;
	build_deconv_trace(ws->y_clean, NOKELVIN_N_EPOCHS, off, len, dt_s,
			   id->tau_th_s, id->step_sign, ws->y_smooth, ws->p_deconv);
	const int h = 10;
	double null_e = 0.0, w_var = 0.0;
	int w_cnt = 0;
	for (int b = 0; b < 3; b++) {
		double s0 = 0.0, s1 = 0.0;
		for (int i = 0; i < h; i++) {
			s0 += (double)ws->p_deconv[off + b * 20 + i];
			s1 += (double)ws->p_deconv[off + b * 20 + h + i];
		}
		const double m0 = s0 / h, m1 = s1 / h;
		const double mb = m0 - m1;
		null_e += mb * mb;
		for (int i = 1; i + 1 < h; i++) {
			const double d0 = (double)ws->p_deconv[off + b * 20 + i] - m0;
			const double d1 = (double)ws->p_deconv[off + b * 20 + h + i] - m1;
			w_var += d0 * d0 + d1 * d1;
			w_cnt += 2;
		}
	}
	const double me = null_e / 3.0;
	const double iv = (w_cnt > 2) ? (5.0 * (w_var / (double)w_cnt) / (double)h) : 1.0;
	*null_snr_out = 10.0f * log10f((float)(fmax(me, 1e-12) / fmax(iv, 1e-9)));
	return (float)fmax(me, iv);
}

int nokelvin_analyze(nokelvin_ws_t *ws, float dt_s, nokelvin_res_t *out)
{
	if (!ws || !out || dt_s <= 0.0f) return -1;
	int nv = 0;
	interp_clean_series(ws, NOKELVIN_N_EPOCHS, &nv);
	if (nv < 100) return -2;
	out->n_epochs = NOKELVIN_N_EPOCHS;
	out->n_valid = nv;
	out->valid_pct = 100.0f * (float)nv / (float)NOKELVIN_N_EPOCHS;
	float ax = 0.0f, bx = 0.0f;
	ols_line(ws->x_time_s, 0, NOKELVIN_N_EPOCHS, dt_s, &ax, &bx);
	double y_mean = 0.0;
	for (int k = 0; k < NOKELVIN_N_EPOCHS; k++) y_mean += (double)ws->y_clean[k];
	y_mean /= (double)NOKELVIN_N_EPOCHS;
	out->rf_vs_time_ppb = (float)(y_mean - (double)bx * 1.0e9);
	compute_thermo_cal(ws, dt_s, &out->thermo);
	identify_step_sysid(ws, dt_s, &out->sysid);
	const float null_flr = measure_null_control(ws, dt_s, &out->sysid, &out->null_snr_db);
	out->null_active = (out->null_snr_db >= 8.0f);
	nokelvin_demod_manchester(ws->y_clean, NOKELVIN_N_EPOCHS, NOKELVIN_OFF_PKT_A,
				  20, dt_s, out->sysid.tau_th_s, out->sysid.tau_lag_s,
				  out->sysid.step_sign, null_flr, &out->pkt_a);
	nokelvin_demod_manchester(ws->y_clean, NOKELVIN_N_EPOCHS, NOKELVIN_OFF_PKT_B,
				  10, dt_s, out->sysid.tau_th_s, out->sysid.tau_lag_s,
				  out->sysid.step_sign, null_flr * 2.0f, &out->pkt_b);
	build_deconv_trace(ws->y_clean, NOKELVIN_N_EPOCHS, NOKELVIN_OFF_PKT_A,
			   NOKELVIN_EP_PKT_A + NOKELVIN_EP_PKT_B, dt_s,
			   out->sysid.tau_th_s, out->sysid.step_sign,
			   ws->y_smooth, ws->p_deconv);
	out->ok = true;
	return 0;
}

static int j_s(char *buf, int max_len, int pos, const char *s)
{
	if (pos < 0 || pos >= max_len) return -1;
	const int w = snprintf(buf + pos, (size_t)(max_len - pos), "%s", s);
	return (w < 0 || pos + w >= max_len) ? -1 : (pos + w);
}

static int j_f(char *buf, int max_len, int pos, float v, int dec)
{
	if (pos < 0 || pos >= max_len) return -1;
	if (!isfinite(v)) return j_s(buf, max_len, pos, "null");
	const int w = snprintf(buf + pos, (size_t)(max_len - pos), "%.*f", dec, (double)v);
	return (w < 0 || pos + w >= max_len) ? -1 : (pos + w);
}

static int j_i(char *buf, int max_len, int pos, long v)
{
	if (pos < 0 || pos >= max_len) return -1;
	const int w = snprintf(buf + pos, (size_t)(max_len - pos), "%ld", v);
	return (w < 0 || pos + w >= max_len) ? -1 : (pos + w);
}

static int j_pkt(char *buf, int max_len, int pos, const char *key, const nokelvin_pkt_t *pk)
{
	pos = j_s(buf, max_len, pos, ",\""); pos = j_s(buf, max_len, pos, key);
	pos = j_s(buf, max_len, pos, "\":{\"active\":");
	pos = j_s(buf, max_len, pos, pk->active ? "true" : "false");
	pos = j_s(buf, max_len, pos, ",\"bps\":"); pos = j_f(buf, max_len, pos, pk->bitrate_bps, 2);
	pos = j_s(buf, max_len, pos, ",\"rx_byte\":"); pos = j_i(buf, max_len, pos, (long)pk->rx_byte);
	pos = j_s(buf, max_len, pos, ",\"snr_db\":"); pos = j_f(buf, max_len, pos, pk->snr_db, 2);
	pos = j_s(buf, max_len, pos, ",\"min_margin\":"); pos = j_f(buf, max_len, pos, pk->min_margin_ppb, 2);
	pos = j_s(buf, max_len, pos, ",\"metrics\":[");
	for (int i = 0; i < NOKELVIN_PKT_BITS; i++) {
		if (i > 0) pos = j_s(buf, max_len, pos, ",");
		pos = j_f(buf, max_len, pos, pk->bit_metrics[i], 2);
	}
	return j_s(buf, max_len, pos, "]}");
}

static int j_trace_sub(char *buf, int max_len, int pos, const nokelvin_ws_t *ws)
{
	pos = j_s(buf, max_len, pos, ",\"trace_2hz\":{\"y_ppb\":[");
	for (int k = 0; k < NOKELVIN_N_EPOCHS; k += 5) {
		if (k > 0) pos = j_s(buf, max_len, pos, ",");
		pos = j_f(buf, max_len, pos, ws->y_clean[k], 2);
	}
	pos = j_s(buf, max_len, pos, "],\"t_die_c\":[");
	for (int k = 0; k < NOKELVIN_N_EPOCHS; k += 5) {
		if (k > 0) pos = j_s(buf, max_len, pos, ",");
		pos = j_f(buf, max_len, pos, ws->ts_valid[k] ? ws->t_die_c[k] : NAN, 2);
	}
	pos = j_s(buf, max_len, pos, "],\"p_deconv\":[");
	for (int k = 0; k < NOKELVIN_N_EPOCHS; k += 5) {
		if (k > 0) pos = j_s(buf, max_len, pos, ",");
		pos = j_f(buf, max_len, pos, ws->p_deconv[k], 2);
	}
	return j_s(buf, max_len, pos, "]}");
}

int nokelvin_format_json(const nokelvin_ws_t *ws, const nokelvin_res_t *r,
			 char *buf, int max_len)
{
	if (!ws || !r || !buf || max_len < 128) return -1;
	int p = 0;
	p = j_s(buf, max_len, p, r->ok ? "{\"ok\":true" : "{\"ok\":false");
	p = j_s(buf, max_len, p, ",\"ver\":\"" NOKELVIN_VERSION "\",\"f_khz\":"); p = j_i(buf, max_len, p, (long)r->carrier_khz);
	p = j_s(buf, max_len, p, ",\"pci\":"); p = j_i(buf, max_len, p, r->pci);
	p = j_s(buf, max_len, p, ",\"nprb\":"); p = j_i(buf, max_len, p, r->nprb);
	p = j_s(buf, max_len, p, ",\"ports\":"); p = j_i(buf, max_len, p, r->ports);
	p = j_s(buf, max_len, p, r->tdd ? ",\"tdd\":true" : ",\"tdd\":false");
	p = j_s(buf, max_len, p, ",\"gain\":"); p = j_i(buf, max_len, p, r->gain);
	p = j_s(buf, max_len, p, ",\"corr_ppb\":"); p = j_i(buf, max_len, p, (long)r->corr_ppb);
	p = j_s(buf, max_len, p, ",\"n_epochs\":"); p = j_i(buf, max_len, p, r->n_epochs);
	p = j_s(buf, max_len, p, ",\"n_valid\":"); p = j_i(buf, max_len, p, r->n_valid);
	p = j_s(buf, max_len, p, ",\"valid_pct\":"); p = j_f(buf, max_len, p, r->valid_pct, 2);
	p = j_s(buf, max_len, p, ",\"sinr_db\":"); p = j_f(buf, max_len, p, r->mean_sinr_db, 2);
	p = j_s(buf, max_len, p, ",\"dsp_ms_avg\":"); p = j_f(buf, max_len, p, r->dsp_ms_avg, 2);
	p = j_s(buf, max_len, p, ",\"dsp_ms_max\":"); p = j_f(buf, max_len, p, r->dsp_ms_max, 2);
	p = j_s(buf, max_len, p, ",\"rf_vs_time_ppb\":"); p = j_f(buf, max_len, p, r->rf_vs_time_ppb, 2);
	p = j_s(buf, max_len, p, ",\"thermo\":{\"tsens_ok\":");
	p = j_s(buf, max_len, p, r->thermo.tsens_ok ? "true" : "false");
	p = j_s(buf, max_len, p, ",\"t_min_c\":"); p = j_f(buf, max_len, p, r->thermo.t_die_min_c, 2);
	p = j_s(buf, max_len, p, ",\"t_max_c\":"); p = j_f(buf, max_len, p, r->thermo.t_die_max_c, 2);
	p = j_s(buf, max_len, p, ",\"dt_c\":"); p = j_f(buf, max_len, p, r->thermo.dt_die_c, 2);
	p = j_s(buf, max_len, p, ",\"tsens_step_c\":"); p = j_f(buf, max_len, p, r->thermo.tsens_step_c, 3);
	p = j_s(buf, max_len, p, ",\"sens_ppb_per_c\":"); p = j_f(buf, max_len, p, r->thermo.sens_ppb_per_c, 2);
	p = j_s(buf, max_len, p, ",\"r_corr\":"); p = j_f(buf, max_len, p, r->thermo.r_corr, 4);
	p = j_s(buf, max_len, p, ",\"sigma_0p1s_ppb\":"); p = j_f(buf, max_len, p, r->thermo.sigma_y_0p1s_ppb, 3);
	p = j_s(buf, max_len, p, ",\"sigma_1p0s_ppb\":"); p = j_f(buf, max_len, p, r->thermo.sigma_y_1p0s_ppb, 3);
	p = j_s(buf, max_len, p, ",\"netd_0p1s_mk\":"); p = j_f(buf, max_len, p, r->thermo.netd_0p1s_mk, 2);
	p = j_s(buf, max_len, p, ",\"netd_1p0s_mk\":"); p = j_f(buf, max_len, p, r->thermo.netd_1p0s_mk, 2);
	p = j_s(buf, max_len, p, ",\"res_gain_x\":"); p = j_f(buf, max_len, p, r->thermo.res_gain_x, 1);
	p = j_s(buf, max_len, p, "},\"sysid\":{\"y_base_ppb\":"); p = j_f(buf, max_len, p, r->sysid.y_base_ppb, 2);
	p = j_s(buf, max_len, p, ",\"base_drift_ppb_s\":"); p = j_f(buf, max_len, p, r->sysid.base_drift_ppb_s, 3);
	p = j_s(buf, max_len, p, ",\"dy_14s_ppb\":"); p = j_f(buf, max_len, p, r->sysid.dy_peak_14s_ppb, 2);
	p = j_s(buf, max_len, p, ",\"dy_ss_ppb\":"); p = j_f(buf, max_len, p, r->sysid.dy_ss_ppb, 2);
	p = j_s(buf, max_len, p, ",\"tau_th_s\":"); p = j_f(buf, max_len, p, r->sysid.tau_th_s, 2);
	p = j_s(buf, max_len, p, ",\"tau_lag_s\":"); p = j_f(buf, max_len, p, r->sysid.tau_lag_s, 2);
	p = j_s(buf, max_len, p, ",\"init_slope_ppb_s\":"); p = j_f(buf, max_len, p, r->sysid.init_slope_ppb_s, 2);
	p = j_s(buf, max_len, p, ",\"r2_fit\":"); p = j_f(buf, max_len, p, r->sysid.r2_fit, 4);
	p = j_s(buf, max_len, p, ",\"rmse_ppb\":"); p = j_f(buf, max_len, p, r->sysid.rmse_ppb, 2);
	p = j_s(buf, max_len, p, "}");
	p = j_pkt(buf, max_len, p, "pkt_0p5bps", &r->pkt_a);
	p = j_pkt(buf, max_len, p, "pkt_1p0bps", &r->pkt_b);
	p = j_s(buf, max_len, p, ",\"null_ctrl\":{\"active\":");
	p = j_s(buf, max_len, p, r->null_active ? "true" : "false");
	p = j_s(buf, max_len, p, ",\"snr_db\":"); p = j_f(buf, max_len, p, r->null_snr_db, 2);
	p = j_s(buf, max_len, p, "}");
	p = j_trace_sub(buf, max_len, p, ws);
	return j_s(buf, max_len, p, "}");
}
