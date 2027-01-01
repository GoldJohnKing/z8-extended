/* SPDX-License-Identifier: GPL-3.0-only
 * Unified Focus Guide signal snapshot ABI for Route B (signed PDAF defocus)
 * and Route A (luma gradient proxy fallback).
 */
#ifndef Z8_MF_SIGNAL_H
#define Z8_MF_SIGNAL_H

#include <stdint.h>

typedef enum {
    MF_GUIDE_DIR_NONE     = 0,
    MF_GUIDE_DIR_IN_FOCUS = 1,
    MF_GUIDE_DIR_NEAR     = 2,
    MF_GUIDE_DIR_FAR      = 3
} mf_guide_dir_t;

typedef struct {
    mf_guide_dir_t dir;
    uint8_t        spread_q8;
    uint8_t        source_mode; /* 1 = Route B (PDAF), 2 = Route A (Luma proxy) */
    uint8_t        valid;
    uint32_t       timestamp_ms;
} mf_guide_snapshot_t;

typedef struct {
    int32_t ring[5];
    uint8_t count;
    uint8_t idx;
    uint8_t last_valid;
} mf_route_b_filter_t;

void mf_signal_reset(mf_route_b_filter_t *flt);
void mf_signal_eval_route_b(mf_route_b_filter_t *flt, uint32_t dir_raw,
                            uint8_t in_focus, int32_t defocus_signed,
                            int32_t thresh, uint32_t now_ms,
                            mf_guide_snapshot_t *out);
void mf_signal_eval_route_a(uint32_t dir_raw, uint8_t in_focus,
                            uint32_t smooth, uint32_t peak,
                            uint32_t now_ms, mf_guide_snapshot_t *out);

#endif /* Z8_MF_SIGNAL_H */
