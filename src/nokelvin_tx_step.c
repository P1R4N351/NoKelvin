/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* NoKelvin v1.1.0: PA burst die-temp -> crystal ppb transfer estimator (0 B .data/.bss). */
#include "nokelvin_tx_step.h"

#include <errno.h>
#include <math.h>

int nokelvin_eval_tx_step(const softsim_gate_t *g, float pre_c, float post_c,
			  int32_t pre_ppb, int32_t post_ppb,
			  nokelvin_tx_step_t *out)
{
	const int rc = softsim_gate_require_tx(g);
	if (rc != 0) return rc;
	if (!out || !isfinite(pre_c) || !isfinite(post_c)) return -EINVAL;
	out->delta_temp_c = post_c - pre_c;
	out->delta_xtal_ppb = post_ppb - pre_ppb;
	out->ppb_per_c = (fabsf(out->delta_temp_c) > 0.1f) ?
			 ((float)out->delta_xtal_ppb / out->delta_temp_c) : 0.0f;
	return 0;
}
