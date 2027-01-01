/* SPDX-License-Identifier: GPL-3.0-only
 * Portable Y-luma gradient sharpness meter (<= 24x24 samples, 64 ms cadence).
 */
#ifndef Z8_MF_METER_H
#define Z8_MF_METER_H

#include <stdint.h>

#define MF_METER_MAX_GRID       24u
#define MF_METER_MAX_SAMPLES    (MF_METER_MAX_GRID * MF_METER_MAX_GRID)
#define MF_METER_CADENCE_MS     64u
#define MF_METER_STALE_MS       300u

typedef struct {
    uint32_t score;
    uint32_t smooth;
    uint32_t peak;
    uint32_t last_sample_ms;
    uint32_t last_valid_ms;
    uint16_t last_cx;
    uint16_t last_cy;
    uint8_t  valid;
    uint16_t fill_q8;
} mf_meter_state_t;

void     mf_meter_reset(mf_meter_state_t *m);
uint32_t mf_meter_measure_roi(const uint8_t *y_plane, uint16_t w, uint16_t h,
                              uint16_t stride, uint16_t roi_x, uint16_t roi_y,
                              uint16_t roi_w, uint16_t roi_h,
                              uint32_t *out_samples);
int      mf_meter_step(mf_meter_state_t *m, const uint8_t *y_plane, uint16_t w,
                       uint16_t h, uint16_t stride, uint16_t roi_x,
                       uint16_t roi_y, uint16_t roi_w, uint16_t roi_h,
                       uint32_t now_ms);

#endif /* Z8_MF_METER_H */
