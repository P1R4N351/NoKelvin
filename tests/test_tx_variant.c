/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Host verification for SoftSIM-gated RX/TX variant (synthetic dummy TLV only). */
#include <errno.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "softsim_gate.h"
#include "nokelvin_tx_step.h"

static const char DUMMY_TLV[] =
    "0112080910101000000010"
    "021498000000000000000001"
    "032011111111111111111111111111111111"
    "042022222222222222222222222222222222"
    "050400000000";

static int g_fails;
static void chk(bool ok, const char *msg)
{
    printf("  %-56s %s\n", msg, ok ? "ok" : "FAIL");
    if (!ok) g_fails++;
}
static bool nearf(float a, float b, float tol) { return fabsf(a - b) <= tol; }

int main(void)
{

    softsim_gate_t g = {0};
    nokelvin_tx_step_t st = {0};
    chk(nokelvin_eval_tx_step(&g, 49.0f, 53.0f, 0, -3646, &st) == -EACCES, "unarmed gate rejects step");
    chk(softsim_gate_load_hex(&g, DUMMY_TLV, sizeof(DUMMY_TLV) - 1U) == 0, "valid dummy TLV arms gate");
    chk(nokelvin_eval_tx_step(&g, 49.0f, 53.0f, 0, -3646, &st) == 0, "49->53 C step accepted");
    chk(nearf(st.delta_temp_c, 4.0f, 1e-3f) && nearf(st.ppb_per_c, -911.5f, 0.5f), "measured -911.5 ppb/C");
    softsim_gate_clear(&g);
    chk(nokelvin_eval_tx_step(&g, 49.0f, 53.0f, 0, -3646, &st) == -EACCES, "clear disarms gate");
    printf("NoKelvin_TX_VARIANT_TEST fails=%d\n", g_fails);
    return g_fails ? 1 : 0;
}
