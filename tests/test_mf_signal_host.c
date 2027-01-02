/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "mf_signal.h"
#include "mf_confirm_abi.h"

static void test_route_b_deadzone_monotonic_and_invalid(void)
{
    mf_route_b_filter_t flt;
    mf_guide_snapshot_t s;
    mf_signal_reset(&flt);

    /* Invalid sentinel 0x7FFFFFFF or dir_raw 0/4 hides arrows before any valid lock */
    mf_signal_eval_route_b(&flt, 2u, 0u, Z8_MF_DEFOCUS_INVALID, 8192, 10u, &s);
    assert(s.valid == 0u && s.dir == MF_GUIDE_DIR_NONE);
    mf_signal_eval_route_b(&flt, 4u, 0u, 16000, 8192, 20u, &s);
    assert(s.valid == 0u && s.dir == MF_GUIDE_DIR_NONE);
    mf_signal_eval_route_b(&flt, 0u, 0u, 16000, 8192, 30u, &s);
    assert(s.valid == 0u && s.dir == MF_GUIDE_DIR_NONE);

    /* Monotonic compression from far (9x thresh) -> near (1.2x thresh) -> IN_FOCUS
     * using realistic Q8-um thresholds (8192 = 32 um). */
    uint8_t prev = 255u;
    int32_t th = 8192;
    int32_t steps[4] = { 9 * th, 5 * th, 2 * th, (th * 6) / 5 };
    uint32_t t = 100u;
    for (int i = 0; i < 4; ++i) {
        for (int k = 0; k < 12; ++k) {
            t += 33u;
            mf_signal_eval_route_b(&flt, 2u, 0u, steps[i], th, t, &s);
        }
        assert(s.valid == 1u && s.source_mode == 1u && s.dir == MF_GUIDE_DIR_NEAR);
        assert(s.spread_q8 >= 24u && s.spread_q8 <= prev);
        prev = s.spread_q8;
    }

    /* Stock IN_FOCUS forces spread_q8 == 0 immediately */
    t += 33u;
    mf_signal_eval_route_b(&flt, 1u, 1u, 2000, th, t, &s);
    assert(s.valid == 1u && s.source_mode == 1u && s.dir == MF_GUIDE_DIR_IN_FOCUS);
    assert(s.spread_q8 == 0u);
}

static void test_route_b_median_rejects_single_spike_and_same_seq_is_noop(void)
{
    mf_route_b_filter_t flt;
    mf_guide_snapshot_t s1, s2, s3;
    mf_signal_reset(&flt);

    int32_t th = 8192;
    uint32_t seq = 1u;
    for (int k = 0; k < 6; ++k) {
        mf_signal_eval_route_b_sync(&flt, seq++, 3u, 0u, -2 * th, th,
                                    (uint32_t)(100 + k * 33), (uint32_t)(100 + k * 33), &s1);
    }
    assert(s1.valid == 1u && s1.dir == MF_GUIDE_DIR_FAR);

    /* Duplicate cycle_seq polls (e.g. during 8 ms focus-box moves) must NOT advance filter */
    mf_signal_eval_route_b_sync(&flt, seq - 1u, 3u, 0u, -20 * th, th,
                                265u, 273u, &s2);
    assert(s2.valid == 1u && s2.dir == s1.dir && s2.spread_q8 == s1.spread_q8);

    /* Single massive raw spike on a new cycle_seq is rejected by 3-point signed median */
    mf_signal_eval_route_b_sync(&flt, seq++, 3u, 0u, -100 * th, th,
                                298u, 298u, &s3);
    assert(s3.valid == 1u && s3.dir == MF_GUIDE_DIR_FAR);
    assert(s3.spread_q8 == s1.spread_q8);
}

static void test_route_b_dropout_hold_and_staleness_reset(void)
{
    mf_route_b_filter_t flt;
    mf_guide_snapshot_t s;
    mf_signal_reset(&flt);

    int32_t th = 8192;
    mf_signal_eval_route_b_sync(&flt, 1u, 2u, 0u, 3 * th, th, 1000u, 1000u, &s);
    assert(s.valid == 1u && s.dir == MF_GUIDE_DIR_NEAR);
    uint8_t held_spread = s.spread_q8;

    /* Brief dropout (status > 1 -> dir_raw == 0) within 150 ms holds previous valid state */
    mf_signal_eval_route_b_sync(&flt, 2u, 0u, 0u, Z8_MF_DEFOCUS_INVALID, th, 1033u, 1033u, &s);
    assert(s.valid == 1u && s.dir == MF_GUIDE_DIR_NEAR && s.spread_q8 == held_spread);

    mf_signal_eval_route_b_sync(&flt, 3u, 0u, 0u, Z8_MF_DEFOCUS_INVALID, th, 1140u, 1140u, &s);
    assert(s.valid == 1u && s.dir == MF_GUIDE_DIR_NEAR && s.spread_q8 == held_spread);

    /* Beyond 150 ms continuous dropout transitions cleanly to NONE (gray) */
    mf_signal_eval_route_b_sync(&flt, 4u, 0u, 0u, Z8_MF_DEFOCUS_INVALID, th, 1160u, 1160u, &s);
    assert(s.valid == 0u && s.dir == MF_GUIDE_DIR_NONE && s.spread_q8 == 230u);

    /* Re-acquire and verify 350 ms staleness guard when PDAF stops firing */
    mf_signal_eval_route_b_sync(&flt, 5u, 2u, 0u, 3 * th, th, 2000u, 2000u, &s);
    assert(s.valid == 1u && s.dir == MF_GUIDE_DIR_NEAR);
    mf_signal_eval_route_b_sync(&flt, 5u, 2u, 0u, 3 * th, th, 2000u, 2400u, &s);
    assert(s.valid == 0u && s.dir == MF_GUIDE_DIR_NONE && s.spread_q8 == 230u);
}

static void test_route_b_schmitt_hysteresis_and_one_euro_large_defocus(void)
{
    mf_route_b_filter_t flt;
    mf_guide_snapshot_t s;
    mf_signal_reset(&flt);

    int32_t th = 10000;
    uint32_t seq = 1u;
    uint32_t t = 500u;

    /* Lock IN_FOCUS */
    mf_signal_eval_route_b_sync(&flt, seq++, 1u, 1u, 2000, th, t, t, &s);
    assert(s.valid == 1u && s.dir == MF_GUIDE_DIR_IN_FOCUS && s.spread_q8 == 0u);

    /* Mild boundary chatter (1.15x thresh) stays green for < 100 ms */
    t += 33u;
    mf_signal_eval_route_b_sync(&flt, seq++, 2u, 0u, 11500, th, t, t, &s);
    assert(s.dir == MF_GUIDE_DIR_IN_FOCUS);
    t += 33u;
    mf_signal_eval_route_b_sync(&flt, seq++, 2u, 0u, 11500, th, t, t, &s);
    assert(s.dir == MF_GUIDE_DIR_IN_FOCUS);

    /* Sustained >= 100 ms exits cleanly to NEAR */
    t += 70u;
    mf_signal_eval_route_b_sync(&flt, seq++, 2u, 0u, 11500, th, t, t, &s);
    assert(s.dir == MF_GUIDE_DIR_NEAR && s.spread_q8 >= 24u);

    /* Re-enter IN_FOCUS, then fast pull (> 2.0x raw for 2 cycles) escapes immediately (< 100 ms) */
    t += 33u;
    mf_signal_eval_route_b_sync(&flt, seq++, 1u, 1u, 1000, th, t, t, &s);
    assert(s.dir == MF_GUIDE_DIR_IN_FOCUS);
    t += 20u;
    mf_signal_eval_route_b_sync(&flt, seq++, 3u, 0u, -25000, th, t, t, &s);
    t += 20u;
    mf_signal_eval_route_b_sync(&flt, seq++, 3u, 0u, -25000, th, t, t, &s);
    assert(s.dir == MF_GUIDE_DIR_FAR);

    /* Near-focus cross-zero flip (< 3x thresh) requires 2 consecutive cycles */
    t += 33u;
    mf_signal_eval_route_b_sync(&flt, seq++, 2u, 0u, 15000, th, t, t, &s);
    assert(s.dir == MF_GUIDE_DIR_FAR); /* 1st cycle ignored */
    t += 33u;
    mf_signal_eval_route_b_sync(&flt, seq++, 2u, 0u, 15000, th, t, t, &s);
    assert(s.dir == MF_GUIDE_DIR_NEAR); /* 2nd cycle confirms flip */

    /* Huge +-2,000,000 Q8-um defocus does not overflow int64_t One-Euro intermediates */
    t += 33u;
    mf_signal_eval_route_b_sync(&flt, seq++, 3u, 0u, -2000000, th, t, t, &s);
    assert(s.valid == 1u && s.dir == MF_GUIDE_DIR_FAR); /* >= 3x flips immediately */
    t += 33u;
    mf_signal_eval_route_b_sync(&flt, seq++, 2u, 0u, 2000000, th, t, t, &s);
    assert(s.valid == 1u && s.dir == MF_GUIDE_DIR_NEAR);
}

static void test_route_a_fallback_and_low_peak_default(void)
{
    mf_guide_snapshot_t s;
    mf_signal_eval_route_a(2u, 0u, 10u, 10u, 50u, &s);
    assert(s.valid == 1u && s.source_mode == 2u && s.dir == MF_GUIDE_DIR_NEAR);
    assert(s.spread_q8 == 160u);

    mf_signal_eval_route_a(3u, 0u, 500u, 1000u, 100u, &s);
    assert(s.valid == 1u && s.dir == MF_GUIDE_DIR_FAR);
    assert(s.spread_q8 >= 120u && s.spread_q8 <= 135u);

    mf_signal_eval_route_a(1u, 1u, 900u, 1000u, 150u, &s);
    assert(s.valid == 1u && s.dir == MF_GUIDE_DIR_IN_FOCUS && s.spread_q8 == 0u);

    /* Invalid dir hides EVEN when stale AF-S in_focus byte == 1 */
    mf_signal_eval_route_a(0u, 0u, 500u, 1000u, 180u, &s);
    assert(s.valid == 0u && s.dir == MF_GUIDE_DIR_NONE);
    mf_signal_eval_route_a(0u, 1u, 500u, 1000u, 210u, &s);
    assert(s.valid == 0u && s.dir == MF_GUIDE_DIR_NONE);
    mf_signal_eval_route_a(4u, 1u, 500u, 1000u, 220u, &s);
    assert(s.valid == 0u && s.dir == MF_GUIDE_DIR_NONE);

    mf_route_b_filter_t flt;
    mf_signal_reset(&flt);
    mf_signal_eval_route_b(&flt, 0u, 1u, 16000, 8192, 230u, &s);
    assert(s.valid == 0u && s.dir == MF_GUIDE_DIR_NONE);
    mf_signal_eval_route_b(&flt, 4u, 1u, 16000, 8192, 240u, &s);
    assert(s.valid == 0u && s.dir == MF_GUIDE_DIR_NONE);
    mf_signal_eval_route_b(&flt, 2u, 1u, 16000, 8192, 250u, &s);
    assert(s.valid == 1u && s.dir == MF_GUIDE_DIR_NEAR && s.spread_q8 >= 24u);
}

static void test_in_focus_with_invalid_defocus_sentinel_and_symmetric_rounding(void)
{
    mf_route_b_filter_t flt;
    mf_guide_snapshot_t s;
    mf_signal_reset(&flt);

    /* IN_FOCUS (dir_raw == 1) carrying 0x7FFFFFFF MUST stay green IN_FOCUS > 200 ms */
    uint32_t seq = 1u;
    for (uint32_t t = 100u; t <= 400u; t += 33u) {
        mf_signal_eval_route_b_sync(&flt, seq++, 1u, 1u, Z8_MF_DEFOCUS_INVALID, 8192, t, t, &s);
        assert(s.valid == 1u && s.dir == MF_GUIDE_DIR_IN_FOCUS && s.spread_q8 == 0u);
    }

    /* Symmetric One-Euro rounding: step +20000 -> 0 and -20000 -> 0 must converge identically */
    mf_route_b_filter_t fp, fn;
    mf_signal_reset(&fp);
    mf_signal_reset(&fn);
    uint32_t sp = 1u, sn = 1u;
    mf_signal_eval_route_b_sync(&fp, sp++, 2u, 0u,  20000, 8192, 100u, 100u, &s);
    mf_signal_eval_route_b_sync(&fn, sn++, 3u, 0u, -20000, 8192, 100u, 100u, &s);
    for (uint32_t k = 1u; k <= 80u; ++k) {
        uint32_t t = 100u + k * 33u;
        mf_signal_eval_route_b_sync(&fp, sp++, 2u, 0u,  12000, 8192, t, t, &s);
        mf_signal_eval_route_b_sync(&fn, sn++, 3u, 0u, -12000, 8192, t, t, &s);
    }
    assert(fp.x_hat == -fn.x_hat);
    assert(fp.d_hat == -fn.d_hat);
    assert(fp.x_hat >= 11995 && fp.x_hat <= 12005);
    assert(fp.d_hat >= -100 && fp.d_hat <= 100);
}

int main(void)
{
    test_route_b_deadzone_monotonic_and_invalid();
    test_route_b_median_rejects_single_spike_and_same_seq_is_noop();
    test_route_b_dropout_hold_and_staleness_reset();
    test_route_b_schmitt_hysteresis_and_one_euro_large_defocus();
    test_in_focus_with_invalid_defocus_sentinel_and_symmetric_rounding();
    test_route_a_fallback_and_low_peak_default();
    printf("PASS: test_mf_signal_host\n");
    return 0;
}
