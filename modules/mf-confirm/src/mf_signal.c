/* SPDX-License-Identifier: GPL-3.0-only
 * Pure-integer Route B (synchronous signed PDAF defocus with 3-point signed
 * median, One-Euro adaptive low-pass filter, Schmitt hysteresis, dropout hold,
 * piecewise-linear compression, and angular deadband) plus Route A helper.
 * Zero FP, zero SIMD.
 */
#include "mf_signal.h"
#include "mf_confirm_abi.h"

/* Stabilization tuning constants (pure integer, aperture-normalized):
 * - DROPOUT_HOLD_MS: hold previous valid state across brief PDAF misses (status > 1)
 * - STALE_PDAF_MS:   drop to NONE (gray) if PDAF pipeline stops firing
 * - EXIT_HOLD_MS:    Schmitt time hold between 1.0x and 1.5x thresh leaving IN_FOCUS
 * - FC_MIN_Q8:       1.5 Hz minimum One-Euro cutoff when still / fine-tuning (384 / 256)
 * - FC_MAX_Q8:       25.0 Hz maximum One-Euro cutoff during fast racks (6400 / 256)
 * - FC_DERIV_Q8:     1.0 Hz derivative low-pass cutoff (256 / 256)
 * - BETA_Q8:         0.60 speed slope per (thresh / s) in Q8 (154 / 256)
 * - SPREAD_DEADBAND: +/- 9 Q8 units (~1.7 deg) to eliminate 1-deg visual shimmer
 */
#define MF_SIG_DROPOUT_HOLD_MS   150u
#define MF_SIG_STALE_PDAF_MS     350u
#define MF_SIG_EXIT_HOLD_MS      100u
#define MF_SIG_DT_MIN_MS          4u
#define MF_SIG_DT_MAX_MS        200u
#define MF_SIG_DT_DEFAULT_MS     33u

#define MF_SIG_FC_MIN_Q8        384   /*  1.5 Hz in Q8 */
#define MF_SIG_FC_MAX_Q8       6400   /* 25.0 Hz in Q8 */
#define MF_SIG_FC_DERIV_Q8      256   /*  1.0 Hz in Q8 */
#define MF_SIG_BETA_Q8          154   /*  0.60 in Q8   */
#define MF_SIG_MIN_THRESH      1024   /*  4.0 um in Q8 um */
#define MF_SIG_SPREAD_DEADBAND    9   /* ~1.7 deg deadband */

static uint32_t iabs32(int32_t v)
{
    if (v >= 0) return (uint32_t)v;
    return (uint32_t)(-(int64_t)v);
}

static uint64_t iabs64(int64_t v)
{
    if (v >= 0) return (uint64_t)v;
    return (uint64_t)0 - (uint64_t)v;
}

/* Symmetric round-to-nearest divide by 4096 (eliminates signed >> 12 floor bias). */
static int64_t div_round_4096(int64_t num)
{
    if (num >= 0) return (num + INT64_C(2048)) / INT64_C(4096);
    uint64_t mag = (uint64_t)0 - (uint64_t)num;
    return -(int64_t)((mag + UINT64_C(2048)) / UINT64_C(4096));
}

/* Signed-wrap-safe non-negative elapsed milliseconds (guards 1-tick cross-core skew). */
static uint32_t elapsed_ms(uint32_t now_ms, uint32_t ref_ms)
{
    int32_t d = (int32_t)(now_ms - ref_ms);
    return (d > 0) ? (uint32_t)d : 0u;
}

static int32_t median3_i32(int32_t a, int32_t b, int32_t c)
{
    if (a > b) { int32_t t = a; a = b; b = t; }
    if (b > c) { int32_t t = b; b = c; c = t; }
    if (a > b) { int32_t t = a; a = b; b = t; }
    return b;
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

/* Pure-integer One-Euro alpha in Q12 (1..4096):
 *   A = 2 * pi * fc * dt
 *     = (25736 * fc_q8 * dt_ms) / 256000   [in Q12, since 2*pi*4096 ~= 25736]
 *   alpha_q12 = (4096 * A) / (4096 + A)
 */
static int64_t one_euro_alpha_q12(int64_t fc_q8, uint32_t dt_ms)
{
    int64_t a_q12 = (INT64_C(25736) * fc_q8 * (int64_t)dt_ms) / INT64_C(256000);
    if (a_q12 < 1) a_q12 = 1;
    int64_t alpha = (INT64_C(4096) * a_q12) / (INT64_C(4096) + a_q12);
    if (alpha < 1) alpha = 1;
    if (alpha > 4096) alpha = 4096;
    return alpha;
}

/* Piecewise-linear spread mapping from normalized defocus ratio_q8 (256 = 1.0x thresh):
 * - Near focus (1.0x..3.0x): gentle slope 24..120 (~5.8 deg per 1x thresh, ~3.7x calmer than sqrt)
 * - Mid-to-far (3.0x..8.0x): linear ramp 120..255
 * - Above 8.0x: clamped at 255
 */
static uint8_t map_ratio_to_spread(uint64_t abs_filt, uint64_t abs_th)
{
    uint64_t ratio_q8 = (abs_filt * 256u) / abs_th;
    if (ratio_q8 < 256u) ratio_q8 = 256u;

    uint64_t spread;
    if (ratio_q8 <= 768u) {
        /* 256..768 -> 24..120 (span 96 over 512) */
        spread = 24u + ((ratio_q8 - 256u) * 96u + 256u) / 512u;
    } else if (ratio_q8 < 2048u) {
        /* 768..2048 -> 120..255 (span 135 over 1280) */
        spread = 120u + ((ratio_q8 - 768u) * 135u + 640u) / 1280u;
    } else {
        spread = 255u;
    }
    if (spread < 24u) spread = 24u;
    if (spread > 255u) spread = 255u;
    return (uint8_t)spread;
}

static void emit_cached(const mf_route_b_filter_t *flt, uint32_t now_ms,
                        mf_guide_snapshot_t *out)
{
    if (flt->has_valid && flt->emitted_dir != (uint8_t)MF_GUIDE_DIR_NONE) {
        out->dir          = (mf_guide_dir_t)flt->emitted_dir;
        out->spread_q8    = flt->emitted_spread_q8;
        out->source_mode  = 1u;
        out->valid        = 1u;
        out->timestamp_ms = now_ms;
    } else {
        out->dir          = MF_GUIDE_DIR_NONE;
        out->spread_q8    = 230u;
        out->source_mode  = 1u;
        out->valid        = 0u;
        out->timestamp_ms = now_ms;
    }
}

void mf_signal_reset(mf_route_b_filter_t *flt)
{
    if (!flt) return;
    flt->ring[0]            = 0;
    flt->ring[1]            = 0;
    flt->ring[2]            = 0;
    flt->ring_count         = 0u;
    flt->ring_idx           = 0u;
    flt->x_hat              = 0;
    flt->d_hat              = 0;
    flt->last_cycle_seq     = 0u;
    flt->last_sample_ms     = 0u;
    flt->last_valid_ms      = 0u;
    flt->exit_hold_start_ms = 0u;
    flt->exit_hold_active   = 0u;
    flt->raw_far_exit_cnt   = 0u;
    flt->flip_cnt           = 0u;
    flt->flip_target_dir    = (uint8_t)MF_GUIDE_DIR_NONE;
    flt->emitted_dir        = (uint8_t)MF_GUIDE_DIR_NONE;
    flt->emitted_spread_q8  = 230u;
    flt->has_emitted_spread = 0u;
    flt->initialized        = 0u;
    flt->has_valid          = 0u;
}

void mf_signal_eval_route_b_sync(mf_route_b_filter_t *flt,
                                 uint32_t cycle_seq,
                                 uint32_t dir_raw,
                                 uint8_t  in_focus,
                                 int32_t  defocus_signed,
                                 int32_t  thresh,
                                 uint32_t sample_ms,
                                 uint32_t now_ms,
                                 mf_guide_snapshot_t *out)
{
    if (!out) return;
    out->dir          = MF_GUIDE_DIR_NONE;
    out->spread_q8    = 230u;
    out->source_mode  = 1u;
    out->valid        = 0u;
    out->timestamp_ms = now_ms;

    if (!flt) return;

    /* Staleness guard: if PDAF stopped updating (menu/playback/sleep), reset to gray. */
    if (elapsed_ms(now_ms, sample_ms) > MF_SIG_STALE_PDAF_MS) {
        mf_signal_reset(flt);
        return;
    }

    /* Strictly step filter ONLY on a new PDAF cycle_seq. Duplicate polls (e.g. during
     * 8 ms focus-box moves) return the held stabilized state untouched. */
    if (flt->initialized && cycle_seq == flt->last_cycle_seq) {
        if (flt->has_valid && elapsed_ms(now_ms, flt->last_valid_ms) > MF_SIG_STALE_PDAF_MS) {
            mf_signal_reset(flt);
            return;
        }
        emit_cached(flt, now_ms, out);
        return;
    }

    mf_guide_dir_t raw_dir = decode_dir(dir_raw, in_focus);
    int defocus_ok = (defocus_signed != Z8_MF_DEFOCUS_INVALID);

    /* Stock 0x40E11FB0..0x40E11FC4 emits dir_raw=1 (IN_FOCUS) whenever verdict==1||3
     * without checking defocus_signed, so an IN_FOCUS hold cycle carrying 0x7FFFFFFF
     * MUST stay green IN_FOCUS while keeping median/One-Euro state frozen. */
    if (raw_dir == MF_GUIDE_DIR_IN_FOCUS && !defocus_ok) {
        flt->exit_hold_start_ms = 0u;
        flt->exit_hold_active   = 0u;
        flt->raw_far_exit_cnt   = 0u;
        flt->flip_cnt           = 0u;
        flt->flip_target_dir    = (uint8_t)MF_GUIDE_DIR_NONE;
        flt->last_cycle_seq     = cycle_seq;
        flt->last_valid_ms      = now_ms;
        flt->emitted_dir        = (uint8_t)MF_GUIDE_DIR_IN_FOCUS;
        flt->emitted_spread_q8  = 0u;
        flt->has_emitted_spread = 0u;
        flt->initialized        = 1u;
        flt->has_valid          = 1u;
        emit_cached(flt, now_ms, out);
        return;
    }

    int raw_ok = (raw_dir != MF_GUIDE_DIR_NONE && defocus_ok);

    if (!raw_ok) {
        flt->last_cycle_seq = cycle_seq;
        flt->initialized    = 1u;
        /* Brief 150 ms dropout hold absorbs single-frame status > 1 misses without
         * flashing gray at max spread; freeze filter state while holding. */
        if (flt->has_valid && elapsed_ms(now_ms, flt->last_valid_ms) <= MF_SIG_DROPOUT_HOLD_MS) {
            emit_cached(flt, now_ms, out);
            return;
        }
        mf_signal_reset(flt);
        flt->last_cycle_seq = cycle_seq;
        flt->initialized    = 1u;
        return;
    }

    int32_t eff_th = (thresh > 0) ? thresh : Z8_MF_PDAF_DEFAULT_THRESH;
    uint64_t abs_th = (uint64_t)iabs32(eff_th);
    if (abs_th < (uint64_t)MF_SIG_MIN_THRESH) abs_th = (uint64_t)MF_SIG_MIN_THRESH;

    /* Step 1: 3-point signed median (feeds true signed defocus even while IN_FOCUS). */
    int32_t med;
    uint32_t dt_ms = MF_SIG_DT_DEFAULT_MS;
    if (!flt->has_valid || flt->ring_count == 0u) {
        flt->ring[0]        = defocus_signed;
        flt->ring[1]        = defocus_signed;
        flt->ring[2]        = defocus_signed;
        flt->ring_count     = 3u;
        flt->ring_idx       = 0u;
        med                 = defocus_signed;
        flt->x_hat          = (int64_t)defocus_signed;
        flt->d_hat          = 0;
        flt->last_sample_ms = sample_ms;
    } else {
        uint32_t raw_dt = elapsed_ms(sample_ms, flt->last_sample_ms);
        if (raw_dt < MF_SIG_DT_MIN_MS) raw_dt = MF_SIG_DT_MIN_MS;
        if (raw_dt > MF_SIG_DT_MAX_MS) raw_dt = MF_SIG_DT_MAX_MS;
        dt_ms = raw_dt;
        flt->last_sample_ms = sample_ms;

        flt->ring[flt->ring_idx] = defocus_signed;
        flt->ring_idx = (uint8_t)((flt->ring_idx + 1u) % 3u);
        if (flt->ring_count < 3u) flt->ring_count++;
        med = median3_i32(flt->ring[0], flt->ring[1], flt->ring[2]);

        /* Step 2: Pure-integer One-Euro adaptive low-pass filter (int64_t intermediates). */
        int64_t dx_per_s = ((int64_t)med - flt->x_hat) * INT64_C(1000) / (int64_t)dt_ms;
        int64_t alpha_d  = one_euro_alpha_q12(MF_SIG_FC_DERIV_Q8, dt_ms);
        flt->d_hat += div_round_4096((dx_per_s - flt->d_hat) * alpha_d);

        /* Aperture-normalized angular velocity (thresholds/sec in Q8) */
        uint64_t speed_q8 = (iabs64(flt->d_hat) * 256u) / abs_th;
        if (speed_q8 > 65535u) speed_q8 = 65535u;

        int64_t fc_q8 = MF_SIG_FC_MIN_Q8 + (((int64_t)MF_SIG_BETA_Q8 * (int64_t)speed_q8) / 256);
        if (fc_q8 < MF_SIG_FC_MIN_Q8) fc_q8 = MF_SIG_FC_MIN_Q8;
        if (fc_q8 > MF_SIG_FC_MAX_Q8) fc_q8 = MF_SIG_FC_MAX_Q8;

        int64_t alpha_x = one_euro_alpha_q12(fc_q8, dt_ms);
        flt->x_hat += div_round_4096(((int64_t)med - flt->x_hat) * alpha_x);
    }

    uint64_t abs_filt = iabs64(flt->x_hat);
    uint64_t abs_raw  = (uint64_t)iabs32(defocus_signed);

    /* Step 3: State-machine Schmitt hysteresis. */
    mf_guide_dir_t prev_dir = flt->has_valid ? (mf_guide_dir_t)flt->emitted_dir : MF_GUIDE_DIR_NONE;
    mf_guide_dir_t out_dir  = raw_dir;

    if (raw_dir == MF_GUIDE_DIR_IN_FOCUS) {
        /* Immediate entry into IN_FOCUS on stock verdict == 1. */
        out_dir                 = MF_GUIDE_DIR_IN_FOCUS;
        flt->exit_hold_start_ms = 0u;
        flt->exit_hold_active   = 0u;
        flt->raw_far_exit_cnt   = 0u;
        flt->flip_cnt           = 0u;
        flt->flip_target_dir    = (uint8_t)MF_GUIDE_DIR_NONE;
    } else if (prev_dir == MF_GUIDE_DIR_IN_FOCUS) {
        /* Exiting IN_FOCUS:
         * - Fast escape on intentional turn: abs_filt > 1.5x thresh OR raw > 2.0x for 2 cycles
         * - Soft escape between 1.0x and 1.5x: sustain >= 100 ms before leaving green */
        if (abs_raw > abs_th * 2u) {
            if (flt->raw_far_exit_cnt < 255u) flt->raw_far_exit_cnt++;
        } else {
            flt->raw_far_exit_cnt = 0u;
        }
        int fast_escape = (abs_filt * 2u > abs_th * 3u) || (flt->raw_far_exit_cnt >= 2u);
        if (fast_escape) {
            out_dir                 = raw_dir;
            flt->exit_hold_start_ms = 0u;
            flt->exit_hold_active   = 0u;
            flt->raw_far_exit_cnt   = 0u;
        } else {
            if (!flt->exit_hold_active) {
                flt->exit_hold_start_ms = now_ms;
                flt->exit_hold_active   = 1u;
            }
            if (elapsed_ms(now_ms, flt->exit_hold_start_ms) >= MF_SIG_EXIT_HOLD_MS) {
                out_dir                 = raw_dir;
                flt->exit_hold_start_ms = 0u;
                flt->exit_hold_active   = 0u;
                flt->raw_far_exit_cnt   = 0u;
            } else {
                out_dir = MF_GUIDE_DIR_IN_FOCUS;
            }
        }
        flt->flip_cnt        = 0u;
        flt->flip_target_dir = (uint8_t)MF_GUIDE_DIR_NONE;
    } else if ((prev_dir == MF_GUIDE_DIR_NEAR && raw_dir == MF_GUIDE_DIR_FAR) ||
               (prev_dir == MF_GUIDE_DIR_FAR  && raw_dir == MF_GUIDE_DIR_NEAR)) {
        /* Cross-zero NEAR <-> FAR confirmation: immediate if >= 3.0x thresh (fast pass),
         * otherwise require 2 consecutive cycles to prevent near-focus arrow flip chatter. */
        if (abs_raw >= abs_th * 3u) {
            out_dir              = raw_dir;
            flt->flip_cnt        = 0u;
            flt->flip_target_dir = (uint8_t)MF_GUIDE_DIR_NONE;
        } else {
            if (flt->flip_target_dir == (uint8_t)raw_dir) {
                if (flt->flip_cnt < 255u) flt->flip_cnt++;
            } else {
                flt->flip_target_dir = (uint8_t)raw_dir;
                flt->flip_cnt        = 1u;
            }
            if (flt->flip_cnt >= 2u) {
                out_dir              = raw_dir;
                flt->flip_cnt        = 0u;
                flt->flip_target_dir = (uint8_t)MF_GUIDE_DIR_NONE;
            } else {
                out_dir = prev_dir;
            }
        }
    } else {
        flt->exit_hold_start_ms = 0u;
        flt->exit_hold_active   = 0u;
        flt->raw_far_exit_cnt   = 0u;
        flt->flip_cnt           = 0u;
        flt->flip_target_dir    = (uint8_t)MF_GUIDE_DIR_NONE;
    }

    /* Step 4: Spread compression + +/- 1.7 deg angular deadband. */
    uint8_t out_spread;
    if (out_dir == MF_GUIDE_DIR_IN_FOCUS) {
        out_spread              = 0u;
        flt->has_emitted_spread = 0u;
    } else {
        uint8_t target_spread = map_ratio_to_spread(abs_filt, abs_th);
        if (flt->has_emitted_spread && prev_dir == out_dir) {
            int32_t diff = (int32_t)target_spread - (int32_t)flt->emitted_spread_q8;
            if (diff < 0) diff = -diff;
            if (diff < MF_SIG_SPREAD_DEADBAND) {
                out_spread = flt->emitted_spread_q8;
            } else {
                out_spread = target_spread;
            }
        } else {
            out_spread = target_spread;
        }
        flt->has_emitted_spread = 1u;
    }

    flt->last_cycle_seq    = cycle_seq;
    flt->last_valid_ms     = now_ms;
    flt->emitted_dir       = (uint8_t)out_dir;
    flt->emitted_spread_q8 = out_spread;
    flt->initialized       = 1u;
    flt->has_valid         = 1u;

    emit_cached(flt, now_ms, out);
}

void mf_signal_eval_route_b(mf_route_b_filter_t *flt, uint32_t dir_raw,
                            uint8_t in_focus, int32_t defocus_signed,
                            int32_t thresh, uint32_t now_ms,
                            mf_guide_snapshot_t *out)
{
    uint32_t next_seq = flt ? (flt->last_cycle_seq + 1u) : 1u;
    if (next_seq == 0u) next_seq = 1u;
    mf_signal_eval_route_b_sync(flt, next_seq, dir_raw, in_focus,
                                defocus_signed, thresh, now_ms, now_ms, out);
}

void mf_signal_eval_route_a(uint32_t dir_raw, uint8_t in_focus,
                            uint32_t smooth, uint32_t peak,
                            uint32_t now_ms, mf_guide_snapshot_t *out)
{
    if (!out) return;
    out->dir          = MF_GUIDE_DIR_NONE;
    out->spread_q8    = 0u;
    out->source_mode  = 2u;
    out->valid        = 0u;
    out->timestamp_ms = now_ms;

    mf_guide_dir_t dir = decode_dir(dir_raw, in_focus);
    if (dir == MF_GUIDE_DIR_NONE) return;

    out->dir   = dir;
    out->valid = 1u;
    if (dir == MF_GUIDE_DIR_IN_FOCUS) {
        out->spread_q8 = 0u;
        return;
    }

    if (peak < 64u) {
        out->spread_q8 = 160u;
        return;
    }

    uint32_t clamped = (smooth > peak) ? peak : smooth;
    uint32_t q8 = (uint32_t)(((uint64_t)clamped * 255u) / (uint64_t)peak);
    uint32_t spread = 255u - q8;
    if (spread < 24u) spread = 24u;
    if (spread > 255u) spread = 255u;
    out->spread_q8 = (uint8_t)spread;
}
