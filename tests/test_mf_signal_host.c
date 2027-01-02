/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "mf_signal.h"

static void test_route_b_deadzone_monotonic_and_invalid(void)
{
    mf_route_b_filter_t flt;
    mf_guide_snapshot_t s;
    mf_signal_reset(&flt);

    /* Invalid sentinel 0x7FFFFFFF or dir_raw 0/4 hides arrows */
    mf_signal_eval_route_b(&flt, 2u, 0u, 0x7FFFFFFF, 100, 10u, &s);
    assert(s.valid == 0u && s.dir == MF_GUIDE_DIR_NONE);
    mf_signal_eval_route_b(&flt, 4u, 0u, 200, 100, 20u, &s);
    assert(s.valid == 0u && s.dir == MF_GUIDE_DIR_NONE);
    mf_signal_eval_route_b(&flt, 0u, 0u, 200, 100, 30u, &s);
    assert(s.valid == 0u && s.dir == MF_GUIDE_DIR_NONE);

    /* Monotonic compression from far (9x thresh) -> near (1.2x thresh) -> IN_FOCUS */
    uint8_t prev = 255u;
    int32_t steps[4] = { 900, 500, 250, 120 };
    for (int i = 0; i < 4; ++i) {
        for (int k = 0; k < 3; ++k) {
            mf_signal_eval_route_b(&flt, 2u, 0u, steps[i], 100,
                                   (uint32_t)(100 + i * 40 + k * 10), &s);
        }
        assert(s.valid == 1u && s.source_mode == 1u && s.dir == MF_GUIDE_DIR_NEAR);
        assert(s.spread_q8 >= 24u && s.spread_q8 <= prev);
        prev = s.spread_q8;
    }

    /* Stock IN_FOCUS forces spread_q8 == 0 */
    mf_signal_eval_route_b(&flt, 1u, 1u, 40, 100, 400u, &s);
    assert(s.valid == 1u && s.source_mode == 1u && s.dir == MF_GUIDE_DIR_IN_FOCUS);
    assert(s.spread_q8 == 0u);
}

static void test_route_b_median_rejects_single_spike(void)
{
    mf_route_b_filter_t flt;
    mf_guide_snapshot_t s1, s2;
    mf_signal_reset(&flt);

    for (int k = 0; k < 3; ++k) {
        mf_signal_eval_route_b(&flt, 3u, 0u, -200, 100, (uint32_t)(k * 20), &s1);
    }
    mf_signal_eval_route_b(&flt, 3u, 0u, -4000, 100, 80u, &s2);
    assert(s2.valid == 1u && s2.dir == MF_GUIDE_DIR_FAR);
    assert(s2.spread_q8 == s1.spread_q8);
}

static void test_route_a_fallback_and_low_peak_default(void)
{
    mf_guide_snapshot_t s;
    /* Low peak (< 64) keeps default moderate spread 160 */
    mf_signal_eval_route_a(2u, 0u, 10u, 10u, 50u, &s);
    assert(s.valid == 1u && s.source_mode == 2u && s.dir == MF_GUIDE_DIR_NEAR);
    assert(s.spread_q8 == 160u);

    /* Normal smooth/peak ratio */
    mf_signal_eval_route_a(3u, 0u, 500u, 1000u, 100u, &s);
    assert(s.valid == 1u && s.dir == MF_GUIDE_DIR_FAR);
    assert(s.spread_q8 >= 120u && s.spread_q8 <= 135u);

    /* IN_FOCUS forces 0 */
    mf_signal_eval_route_a(1u, 1u, 900u, 1000u, 150u, &s);
    assert(s.valid == 1u && s.dir == MF_GUIDE_DIR_IN_FOCUS && s.spread_q8 == 0u);

    /* Invalid dir hides EVEN when stale AF-S in_focus byte == 1 */
    mf_signal_eval_route_a(0u, 0u, 500u, 1000u, 180u, &s);
    assert(s.valid == 0u && s.dir == MF_GUIDE_DIR_NONE);
    mf_signal_eval_route_a(0u, 1u, 500u, 1000u, 210u, &s);
    assert(s.valid == 0u && s.dir == MF_GUIDE_DIR_NONE);
    mf_signal_eval_route_a(4u, 1u, 500u, 1000u, 220u, &s);
    assert(s.valid == 0u && s.dir == MF_GUIDE_DIR_NONE);

    /* Route B also rejects stale AF-S in_focus=1 on NONE/BLINK and does not force green on POS */
    mf_route_b_filter_t flt;
    mf_signal_reset(&flt);
    mf_signal_eval_route_b(&flt, 0u, 1u, 500, 100, 230u, &s);
    assert(s.valid == 0u && s.dir == MF_GUIDE_DIR_NONE);
    mf_signal_eval_route_b(&flt, 4u, 1u, 500, 100, 240u, &s);
    assert(s.valid == 0u && s.dir == MF_GUIDE_DIR_NONE);
    mf_signal_eval_route_b(&flt, 2u, 1u, 500, 100, 250u, &s);
    assert(s.valid == 1u && s.dir == MF_GUIDE_DIR_NEAR && s.spread_q8 >= 24u);
}

int main(void)
{
    test_route_b_deadzone_monotonic_and_invalid();
    test_route_b_median_rejects_single_spike();
    test_route_a_fallback_and_low_peak_default();
    printf("PASS: test_mf_signal_host\n");
    return 0;
}
