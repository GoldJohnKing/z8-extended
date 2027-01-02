/* SPDX-License-Identifier: GPL-3.0-only
 * Contrast-normalized scale-space Y-luma sharpness meter with noise coring,
 * EMA smoothing, and independent downward-decaying peak-hold tick
 * (<= 24x24 samples, 64 ms cadence, pure scalar C11, zero FP/SIMD).
 */
#ifndef Z8_MF_METER_H
#define Z8_MF_METER_H

#include <stdint.h>

#define MF_METER_MAX_GRID       24u
#define MF_METER_MAX_SAMPLES    (MF_METER_MAX_GRID * MF_METER_MAX_GRID)
#define MF_METER_CADENCE_MS     64u
#define MF_METER_STALE_MS       300u
#define MF_METER_PEAK_HOLD_MS   2000u
#define MF_METER_PEAK_DECAY_MS  40u

typedef struct {
    uint32_t score;          /* Raw contrast-normalized sharpness S_q8 (0..255) */
    uint32_t smooth;         /* Fast EMA of score (0..255) */
    uint32_t peak;           /* Peak score mirror (= peak_q8) */
    uint32_t last_sample_ms;
    uint32_t last_valid_ms;
    uint32_t peak_hold_ms;   /* Timestamp when peak_q8 last rose */
    uint32_t peak_decay_ms;  /* Timestamp of last downward decay tick */
    uint16_t last_cx;
    uint16_t last_cy;
    uint16_t last_luma_mean; /* Mean ROI luma (0..255) for scene-change reset */
    uint16_t fill_q8;        /* Live bar fill (0..255) */
    uint16_t peak_q8;        /* Independent peak-hold tick (0..255, >= fill_q8) */
    uint8_t  valid;
    uint8_t  pad[3];
} mf_meter_state_t;

void     mf_meter_reset(mf_meter_state_t *m);
uint32_t mf_meter_measure_roi_ex(const uint8_t *y_plane, uint16_t w, uint16_t h,
                                 uint16_t stride, uint16_t roi_x, uint16_t roi_y,
                                 uint16_t roi_w, uint16_t roi_h,
                                 uint32_t *out_samples, uint16_t *out_mean_luma);
uint32_t mf_meter_measure_roi(const uint8_t *y_plane, uint16_t w, uint16_t h,
                              uint16_t stride, uint16_t roi_x, uint16_t roi_y,
                              uint16_t roi_w, uint16_t roi_h,
                              uint32_t *out_samples);
int      mf_meter_step(mf_meter_state_t *m, const uint8_t *y_plane, uint16_t w,
                       uint16_t h, uint16_t stride, uint16_t roi_x,
                       uint16_t roi_y, uint16_t roi_w, uint16_t roi_h,
                       uint32_t now_ms);

#endif /* Z8_MF_METER_H */
