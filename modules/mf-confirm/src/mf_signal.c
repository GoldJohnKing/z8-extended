/* SPDX-License-Identifier: GPL-3.0-only
 * Pure integer Route B (signed PDAF defocus) and Route A (luma proxy)
 * Focus Guide mappers. Zero FP, zero SIMD.
 */
#include "mf_signal.h"
#include "mf_confirm_abi.h"

static uint32_t iabs32(int32_t v)
{
    if (v >= 0) return (uint32_t)v;
    return (uint32_t)(-(int64_t)v);
}

static uint32_t isqrt32(uint32_t x)
{
    uint32_t res = 0u;
    uint32_t bit = 1u << 30;
    while (bit > x) bit >>= 2;
    while (bit != 0u) {
        if (x >= res + bit) {
            x -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return res;
}

static mf_guide_dir_t decode_dir(uint32_t dir_raw, uint8_t in_focus)
{
    (void)in_focus;
    /* Stock MF writes 1..3 to 0x0A038FBEDC (0x40E11FB0..0x40E12028).
     * Reject NONE (0) and BLINK (4) first so a stale AF-S byte at 0x0A037DBED0
     * can never force a false green in-focus guide on dark/blank/defocused frames. */
    if (dir_raw == Z8_MF_RAW_NONE || dir_raw >= Z8_MF_RAW_BLINK) {
        return MF_GUIDE_DIR_NONE;
    }
    if (dir_raw == Z8_MF_RAW_IN_FOCUS) return MF_GUIDE_DIR_IN_FOCUS;
    if (dir_raw == Z8_MF_RAW_POS) return MF_GUIDE_DIR_NEAR;
    if (dir_raw == Z8_MF_RAW_NEG) return MF_GUIDE_DIR_FAR;
    return MF_GUIDE_DIR_NONE;
}

static uint32_t median3(uint32_t a, uint32_t b, uint32_t c)
{
    if (a > b) { uint32_t t = a; a = b; b = t; }
    if (b > c) { uint32_t t = b; b = c; c = t; }
    if (a > b) { uint32_t t = a; a = b; b = t; }
    return b;
}

void mf_signal_reset(mf_route_b_filter_t *flt)
{
    if (!flt) return;
    for (uint32_t i = 0u; i < 5u; ++i) flt->ring[i] = 0;
    flt->count = 0u;
    flt->idx = 0u;
    flt->last_valid = 0u;
}

void mf_signal_eval_route_b(mf_route_b_filter_t *flt, uint32_t dir_raw,
                            uint8_t in_focus, int32_t defocus_signed,
                            int32_t thresh, uint32_t now_ms,
                            mf_guide_snapshot_t *out)
{
    if (!out) return;
    out->dir = MF_GUIDE_DIR_NONE;
    out->spread_q8 = 0u;
    out->source_mode = 1u;
    out->valid = 0u;
    out->timestamp_ms = now_ms;

    mf_guide_dir_t dir = decode_dir(dir_raw, in_focus);
    if (dir == MF_GUIDE_DIR_NONE) {
        if (flt) flt->last_valid = 0u;
        return;
    }

    if (dir == MF_GUIDE_DIR_IN_FOCUS) {
        if (flt) {
            flt->ring[flt->idx] = 0;
            flt->idx = (uint8_t)((flt->idx + 1u) % 3u);
            if (flt->count < 3u) flt->count++;
            flt->last_valid = 1u;
        }
        out->dir = MF_GUIDE_DIR_IN_FOCUS;
        out->spread_q8 = 0u;
        out->valid = 1u;
        return;
    }

    if (defocus_signed == Z8_MF_DEFOCUS_INVALID) {
        if (flt) flt->last_valid = 0u;
        return;
    }

    uint32_t abs_def = iabs32(defocus_signed);
    uint32_t filt_def = abs_def;
    if (flt) {
        if (!flt->last_valid) {
            flt->ring[0] = (int32_t)abs_def;
            flt->ring[1] = (int32_t)abs_def;
            flt->ring[2] = (int32_t)abs_def;
            flt->count = 3u;
            flt->idx = 0u;
            flt->last_valid = 1u;
        } else {
            flt->ring[flt->idx] = (int32_t)abs_def;
            flt->idx = (uint8_t)((flt->idx + 1u) % 3u);
            if (flt->count < 3u) flt->count++;
            if (flt->count >= 3u) {
                filt_def = median3((uint32_t)flt->ring[0],
                                   (uint32_t)flt->ring[1],
                                   (uint32_t)flt->ring[2]);
            }
        }
    }

    uint32_t abs_th = iabs32(thresh);
    if (abs_th < 16u) abs_th = 16u;

    /* Nonlinear sqrt compression: ratio = filt_def / abs_th in Q8.
     * At ratio == 1.0 (256), spread starts near 24; at ratio >= 9.0 (2304), saturates at 255. */
    uint64_t ratio_q8 = ((uint64_t)filt_def << 8) / (uint64_t)abs_th;
    if (ratio_q8 > 4096u) ratio_q8 = 4096u;
    uint32_t root = isqrt32((uint32_t)(ratio_q8 << 8)); /* Q8 sqrt(ratio): 256 at 1x, 768 at 9x */
    uint32_t spread = 24u;
    if (root > 256u) {
        uint32_t norm = ((root - 256u) * 231u) / 512u;
        spread = 24u + norm;
    }
    if (spread < 24u) spread = 24u;
    if (spread > 255u) spread = 255u;

    out->dir = dir;
    out->spread_q8 = (uint8_t)spread;
    out->valid = 1u;
}

void mf_signal_eval_route_a(uint32_t dir_raw, uint8_t in_focus,
                            uint32_t smooth, uint32_t peak,
                            uint32_t now_ms, mf_guide_snapshot_t *out)
{
    if (!out) return;
    out->dir = MF_GUIDE_DIR_NONE;
    out->spread_q8 = 0u;
    out->source_mode = 2u;
    out->valid = 0u;
    out->timestamp_ms = now_ms;

    mf_guide_dir_t dir = decode_dir(dir_raw, in_focus);
    if (dir == MF_GUIDE_DIR_NONE) return;

    out->dir = dir;
    out->valid = 1u;
    if (dir == MF_GUIDE_DIR_IN_FOCUS) {
        out->spread_q8 = 0u;
        return;
    }

    if (peak < 64u) {
        out->spread_q8 = 160u;
        return;
    }

    uint64_t fill = ((uint64_t)smooth * 255u) / (uint64_t)peak;
    if (fill > 255u) fill = 255u;
    uint32_t sp = 255u - (uint32_t)fill;
    if (sp < 32u) sp = 32u;
    if (sp > 255u) sp = 255u;
    out->spread_q8 = (uint8_t)sp;
}
