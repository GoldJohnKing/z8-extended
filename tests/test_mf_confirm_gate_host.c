/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "mf_confirm_abi.h"

static void test_disabled_and_cpu_lens_passthrough(void)
{
    mf_confirm_gate_t g;
    memset(&g, 0, sizeof(g));

    /* Disabled: always returns orig_ret with zero latch/accept */
    assert(mf_confirm_admit_step(&g, 0u, 0u, 0u, 1u, 100u) == 0u);
    assert(g.qualify_state == 0u && g.gate_accept == 0u);
    assert(mf_confirm_thresh_should_allow(&g, 0u, 0u) == 0u);

    g.enabled = 1u;
    /* CPU lens (lens_type != 0) or AF mode (mf_mode != 0) must pass through */
    assert(mf_confirm_admit_step(&g, 1u, 0u, 2u, 1u, 110u) == 1u);
    assert(mf_confirm_admit_step(&g, 0u, 1u, 0u, 1u, 120u) == 0u);
    assert(mf_confirm_admit_step(&g, 0u, 0u, 1u, 1u, 130u) == 0u);
    assert(g.qualify_state == 0u && g.gate_accept == 0u);

    assert(mf_confirm_thresh_should_allow(&g, 2u, 0u) == 0u);
    assert(mf_confirm_thresh_should_allow(&g, 0u, 1u) == 0u);
    assert(mf_confirm_thresh_should_allow(&g, 0u, 0u) == 1u);
    assert(g.threshold_accept == 1u);
}

static void test_qualify_state_hysteresis_and_gap_bridging(void)
{
    mf_confirm_gate_t g;
    memset(&g, 0, sizeof(g));
    g.enabled = 1u;

    /* 1st candidate arms latch (0x20) and returns orig 0; 2nd returns 1 */
    assert(mf_confirm_admit_step(&g, 0u, 0u, 0u, 2u, 200u) == 0u);
    assert(g.qualify_state == 0x20u);
    assert(g.gate_accept == 0u);

    assert(mf_confirm_admit_step(&g, 0u, 0u, 0u, 2u, 216u) == 1u);
    assert(g.qualify_state == 0x20u);
    assert(g.gate_accept == 1u);

    /* Bridge 3 short publication gaps, then unlatch on 4th gap */
    assert(mf_confirm_admit_step(&g, 0u, 0u, 1u, 0u, 232u) == 1u);
    assert((g.qualify_state & 0x20u) != 0u);
    assert(mf_confirm_admit_step(&g, 0u, 0u, 1u, 0u, 248u) == 1u);
    assert((g.qualify_state & 0x20u) != 0u);
    assert(mf_confirm_admit_step(&g, 0u, 0u, 1u, 0u, 264u) == 1u);
    assert((g.qualify_state & 0x20u) == 0u);
    assert(mf_confirm_admit_step(&g, 0u, 0u, 1u, 0u, 280u) == 0u);

    /* Re-arming after unlatch works cleanly */
    assert(mf_confirm_admit_step(&g, 0u, 0u, 0u, 3u, 300u) == 0u);
    assert(mf_confirm_admit_step(&g, 0u, 0u, 0u, 3u, 316u) == 1u);
}

static void test_trap_focus_export_150ms_debounce(void)
{
    mf_confirm_gate_t g;
    memset(&g, 0, sizeof(g));
    g.enabled = 1u;

    mf_confirm_update_trap_state(&g, 1u, 1u, 1000u);
    assert(g.trap_state == MF_TRAP_CONFIRMED);

    /* Transient defocus < 150 ms stays CONFIRMED */
    mf_confirm_update_trap_state(&g, 0u, 2u, 1100u);
    assert(g.trap_state == MF_TRAP_CONFIRMED);
    mf_confirm_update_trap_state(&g, 0u, 2u, 1249u);
    assert(g.trap_state == MF_TRAP_CONFIRMED);

    /* Sustained defocus >= 150 ms transitions to DEFOCUSED */
    mf_confirm_update_trap_state(&g, 0u, 2u, 1250u);
    assert(g.trap_state == MF_TRAP_DEFOCUSED);

    /* Unknown / invalid dir transitions immediately to UNKNOWN */
    mf_confirm_update_trap_state(&g, 0u, 0u, 1300u);
    assert(g.trap_state == MF_TRAP_UNKNOWN);

    /* Global apply + export sanity */
    uint8_t cfg[5] = { 1u, 1u, 0u, 1u, 0u };
    mf_confirm_apply(cfg);
    assert(mf_confirm_get_cfg(MF_CFG_MASTER) == 1u);
    assert(mf_confirm_get_cfg(MF_CFG_GUIDE) == 1u);
    assert(mf_confirm_get_cfg(MF_CFG_SHARP) == 0u);
    assert(mf_confirm_get_cfg(MF_CFG_RING_DIR) == 1u);
    uint32_t age = 999u;
    assert(z8_mf_confirm_get_state(&age) == MF_TRAP_UNKNOWN);
    uint8_t off[5] = { 0u, 0u, 0u, 0u, 0u };
    mf_confirm_apply(off);
    assert(mf_confirm_get_cfg(MF_CFG_MASTER) == 0u);
}

int main(void)
{
    test_disabled_and_cpu_lens_passthrough();
    test_qualify_state_hysteresis_and_gap_bridging();
    test_trap_focus_export_150ms_debounce();
    printf("PASS: test_mf_confirm_gate_host\n");
    return 0;
}
