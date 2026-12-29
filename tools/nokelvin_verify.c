/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* NoKelvin v1.0.0 host verifier CLI (zero synthesizer code in C). */
#include "nokelvin.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int run_from_file(const char *path)
{
	FILE *fp = fopen(path, "rb");
	if (!fp) { fprintf(stderr, "open fail: %s\n", path); return 2; }
	int32_t hdr[4] = { 0 };
	if (fread(hdr, sizeof(int32_t), 4, fp) != 4) {
		fclose(fp); return 2;
	}
	const uint32_t f_khz = (uint32_t)hdr[0];
	const int pci = hdr[1], nprb = hdr[2], ports = hdr[3];
	nokelvin_ws_t *ws = (nokelvin_ws_t *)calloc(1U, sizeof(*ws));
	if (!ws) { fclose(fp); return 3; }
	nokelvin_ws_init(ws);
	if (fread(ws->y_rf_ppb, sizeof(float), NOKELVIN_N_EPOCHS, fp) != NOKELVIN_N_EPOCHS ||
	    fread(ws->x_time_s, sizeof(float), NOKELVIN_N_EPOCHS, fp) != NOKELVIN_N_EPOCHS ||
	    fread(ws->t_die_c, sizeof(float), NOKELVIN_N_EPOCHS, fp) != NOKELVIN_N_EPOCHS ||
	    fread(ws->rf_valid, sizeof(uint8_t), NOKELVIN_N_EPOCHS, fp) != NOKELVIN_N_EPOCHS ||
	    fread(ws->ts_valid, sizeof(uint8_t), NOKELVIN_N_EPOCHS, fp) != NOKELVIN_N_EPOCHS) {
		free(ws); fclose(fp); return 2;
	}
	fclose(fp);
	nokelvin_res_t res;
	memset(&res, 0, sizeof(res));
	res.carrier_khz = f_khz; res.pci = pci; res.nprb = nprb; res.ports = ports;
	res.gain = 48; res.corr_ppb = -4000; res.mean_sinr_db = 16.0f;
	res.dsp_ms_avg = 8.5f; res.dsp_ms_max = 9.8f;
	const int rc = nokelvin_analyze(ws, NOKELVIN_DT_S, &res);
	if (rc != 0) {
		free(ws);
		printf("{\"ok\":false,\"rc\":%d}\n", rc);
		return 0;
	}
	char buf[16384];
	if (nokelvin_format_json(ws, &res, buf, (int)sizeof(buf)) < 0) {
		free(ws); fprintf(stderr, "json overflow\n"); return 4;
	}
	puts(buf);
	free(ws);
	return 0;
}

static int run_schedule_dump(void)
{
	for (int k = 0; k < NOKELVIN_N_EPOCHS; k++) {
		printf("%u", (unsigned)nokelvin_schedule_heater(k, NOKELVIN_TX_BYTE_A, NOKELVIN_TX_BYTE_B));
	}
	putchar('\n');
	return 0;
}

static int run_edge_guards(void)
{
	nokelvin_ws_t *ws = (nokelvin_ws_t *)calloc(1U, sizeof(*ws));
	if (!ws) return 3;
	nokelvin_res_t res;
	memset(&res, 0, sizeof(res));
	int fails = 0;
	if (nokelvin_analyze(NULL, 0.1f, &res) != -1) fails++;
	if (nokelvin_analyze(ws, 0.0f, &res) != -1) fails++;
	if (nokelvin_analyze(ws, 0.1f, &res) != -2) fails++;
	res.thermo.netd_1p0s_mk = NAN;
	res.sysid.r2_fit = INFINITY;
	res.null_snr_db = -INFINITY;
	char tiny[100];
	if (nokelvin_format_json(ws, &res, tiny, (int)sizeof(tiny)) != -1) fails++;
	char big[16384];
	if (nokelvin_format_json(ws, &res, big, (int)sizeof(big)) < 0) fails++;
	else puts(big);
	free(ws);
	return (fails == 0) ? 0 : 1;
}

int main(int argc, char **argv)
{
	if (argc == 2 && strcmp(argv[1], "--edge-guards") == 0) return run_edge_guards();
	if (argc == 2 && strcmp(argv[1], "--schedule") == 0) return run_schedule_dump();
	if (argc == 2) return run_from_file(argv[1]);
	fprintf(stderr, "usage: %s <fixture.bin|--edge-guards|--schedule>\n", argv[0]);
	return 2;
}
