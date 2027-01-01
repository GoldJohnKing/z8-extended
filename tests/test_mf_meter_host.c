/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "mf_meter.h"

static void test_meter_gradient_cap_and_cadence(void)
{
    static uint8_t flat[128 * 128];
    static uint8_t sharp[128 * 128];
    memset(flat, 120, sizeof(flat));
    for (int y = 0; y < 128; ++y) {
        for (int x = 0; x < 128; ++x) {
            /* 2-px vertical/horizontal stripes give strong x+1 vs x-1 gradient */
            sharp[y * 128 + x] = (((x >> 1) + (y >> 1)) & 1) ? 220u : 20u;
        }
    }

    uint32_t samples = 0u;
    uint32_t s_flat = mf_meter_measure_roi(flat, 128u, 128u, 128u, 8u, 8u, 112u, 112u, &samples);
    assert(s_flat == 0u && samples > 0u && samples <= 576u);

    uint32_t s_sharp = mf_meter_measure_roi(sharp, 128u, 128u, 128u, 8u, 8u, 112u, 112u, &samples);
    assert(s_sharp > 1000u && samples <= 576u);

    /* Large frame still strictly caps samples <= 576 (24x24) */
    static uint8_t big[256 * 256];
    memset(big, 80, sizeof(big));
    mf_meter_measure_roi(big, 256u, 256u, 256u, 0u, 0u, 256u, 256u, &samples);
    assert(samples <= 576u && samples >= 400u);

    mf_meter_state_t m;
    mf_meter_reset(&m);
    assert(mf_meter_step(&m, sharp, 128u, 128u, 128u, 16u, 16u, 64u, 64u, 100u) == 1);
    assert(m.valid == 1u && m.peak == m.smooth && m.fill_q8 == 255u);

    /* Throttled within 64 ms */
    assert(mf_meter_step(&m, flat, 128u, 128u, 128u, 16u, 16u, 64u, 64u, 130u) == 0);

    /* After 64 ms, smooth drops via (smooth + score + 1) / 2 */
    assert(mf_meter_step(&m, flat, 128u, 128u, 128u, 16u, 16u, 64u, 64u, 164u) == 1);
    assert(m.smooth < m.peak && m.fill_q8 > 100u && m.fill_q8 < 140u);

    /* > 300 ms stale resets peak to new score */
    assert(mf_meter_step(&m, flat, 128u, 128u, 128u, 16u, 16u, 64u, 64u, 500u) == 1);
    assert(m.peak == m.smooth && m.peak == 0u);

    /* Moving AF box center resets peak */
    assert(mf_meter_step(&m, sharp, 128u, 128u, 128u, 16u, 16u, 64u, 64u, 564u) == 1);
    uint32_t old_peak = m.peak;
    assert(old_peak > 1000u);
    assert(mf_meter_step(&m, flat, 128u, 128u, 128u, 48u, 48u, 64u, 64u, 628u) == 1);
    assert(m.peak < old_peak);
}

int main(void)
{
    test_meter_gradient_cap_and_cadence();
    printf("PASS: test_mf_meter_host\n");
    return 0;
}
