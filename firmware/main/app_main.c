/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* NoKelvin v1.0.0: Standalone bare ESP32-S3 Stratum-1 cellular quartz
 * micro-calorimeter, die-to-crystal SysID & blind thermal-clock transceiver. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/temperature_sensor.h"
#include "esp_heap_caps.h"
#include "esp_sdr/esp_sdr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nokelvin.h"
#include "nvs_flash.h"
#include "sdr_os.h"
#include "watcher_trial.h"

#define NK_FRAME_CYC 2400000ULL
#define NK_SLOT_FR   10U
#define NK_LEAD_US   50U
#define NK_WAIT_US   8000U
#define NK_UNPACK_N  30000
#define NK_JSON_SZ   16384U

static const uint32_t g_pref_f[4] = { 1937500U, 2605000U, 2120000U, 2650000U };

typedef struct {
	nokelvin_ws_t *ws;
	uint32_t      *words;
	int16_t       *iq40;
	char          *json;
	volatile int   heater_mode;
	volatile int   heater_done;
	volatile float heater_sink;
} nk_ctx_t;

static void *psram_calloc(size_t n, size_t sz)
{
	void *p = heap_caps_calloc(n, sz, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
	if (!p) p = heap_caps_calloc(n, sz, MALLOC_CAP_8BIT);
	return p;
}

static float burn_slice(uint32_t n_iter, float seed)
{
	float a = seed + 1.00013f, b = 0.99987f, c = 1.41421f, d = 0.70711f;
	uint32_t u = 0x9E3779B9U, v = 0x85EBCA6BU;
	for (uint32_t i = 0U; i < n_iter; i++) {
		a = a * 0.99991f + b * 0.00017f;
		b = b * 0.99989f + c * 0.00019f;
		c = c * 0.99993f + d * 0.00013f;
		d = d * 0.99983f + a * 0.00023f;
		u = (u ^ (u >> 13)) * 0xC2B2AE35U + i;
		v = (v ^ (v >> 16)) * 0x27D4EB2DU + u;
	}
	return a + b + c + d + (float)(v & 0xFFU) * 1e-6f;
}

static void heater_task_fn(void *arg)
{
	nk_ctx_t *ctx = (nk_ctx_t *)arg;
	float acc = 1.234f;
	for (uint32_t step = 0U; step < 200000U; step++) {
		const int m = ctx->heater_mode;
		if (m < 0) break;
		if (m > 0) {
			acc = burn_slice(48000U, acc);
			ctx->heater_sink = acc;
			vTaskDelay(pdMS_TO_TICKS(1));
		} else {
			vTaskDelay(pdMS_TO_TICKS(10));
		}
	}
	ctx->heater_done = 1;
	vTaskDelete(NULL);
}

static bool burst_stats(enum esp_sdr_rate rate, int *max_abs_out, float *rms_out)
{
	struct esp_sdr_rx_burst b = { 0 };
	if (esp_sdr_rx_capture_at(rate, 2048U, &b, 0ULL, 0U, NULL) != 0 ||
	    !b.words || b.count < 256U) return false;
	float si = 0.0f, sq = 0.0f, s2 = 0.0f;
	int max_abs = 0;
	for (size_t k = 0U; k < b.count; k++) {
		const int ii = (int)esp_sdr_rx_i(b.words[k]);
		const int qq = (int)esp_sdr_rx_q(b.words[k]);
		const int ai = (ii < 0) ? -ii : ii, aq = (qq < 0) ? -qq : qq;
		if (ai > max_abs) max_abs = ai;
		if (aq > max_abs) max_abs = aq;
		si += (float)ii; sq += (float)qq; s2 += (float)(ii * ii + qq * qq);
	}
	const float cnt = (float)b.count;
	const float var = (s2 / cnt) - ((si / cnt) * (si / cnt) + (sq / cnt) * (sq / cnt));
	*max_abs_out = max_abs;
	*rms_out = (var > 0.0f) ? sqrtf(var) : 0.0f;
	return true;
}

static int lock_gain(uint32_t f_khz, int lpf, enum esp_sdr_rate rate)
{
	static const int gains[7] = { 52, 48, 44, 40, 36, 32, 28 };
	(void)esp_sdr_rx_set_lpf(lpf);
	(void)esp_sdr_set_freq_khz(f_khz);
	for (int i = 0; i < 7; i++) {
		if (esp_sdr_rx_set_gain(gains[i]) != 0) continue;
		int ok_b = 0, good_b = 0;
		for (int n = 0; n < 3; n++) {
			int max_abs = 0;
			float rms = 0.0f;
			if (!burst_stats(rate, &max_abs, &rms)) continue;
			ok_b++;
			if (max_abs < 200 && rms <= 32.0f) good_b++;
		}
		if (ok_b >= 2 && good_b >= 2) return gains[i];
	}
	(void)esp_sdr_rx_set_gain(28);
	return 28;
}

static int capture_span(enum esp_sdr_rate rate, uint64_t at_cyc, uint32_t max_wait_us,
			uint32_t *words_out, uint64_t *t0_out)
{
	struct esp_sdr_rx_span sp = { 0 };
	if (esp_sdr_rx_capture_span_at(rate, ESP_SDR_RX_SPAN_MAX, at_cyc,
				       max_wait_us, NULL, NULL, &sp) != 0) return -1;
	if (sp.count < ESP_SDR_RX_SPAN_MAX) return -1;
	esp_sdr_rx_span_copy(&sp, 0U, ESP_SDR_RX_SPAN_MAX, words_out);
	if (t0_out) *t0_out = sp.t0;
	return 0;
}

static uint64_t advance_cyc(uint64_t base, uint64_t period, uint64_t lead_cyc)
{
	const uint64_t now = sdr_cycles64() + lead_cyc;
	if (base >= now || period == 0ULL) return base;
	return base + ((now - base + period - 1ULL) / period) * period;
}

static void wait_until_near(nk_ctx_t *ctx, uint64_t cap_at, bool burn_c0)
{
	float acc = 0.5f;
	for (int w = 0; w < 120; w++) {
		const int64_t rem = (int64_t)(cap_at - sdr_cycles64());
		if (rem <= 720000LL) return;
		if (burn_c0 && rem > 1440000LL) {
			acc = burn_slice(9000U, acc);
			ctx->heater_sink = acc;
			if ((w & 3) == 3) vTaskDelay(pdMS_TO_TICKS(1));
			continue;
		}
		int64_t ms = (rem - 480000LL) / 240000LL;
		if (ms < 1LL) ms = 1LL;
		if (ms > 10LL) ms = 10LL;
		vTaskDelay(pdMS_TO_TICKS((uint32_t)ms));
	}
}

static bool try_mib(nk_ctx_t *ctx, int32_t ppb, novsa_cell_t *cell, uint64_t *sf0_io)
{
	const uint64_t fcyc = (uint64_t)((int64_t)NK_FRAME_CYC * (1000000000LL + ppb) / 1000000000LL);
	for (int m = 0; m < 4 && !cell->mib_ok; m++) {
		const uint64_t target = advance_cyc(*sf0_io, fcyc, 480000ULL);
		wait_until_near(ctx, target - 12000ULL, false);
		uint64_t mt0 = 0ULL;
		if (capture_span(ESP_SDR_RATE_16MSPS, target - 12000ULL, NK_WAIT_US, ctx->words, &mt0) == 0) {
			const double sf0_pos = (double)((int64_t)target - (int64_t)mt0) / 15.0;
			if (novsa_decode_mib_16m(ctx->words, (int)ESP_SDR_RX_SPAN_MAX,
						 &ctx->ws->lte_ws, cell, sf0_pos) == 0) {
				*sf0_io = target;
				return true;
			}
		}
	}
	return cell->mib_ok;
}

static bool lock_lte(nk_ctx_t *ctx, uint32_t f_khz, novsa_cell_t *cell_out,
		     uint64_t *sf0_cyc_out, int32_t *ppb_out)
{
	(void)esp_sdr_set_freq_corr_ppb(0);
	const int gain = lock_gain(f_khz, ESP_SDR_RX_LPF_AUTO, ESP_SDR_RATE_16MSPS);
	float max_pss = 0.0f;
	for (int t = 0; t < 16; t++) {
		uint64_t t0 = 0ULL;
		if (capture_span(ESP_SDR_RATE_16MSPS, 0ULL, 0U, ctx->words, &t0) != 0) continue;
		if (novsa_sync_16m(ctx->words, (int)ESP_SDR_RX_SPAN_MAX,
				   &ctx->ws->lte_ws, cell_out) != 0) {
			if (cell_out->pss_metric > max_pss) max_pss = cell_out->pss_metric;
			vTaskDelay(pdMS_TO_TICKS(2));
			continue;
		}
		int64_t sf_off = llround(cell_out->sf_start_16m * 15.0);
		if (cell_out->sf_idx == 5) sf_off += 1200000LL;
		uint64_t sf0_cyc = (uint64_t)((int64_t)t0 + sf_off);
		const int32_t ppb = -(int32_t)lroundf(cell_out->cfo_hz * 1e6f / (float)f_khz);
		(void)esp_sdr_set_freq_corr_ppb(ppb);
		(void)esp_sdr_set_freq_khz(f_khz);
		vTaskDelay(pdMS_TO_TICKS(2));
		cell_out->cfo_hz = -(float)esp_sdr_get_lo_residual_hz();
		if (try_mib(ctx, ppb, cell_out, &sf0_cyc)) {
			sdr_console_printf("[NOKELVIN] LOCK f=%lu g=%d pci=%d nprb=%d ports=%d tdd=%d ppb=%ld\n",
					   (unsigned long)f_khz, gain, cell_out->pci, cell_out->nprb,
					   cell_out->ports, cell_out->tdd ? 1 : 0, (long)ppb);
			*sf0_cyc_out = sf0_cyc; *ppb_out = ppb;
			return true;
		}
		(void)esp_sdr_set_freq_corr_ppb(0);
		(void)esp_sdr_set_freq_khz(f_khz);
	}
	sdr_console_printf("[NOKELVIN] NO_LOCK f=%lu g=%d max_pss=%.3f\n",
			   (unsigned long)f_khz, gain, (double)max_pss);
	return false;
}

static int probe_40m(nk_ctx_t *ctx, const novsa_cell_t *cell, uint64_t sf0_cyc,
		     uint64_t fcyc, uint32_t f_khz, int32_t *lo_out, float *cfo_out)
{
	int gain = lock_gain(f_khz, 12, ESP_SDR_RATE_40MSPS);
	vTaskDelay(pdMS_TO_TICKS(8));
	const uint64_t lead_cyc = (uint64_t)NK_LEAD_US * 240ULL;
	int32_t lo_res = esp_sdr_get_lo_residual_hz();
	float cfo_est = -(float)lo_res;
	for (int p = 0; p < 4; p++) {
		const uint64_t target = advance_cyc(sf0_cyc, fcyc, 720000ULL);
		wait_until_near(ctx, target - lead_cyc, false);
		uint64_t t0 = 0ULL;
		if (capture_span(ESP_SDR_RATE_40MSPS, target - lead_cyc, NK_WAIT_US, ctx->words, &t0) != 0) continue;
		const double lead_40m = (double)((int64_t)target - (int64_t)t0) / 6.0;
		novsa_unpack_words(ctx->words, NK_UNPACK_N, ctx->iq40);
		novsa_cell_t adj = *cell; adj.cfo_hz = cfo_est;
		nokelvin_obs_t obs;
		if (nokelvin_lte_obs_40m(ctx->ws, ctx->iq40, NK_UNPACK_N, &adj, lead_40m, false, &obs) == 0) {
			cfo_est = obs.cfo_hz;
		}
	}
	*lo_out = lo_res; *cfo_out = cfo_est;
	return gain;
}

#if defined(SDR_ENABLE_TX) && SDR_ENABLE_TX
#include <errno.h>
#include <esp_sdr/esp_sdr_tx.h>
#include "softsim_gate.h"
#include "nokelvin_tx_step.h"

static int sdr_tx_set_gain_gated(const softsim_gate_t *gate, int gain) __attribute__((used));
static int sdr_tx_set_gain_gated(const softsim_gate_t *gate, int gain)
{
    const int rc = softsim_gate_require_tx(gate);
    if (rc != 0) return rc;
    return esp_sdr_tx_set_gain(gain);
}

static void sdr_tx_banner(void)
{
    softsim_gate_t gate = {0};
    const int rc = sdr_tx_set_gain_gated(&gate, 0);
    printf("[SDR-TX] SoftSIM-gated RX/TX variant enabled (unarmed rc=%d; load 130-hex TLV to arm)\n", rc);
}
#endif

void app_main(void)
{
#if defined(SDR_ENABLE_TX) && SDR_ENABLE_TX
    sdr_tx_banner();
#endif

#if defined(SDR_BOARD_WATCHER) && SDR_BOARD_WATCHER
	wt_ctx_t trial;
	if (!watcher_trial_preflight(&trial)) return;
#else
	const esp_err_t ne = nvs_flash_init();
	if (ne == ESP_ERR_NVS_NO_FREE_PAGES || ne == ESP_ERR_NVS_NEW_VERSION_FOUND) {
		(void)nvs_flash_erase(); (void)nvs_flash_init();
	}
#endif
	sdr_os_init();
	if (esp_sdr_init() != 0) {
#if defined(SDR_BOARD_WATCHER) && SDR_BOARD_WATCHER
		watcher_trial_finish(&trial, "nokelvin_fw", "nokelvin", NULL,
				     "{\"app\":\"nokelvin_fw\",\"v\":\"" NOKELVIN_VERSION "\",\"ok\":false,\"reason\":\"sdr_init\"}");
#endif
		return;
	}
	nk_ctx_t ctx = { 0 };
	ctx.ws = (nokelvin_ws_t *)psram_calloc(1U, sizeof(*ctx.ws));
	ctx.words = (uint32_t *)psram_calloc(ESP_SDR_RX_SPAN_MAX, sizeof(uint32_t));
	ctx.iq40 = (int16_t *)psram_calloc(NK_UNPACK_N * 2U, sizeof(int16_t));
	ctx.json = (char *)psram_calloc(NK_JSON_SZ, sizeof(char));
	if (!ctx.ws || !ctx.words || !ctx.iq40 || !ctx.json) {
		free(ctx.ws); free(ctx.words); free(ctx.iq40); free(ctx.json);
#if defined(SDR_BOARD_WATCHER) && SDR_BOARD_WATCHER
		watcher_trial_finish(&trial, "nokelvin_fw", "nokelvin", NULL,
				     "{\"app\":\"nokelvin_fw\",\"v\":\"" NOKELVIN_VERSION "\",\"ok\":false,\"reason\":\"oom\"}");
#endif
		return;
	}
	nokelvin_ws_init(ctx.ws);
	novsa_cell_t cell; uint64_t sf0_cyc = 0ULL; int32_t ppb = 0, lo_res = 0;
	uint32_t f_khz = 0U; float cfo_trk = 0.0f;
	for (int i = 0; i < 4 && f_khz == 0U; i++) {
#if defined(SDR_BOARD_WATCHER) && SDR_BOARD_WATCHER
		if (watcher_trial_deadline_reached(&trial)) break;
#endif
		if (lock_lte(&ctx, g_pref_f[i], &cell, &sf0_cyc, &ppb)) f_khz = g_pref_f[i];
	}
	if (f_khz == 0U) {
		sdr_console_printf("[NOKELVIN] NO_CARRIER\n");
		free(ctx.ws); free(ctx.words); free(ctx.iq40); free(ctx.json);
#if defined(SDR_BOARD_WATCHER) && SDR_BOARD_WATCHER
		char sum[192];
		(void)snprintf(sum, sizeof(sum),
			       "{\"app\":\"nokelvin_fw\",\"v\":\"" NOKELVIN_VERSION "\",\"seq\":%lu,\"ok\":false,\"reason\":\"no_carrier\"}",
			       (unsigned long)trial.seq);
		watcher_trial_finish(&trial, "nokelvin_fw", "nokelvin", NULL, sum);
#endif
		return;
	}
	const uint64_t fcyc = (uint64_t)((int64_t)NK_FRAME_CYC * (1000000000LL + ppb) / 1000000000LL);
	const int gain = probe_40m(&ctx, &cell, sf0_cyc, fcyc, f_khz, &lo_res, &cfo_trk);
	temperature_sensor_handle_t tsens = NULL;
	temperature_sensor_config_t tcfg = TEMPERATURE_SENSOR_CONFIG_DEFAULT(10, 80);
	if (temperature_sensor_install(&tcfg, &tsens) == ESP_OK && temperature_sensor_enable(tsens) != ESP_OK) {
		(void)temperature_sensor_uninstall(tsens); tsens = NULL;
	}
	(void)xTaskCreatePinnedToCore(heater_task_fn, "nk_heat", 4096U, &ctx, 4, NULL, 1);
	bool anchored = false; uint64_t t_prev = 0ULL, t0_ref = 0ULL;
	double sym0_ref = 0.0, sinr_sum = 0.0, dsp_sum = 0.0, y_trk = (double)ppb * 1.0e-9;
	float dsp_max = 0.0f; int n_ok = 0;
	const uint64_t lead_cyc = (uint64_t)NK_LEAD_US * 240ULL;
	for (int k = 0; k < NOKELVIN_N_EPOCHS; k++) {
#if defined(SDR_BOARD_WATCHER) && SDR_BOARD_WATCHER
		if (watcher_trial_deadline_reached(&trial)) break;
#endif
		const uint8_t h_on = nokelvin_schedule_heater(k, NOKELVIN_TX_BYTE_A, NOKELVIN_TX_BYTE_B);
		ctx.heater_mode = (int)h_on;
		const uint64_t target = anchored ?
			(t_prev + (uint64_t)llround((double)NK_SLOT_FR * 2400000.0 * (1.0 + y_trk))) :
			advance_cyc(sf0_cyc, fcyc, 720000ULL);
		t_prev = target;
		wait_until_near(&ctx, target - lead_cyc, h_on != 0U);
		uint64_t t0 = 0ULL;
		if (capture_span(ESP_SDR_RATE_40MSPS, target - lead_cyc, NK_WAIT_US, ctx.words, &t0) == 0) {
			const uint64_t d0 = sdr_cycles64();
			const double lead_40m = (double)((int64_t)target - (int64_t)t0) / 6.0;
			novsa_unpack_words(ctx.words, NK_UNPACK_N, ctx.iq40);
			novsa_cell_t adj = cell; adj.cfo_hz = cfo_trk;
			nokelvin_obs_t obs;
			const int rc = nokelvin_lte_obs_40m(ctx.ws, ctx.iq40, NK_UNPACK_N, &adj, lead_40m, anchored, &obs);
			const float dms = (float)((double)(sdr_cycles64() - d0) / 240000.0);
			if (dms > dsp_max) dsp_max = dms;
			dsp_sum += (double)dms;
			if (rc == 0) {
				if (!anchored) { t0_ref = t0; sym0_ref = obs.sym0_pos_40m; anchored = true; t_prev = (uint64_t)((int64_t)t0 + llround(obs.sym0_pos_40m * 6.0)); }
				const double dt_cyc = (double)((int64_t)(t0 - t0_ref)) + 6.0 * (obs.sym0_pos_40m - sym0_ref);
				const double y_ppb = nokelvin_y_rf_ppb(f_khz, ppb, lo_res, (double)obs.cfo_hz);
				ctx.ws->y_rf_ppb[k] = (float)y_ppb;
				ctx.ws->x_time_s[k] = (float)((dt_cyc - (double)k * (double)NK_SLOT_FR * 2400000.0) / 240000000.0);
				ctx.ws->rf_valid[k] = 1U;
				sinr_sum += (double)obs.rs_sinr_db; n_ok++;
				cfo_trk = 0.5f * cfo_trk + 0.5f * obs.cfo_hz;
				y_trk = 0.7 * y_trk + 0.3 * (y_ppb * 1.0e-9);
			}
		}
		float tc = NAN;
		if (tsens && temperature_sensor_get_celsius(tsens, &tc) == ESP_OK && isfinite(tc)) {
			ctx.ws->t_die_c[k] = tc; ctx.ws->ts_valid[k] = 1U;
		}
	}
	ctx.heater_mode = -1;
	for (int w = 0; w < 40 && !ctx.heater_done; w++) vTaskDelay(pdMS_TO_TICKS(5));
	if (tsens) { (void)temperature_sensor_disable(tsens); (void)temperature_sensor_uninstall(tsens); }
	nokelvin_res_t res;
	memset(&res, 0, sizeof(res));
	res.carrier_khz = f_khz; res.pci = cell.pci; res.nprb = cell.nprb;
	res.ports = cell.ports; res.tdd = cell.tdd; res.gain = gain;
	res.corr_ppb = ppb; res.lo_res_hz = lo_res;
	res.mean_sinr_db = (n_ok > 0) ? (float)(sinr_sum / (double)n_ok) : NAN;
	res.dsp_ms_avg = (n_ok > 0) ? (float)(dsp_sum / (double)n_ok) : NAN;
	res.dsp_ms_max = dsp_max;
	bool json_ok = false;
	if (nokelvin_analyze(ctx.ws, NOKELVIN_DT_S, &res) == 0 &&
	    nokelvin_format_json(ctx.ws, &res, ctx.json, (int)NK_JSON_SZ) >= 0) {
		sdr_console_printf("NOKELVIN_JSON=%s\n", ctx.json);
		json_ok = true;
	}
	sdr_console_printf("[NOKELVIN] DONE\n");
#if defined(SDR_BOARD_WATCHER) && SDR_BOARD_WATCHER
	char sum[256];
	(void)snprintf(sum, sizeof(sum),
		       "{\"app\":\"nokelvin_fw\",\"v\":\"" NOKELVIN_VERSION "\",\"seq\":%lu,\"ok\":%s,\"f_khz\":%lu,\"n_ok\":%d,\"reason\":\"done\"}",
		       (unsigned long)trial.seq, json_ok ? "true" : "false", (unsigned long)f_khz, n_ok);
	watcher_trial_finish(&trial, "nokelvin_fw", "nokelvin", json_ok ? ctx.json : NULL, sum);
#else
	(void)json_ok;
#endif
	free(ctx.ws); free(ctx.words); free(ctx.iq40); free(ctx.json);
}
