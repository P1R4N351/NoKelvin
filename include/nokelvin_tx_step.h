/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* NoKelvin v1.1.0: opt-in SoftSIM-gated PA TX thermal step identification. */
#ifndef NOKELVIN_TX_STEP_H_
#define NOKELVIN_TX_STEP_H_

#include <stdint.h>
#include "softsim_gate.h"

typedef struct {
	float   delta_temp_c;
	int32_t delta_xtal_ppb;
	float   ppb_per_c;
} nokelvin_tx_step_t;

int nokelvin_eval_tx_step(const softsim_gate_t *g, float pre_c, float post_c,
			  int32_t pre_ppb, int32_t post_ppb,
			  nokelvin_tx_step_t *out);

#endif /* NOKELVIN_TX_STEP_H_ */
