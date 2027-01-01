/* SPDX-License-Identifier: GPL-3.0-only
 * Portable Y-luma gradient sharpness meter inspired by z7ii-extensions/meter.c.
 * Strictly scalar C11, <= 576 samples per frame, 64 ms cadence.
 */
#include "mf_meter.h"

void mf_meter_reset(mf_meter_state_t *m)
{
    if (!m) return;
    m->score = 0u;
    m->smooth = 0u;
    m->peak = 0u;
    m->last_sample_ms = 0u;
    m->last_valid_ms = 0u;
    m->last_cx = 0u;
    m->last_cy = 0u;
    m->valid = 0u;
    m->fill_q8 = 0u;
}

uint32_t mf_meter_measure_roi(const uint8_t *y_plane, uint16_t w, uint16_t h,
                              uint16_t stride, uint16_t roi_x, uint16_t roi_y,
                              uint16_t roi_w, uint16_t roi_h,
                              uint32_t *out_samples)
{
    if (out_samples) *out_samples = 0u;
    if (!y_plane || w < 3u || h < 3u || stride < w || roi_w == 0u || roi_h == 0u) {
        return 0u;
    }

    uint32_t x0 = roi_x < 1u ? 1u : (uint32_t)roi_x;
    uint32_t y0 = roi_y < 1u ? 1u : (uint32_t)roi_y;
    uint32_t x1 = (uint32_t)roi_x + (uint32_t)roi_w;
    uint32_t y1 = (uint32_t)roi_y + (uint32_t)roi_h;
    if (x1 > (uint32_t)w - 1u) x1 = (uint32_t)w - 1u;
    if (y1 > (uint32_t)h - 1u) y1 = (uint32_t)h - 1u;
    if (x0 >= x1 || y0 >= y1) return 0u;

    uint32_t span_x = x1 - x0;
    uint32_t span_y = y1 - y0;
    uint32_t step_x = (span_x + MF_METER_MAX_GRID - 1u) / MF_METER_MAX_GRID;
    uint32_t step_y = (span_y + MF_METER_MAX_GRID - 1u) / MF_METER_MAX_GRID;
    if (step_x == 0u) step_x = 1u;
    if (step_y == 0u) step_y = 1u;

    uint64_t sum = 0u;
    uint32_t count = 0u;
    for (uint32_t y = y0; y < y1 && count < MF_METER_MAX_SAMPLES; y += step_y) {
        const uint8_t *row_u = y_plane + (y - 1u) * (uint32_t)stride;
        const uint8_t *row_m = y_plane + y * (uint32_t)stride;
        const uint8_t *row_d = y_plane + (y + 1u) * (uint32_t)stride;
        uint32_t row_pts = 0u;
        for (uint32_t x = x0; x < x1 && row_pts < MF_METER_MAX_GRID && count < MF_METER_MAX_SAMPLES; x += step_x) {
            int32_t gx = (int32_t)row_m[x + 1u] - (int32_t)row_m[x - 1u];
            int32_t gy = (int32_t)row_d[x] - (int32_t)row_u[x];
            if (gx < 0) gx = -gx;
            if (gy < 0) gy = -gy;
            sum += (uint64_t)((uint32_t)(gx * gx) + (uint32_t)(gy * gy));
            ++count;
            ++row_pts;
        }
    }

    if (out_samples) *out_samples = count;
    if (count == 0u) return 0u;
    uint64_t scaled = sum * 8u + (uint64_t)(count >> 1);
    return (uint32_t)(scaled / (uint64_t)count);
}

int mf_meter_step(mf_meter_state_t *m, const uint8_t *y_plane, uint16_t w,
                  uint16_t h, uint16_t stride, uint16_t roi_x,
                  uint16_t roi_y, uint16_t roi_w, uint16_t roi_h,
                  uint32_t now_ms)
{
    if (!m) return 0;
    if (m->valid && (uint32_t)(now_ms - m->last_sample_ms) < MF_METER_CADENCE_MS) {
        return 0;
    }

    uint32_t samples = 0u;
    uint32_t score = mf_meter_measure_roi(y_plane, w, h, stride,
                                          roi_x, roi_y, roi_w, roi_h, &samples);
    if (samples == 0u) {
        if (m->valid && (uint32_t)(now_ms - m->last_valid_ms) > MF_METER_STALE_MS) {
            mf_meter_reset(m);
        }
        return 0;
    }

    uint16_t cx = (uint16_t)(roi_x + (roi_w >> 1));
    uint16_t cy = (uint16_t)(roi_y + (roi_h >> 1));
    int32_t dx = (int32_t)cx - (int32_t)m->last_cx;
    int32_t dy = (int32_t)cy - (int32_t)m->last_cy;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;

    int need_reset = (!m->valid) ||
                     ((uint32_t)(now_ms - m->last_valid_ms) > MF_METER_STALE_MS) ||
                     (dx > 4 || dy > 4);

    m->score = score;
    if (need_reset) {
        m->smooth = score;
        m->peak = score;
    } else {
        m->smooth = (m->smooth + score + 1u) >> 1;
        if (m->smooth > m->peak) m->peak = m->smooth;
    }

    m->last_sample_ms = now_ms;
    m->last_valid_ms = now_ms;
    m->last_cx = cx;
    m->last_cy = cy;
    m->valid = 1u;
    if (m->peak == 0u) {
        m->fill_q8 = 0u;
    } else {
        uint64_t f = ((uint64_t)m->smooth * 255u) / (uint64_t)m->peak;
        if (f > 255u) f = 255u;
        m->fill_q8 = (uint16_t)f;
    }
    return 1;
}
