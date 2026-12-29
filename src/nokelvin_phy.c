/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* NoKelvin v1.0.0: Fast 40 MS/s LTE SF 0 Port-0 CRS (l=0, l=7) carrier
 * frequency & arrival-timing tracker + heater schedule helper.
 * Zero heap, 0 B static .data/.bss. */
#include "nokelvin.h"

#include <math.h>
#include <string.h>

#define NK_TWO_PI  6.28318530717958647692
#define NK_SQRT1_2 0.70710678118654752440f

static double sym_start_30m(int l)
{
	return (l == 7) ? 15520.0 : 160.0;
}

static int crs_fft_bin(int k_log, int nprb)
{
	const int half = 6 * nprb;
	return (k_log < half) ? (NOVSA_NFFT - half + k_log) : (1 + k_log - half);
}

static void crs_gen_sf0_p0(int l, int pci, int nprb,
			   float rr[2 * NOVSA_MAX_PRB], float ri[2 * NOVSA_MAX_PRB],
			   int *v_out)
{
	const int ns = l / 7;
	const uint32_t c_init = 1024U * (uint32_t)(7 * (ns + 1) + 1) *
				(uint32_t)(2 * pci + 1) + (uint32_t)(2 * pci + 1);
	uint32_t x1 = 0U, x2 = 0U;
	novsa_gold_init(c_init, &x1, &x2);
	const int skip = 2 * (110 - nprb);
	for (int i = 0; i < skip; i++) (void)novsa_gold_bit(&x1, &x2);
	for (int m = 0; m < 2 * nprb; m++) {
		rr[m] = novsa_gold_bit(&x1, &x2) ? -NK_SQRT1_2 : NK_SQRT1_2;
		ri[m] = novsa_gold_bit(&x1, &x2) ? -NK_SQRT1_2 : NK_SQRT1_2;
	}
	*v_out = pci % 6;
}

static float cp_corr_1sym(const int16_t *iq40, int n_samp, int base)
{
	const int lag = 2667;
	const int p = base + 208;
	if (p - 208 < 0 || p - 1 + lag >= n_samp) return 0.0f;
	float sr = 0.0f, si = 0.0f, ex = 0.0f, ey = 0.0f;
	for (int i = 1; i <= 208; i++) {
		const int a = p - i, b = a + lag;
		const float ar = (float)iq40[2 * a], ai = (float)iq40[2 * a + 1];
		const float br = (float)iq40[2 * b], bi = (float)iq40[2 * b + 1];
		sr += ar * br + ai * bi;
		si += ai * br - ar * bi;
		ex += ar * ar + ai * ai;
		ey += br * br + bi * bi;
	}
	return sqrtf(sr * sr + si * si) / (sqrtf(ex * ey) + 1e-6f);
}

static double search_sym0(const int16_t *iq40, int n_samp, double lead_40m,
			  bool narrow)
{
	double best_pos = lead_40m;
	float best_m = -1.0f;
	const int span = narrow ? 160 : 800;
	const int step = narrow ? 12 : 32;
	const int lo = (int)floor(lead_40m) - span;
	const int hi = (int)ceil(lead_40m) + span;
	for (int p = lo; p <= hi; p += step) {
		if (p < 4 || p + 24000 >= n_samp) continue;
		const float m = cp_corr_1sym(iq40, n_samp, p);
		if (m > best_m) { best_m = m; best_pos = (double)p; }
	}
	const int rlo = (int)llround(best_pos) - step;
	const int rhi = (int)llround(best_pos) + step;
	for (int p = rlo; p <= rhi; p += 4) {
		if (p < 4 || p + 24000 >= n_samp) continue;
		const float m = cp_corr_1sym(iq40, n_samp, p);
		if (m > best_m) { best_m = m; best_pos = (double)p; }
	}
	return best_pos;
}

static void extract_p0_sym(novsa_ws_t *ws, const int16_t *iq40, int n_samp,
			   double sym0_40m, const novsa_cell_t *cell,
			   int l, float cfo_hz, float *hr, float *hi)
{
	const double step = NOVSA_FS_40M / NOVSA_FS_30M;
	novsa_resample_sym_40m(iq40, n_samp, sym0_40m + sym_start_30m(l) * step,
			       cfo_hz, ws, ws->fft_buf);
	novsa_fft_radix2(ws->fft_buf, NOVSA_NFFT, -1);
	float rr[2 * NOVSA_MAX_PRB], ri[2 * NOVSA_MAX_PRB];
	int shift = 0;
	crs_gen_sf0_p0(l, cell->pci, cell->nprb, rr, ri, &shift);
	const int n_crs = 2 * cell->nprb;
	for (int m = 0; m < n_crs; m++) {
		const int b = crs_fft_bin(6 * m + shift, cell->nprb);
		const float yr = ws->fft_buf[2 * b], yi = ws->fft_buf[2 * b + 1];
		hr[m] = yr * rr[m] + yi * ri[m];
		hi[m] = yi * rr[m] - yr * ri[m];
	}
}

static float cir256_dt_s(novsa_ws_t *ws, const float *hr, const float *hi, int nprb)
{
	const int n_crs = 2 * nprb;
	memset(ws->scratch, 0, 512U * sizeof(float));
	for (int m = 0; m < n_crs; m++) {
		const float w = 0.5f * (1.0f - cosf((float)(NK_TWO_PI * (double)m / (double)(n_crs - 1))));
		const int db = (m < nprb) ? (256 - nprb + m) : (m - nprb);
		ws->scratch[2 * db] = w * hr[m];
		ws->scratch[2 * db + 1] = w * hi[m];
	}
	novsa_fft_radix2(ws->scratch, 256, 1);
	int pk = 0;
	float pke = -1.0f;
	for (int i = 0; i < 256; i++) {
		const float re = ws->scratch[2 * i], im = ws->scratch[2 * i + 1];
		const float e = re * re + im * im;
		if (e > pke) { pke = e; pk = i; }
	}
	const int i0 = (pk + 255) & 255, i2 = (pk + 1) & 255;
	const float e0 = ws->scratch[2 * i0] * ws->scratch[2 * i0] + ws->scratch[2 * i0 + 1] * ws->scratch[2 * i0 + 1];
	const float e2 = ws->scratch[2 * i2] * ws->scratch[2 * i2] + ws->scratch[2 * i2 + 1] * ws->scratch[2 * i2 + 1];
	const float den = e0 - 2.0f * pke + e2;
	float sub = (fabsf(den) > 1e-12f) ? (0.5f * (e0 - e2) / den) : 0.0f;
	if (sub < -0.6f) sub = -0.6f;
	if (sub > 0.6f) sub = 0.6f;
	const float spk = ((pk > 128) ? (float)(pk - 256) : (float)pk) + sub;
	return spk / (256.0f * 90000.0f);
}

static float cfo_step_05ms(const novsa_ws_t *ws, int nprb, float *coh_out)
{
	const int n_crs = 2 * nprb;
	const float *ar = ws->crs_p01_re[0][0], *ai = ws->crs_p01_im[0][0];
	const float *br = ws->crs_p01_re[0][1], *bi = ws->crs_p01_im[0][1];
	double cr = 0.0, ci = 0.0, ea = 0.0, eb = 0.0;
	for (int m = 0; m < n_crs; m++) {
		cr += (double)br[m] * ar[m] + (double)bi[m] * ai[m];
		ci += (double)bi[m] * ar[m] - (double)br[m] * ai[m];
		ea += (double)ar[m] * ar[m] + (double)ai[m] * ai[m];
		eb += (double)br[m] * br[m] + (double)bi[m] * bi[m];
	}
	const double pn = sqrt(ea * eb);
	const float coh = (pn > 1e-12) ? (float)(hypot(cr, ci) / pn) : 0.0f;
	if (coh_out) *coh_out = coh;
	if (coh < 0.35f) return 0.0f;
	return (float)(atan2(ci, cr) / (NK_TWO_PI * 0.0005));
}

static float crs_2sym_sinr_db(const novsa_ws_t *ws, int nprb)
{
	const int n_crs = 2 * nprb;
	double sig = 0.0, d2 = 0.0;
	for (int s = 0; s < 2; s++) {
		const float *hr = ws->crs_p01_re[0][s], *hi = ws->crs_p01_im[0][s];
		for (int m = 0; m < n_crs; m++) sig += (double)hr[m] * hr[m] + (double)hi[m] * hi[m];
		for (int m = 1; m + 1 < n_crs; m++) {
			const double dr = (double)hr[m + 1] - 2.0 * hr[m] + hr[m - 1];
			const double di = (double)hi[m + 1] - 2.0 * hi[m] + hi[m - 1];
			d2 += dr * dr + di * di;
		}
	}
	const double pwr = sig / (double)(2 * n_crs);
	const double nse = fmax(d2 / (double)(12 * (n_crs - 2)), 1e-12);
	return (float)(10.0 * log10(fmax(pwr, 1e-12) / nse));
}

void nokelvin_ws_init(nokelvin_ws_t *ws)
{
	if (!ws) return;
	memset(ws, 0, sizeof(*ws));
	novsa_ws_init(&ws->lte_ws);
	ws->ready = true;
}

uint8_t nokelvin_schedule_heater(int epoch, uint8_t tx_a, uint8_t tx_b)
{
	if (epoch < NOKELVIN_OFF_HEAT) return 0U;
	if (epoch < NOKELVIN_OFF_COOL) return 1U;
	if (epoch < NOKELVIN_OFF_PKT_A) return 0U;
	if (epoch < NOKELVIN_OFF_PKT_B) {
		const int rel = epoch - NOKELVIN_OFF_PKT_A;
		const int b = rel / 20, sub = rel % 20;
		const uint8_t bit = (tx_a >> (7 - b)) & 1U;
		return bit ? ((sub < 10) ? 1U : 0U) : ((sub < 10) ? 0U : 1U);
	}
	if (epoch < NOKELVIN_OFF_NULL) {
		const int rel = epoch - NOKELVIN_OFF_PKT_B;
		const int b = rel / 10, sub = rel % 10;
		const uint8_t bit = (tx_b >> (7 - b)) & 1U;
		return bit ? ((sub < 5) ? 1U : 0U) : ((sub < 5) ? 0U : 1U);
	}
	return 0U;
}

double nokelvin_y_rf_ppb(uint32_t carrier_khz, int32_t corr_ppb,
			 int32_t lo_res_hz, double cfo_hz)
{
	const double f_hz = (double)carrier_khz * 1000.0;
	if (f_hz <= 0.0) return 0.0;
	return (double)corr_ppb - ((cfo_hz + (double)lo_res_hz) * 1.0e9 / f_hz);
}

int nokelvin_lte_obs_40m(nokelvin_ws_t *ws, const int16_t *iq40, int n_samp,
			 const novsa_cell_t *cell, double lead_40m,
			 bool narrow_search, nokelvin_obs_t *out)
{
	if (!ws || !iq40 || !cell || !out || !novsa_valid_nprb(cell->nprb)) return -1;
	if (cell->pci < 0 || cell->pci > 503 || n_samp < 26000) return -1;
	if (!ws->ready) nokelvin_ws_init(ws);
	memset(out, 0, sizeof(*out));
	out->nprb = cell->nprb;
	novsa_ws_t *lw = &ws->lte_ws;
	const double c = search_sym0(iq40, n_samp, lead_40m, narrow_search);
	extract_p0_sym(lw, iq40, n_samp, c, cell, 0, cell->cfo_hz,
		       lw->crs_p01_re[0][0], lw->crs_p01_im[0][0]);
	const double sym0_p1 = c + (double)cir256_dt_s(lw, lw->crs_p01_re[0][0],
						       lw->crs_p01_im[0][0], cell->nprb) * NOVSA_FS_40M;
	float cfo = cell->cfo_hz, coh = 0.0f;
	extract_p0_sym(lw, iq40, n_samp, sym0_p1, cell, 0, cfo, lw->crs_p01_re[0][0], lw->crs_p01_im[0][0]);
	extract_p0_sym(lw, iq40, n_samp, sym0_p1, cell, 7, cfo, lw->crs_p01_re[0][1], lw->crs_p01_im[0][1]);
	const float df1 = cfo_step_05ms(lw, cell->nprb, &coh);
	if (coh >= 0.35f && fabsf(df1) < 900.0f) {
		cfo += df1;
		if (fabsf(df1) > 45.0f) {
			extract_p0_sym(lw, iq40, n_samp, sym0_p1, cell, 0, cfo, lw->crs_p01_re[0][0], lw->crs_p01_im[0][0]);
			extract_p0_sym(lw, iq40, n_samp, sym0_p1, cell, 7, cfo, lw->crs_p01_re[0][1], lw->crs_p01_im[0][1]);
			const float df2 = cfo_step_05ms(lw, cell->nprb, &coh);
			if (coh >= 0.35f && fabsf(df2) < 900.0f) cfo += df2;
		}
	}
	const float dt2 = cir256_dt_s(lw, lw->crs_p01_re[0][0], lw->crs_p01_im[0][0], cell->nprb);
	const double sym0_fine = sym0_p1 + (double)dt2 * NOVSA_FS_40M;
	const float sinr = crs_2sym_sinr_db(lw, cell->nprb);
	out->sym0_pos_40m = sym0_fine;
	out->cfo_hz = cfo;
	out->rs_sinr_db = sinr;
	out->crs_coh = coh;
	out->ok = (sinr >= 9.0f && coh >= 0.48f && fabs(sym0_fine - lead_40m) < 1600.0 &&
		   isfinite(sym0_fine) && isfinite(cfo));
	return out->ok ? 0 : -2;
}
