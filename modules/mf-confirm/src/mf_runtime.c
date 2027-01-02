/* SPDX-License-Identifier: GPL-3.0-only
 * Runtime worker for modules/mf-confirm:
 *  - Read-only Plane-3 AF focus-box observer (hook 0x40380A9C) + user grid XY fallback
 *  - Reads stock PDAF registers & Layer 0 Pool 0 Y-plane (throttled <= 30 Hz)
 *  - Updates Trap Focus state and composes dual-style Focus Guide + Sharpness Indicator
 *    sprites for the shared LiveView overlay owner (core/runtime/media/overlay.inc).
 */
#include "mf_confirm_abi.h"
#include "mf_signal.h"
#include "mf_meter.h"
#include "mf_hud.h"
#include "z8_layer0_tap.h"

#ifndef V71R7_HOST_TEST
#include "z8_features.h"
#endif

#define MF_HUD_THROTTLE_MS      33u /* <= 30 Hz steady-state & Layer 0 sharpness sampling */
#define MF_HUD_MOVE_COALESCE_MS  8u /* <= 120 Hz coalesce cap for live Plane-3 box moves  */

/* Lock-free 2-slot Plane-3 AF box observer (slot 0 = LCD, slot 1 = EVF). */
typedef struct {
    uint32_t seq;
    int16_t  bx;
    int16_t  by;
    int16_t  bw;
    int16_t  bh;
    int16_t  disp_w;
    int16_t  disp_h;
    uint8_t  valid;
    uint8_t  pv_sw; /* 0 = Photo, 1 = Video (prevents cross-mode stale box carryover) */
    uint8_t  pad[2];
} mf_plane3_slot_t;

static uint8_t mf_read_pv_sw(void)
{
#ifndef V71R7_HOST_TEST
    return (*(const volatile uint32_t *)(uintptr_t)UINT64_C(0x0A03BD062C) != 0u) ? 1u : 0u;
#else
    return 0u;
#endif
}

static mf_plane3_slot_t mf_plane3_slots[2];

static mf_route_b_filter_t mf_filter;
static mf_meter_state_t    mf_meter;
static mf_hud_input_t      mf_cached_in;
static mf_guide_snapshot_t mf_cached_snap;
static uint32_t            mf_last_poll_ms;
static uint32_t            mf_last_move_ms;
static uint32_t            mf_last_sharp_ms;
static uint32_t            mf_last_p3_seq[2];
static uint32_t            mf_last_guide_tok;
static uint32_t            mf_last_sharp_tok;
static uint16_t            mf_last_vw;
static uint16_t            mf_last_vh;
static uint8_t             mf_has_poll;
static uint8_t             mf_has_sharp_sample;

#ifdef V71R7_HOST_TEST
typedef struct {
    uint32_t system_ready;
    uint32_t now_ms;
    uint32_t mf_mode;
    uint32_t lens_type;
    uint32_t dir_raw;
    uint8_t  in_focus;
    int32_t  defocus_signed;
    int32_t  thresh;
    int16_t  af_q12[4];
    int16_t  grid_xy[2];
    uint8_t  cam_pose;
    int      y_plane_ok;
    Z8Layer0YPlane y_plane;
    int      y_plane_still_valid;
} mf_runtime_host_env_t;

extern mf_runtime_host_env_t mf_runtime_host_env;
#endif

static uint32_t mf_rt_now_ms(void)
{
#ifndef V71R7_HOST_TEST
    return mf_confirm_now_ms();
#else
    return mf_runtime_host_env.now_ms;
#endif
}

static int mf_rt_system_ready(void)
{
#ifndef V71R7_HOST_TEST
    return (z8_system_state() == Z8_SYSTEM_READY) ? 1 : 0;
#else
    return mf_runtime_host_env.system_ready ? 1 : 0;
#endif
}

static int mf_valid_ram_ptr(uintptr_t va, uint32_t bytes)
{
#ifndef V71R7_HOST_TEST
    if ((va & 3u) != 0u) return 0;
    if (va >= UINT64_C(0x0A00000000) && va <= UINT64_C(0x0A40000000) - (uint64_t)bytes) return 1;
    if (va >= UINT64_C(0x0E00000000) && va <= UINT64_C(0x0E40000000) - (uint64_t)bytes) return 1;
    return 0;
#else
    (void)bytes;
    return (va != 0u) ? 1 : 0;
#endif
}

static int32_t mf_plane3_color_prio(uint32_t c)
{
    if (c == 1u || c == 2u || c == 7u || c == 8u || c == 11u ||
        c == 20u || c == 21u || c == 26u || c == 27u || c == 30u) {
        return 3; /* Active Nikon red/green/gold/sky-blue focus point or wide-area MF box */
    }
    if (c == 15u || c == 29u) {
        return 2; /* White neutral focus box */
    }
    if (c == 3u || c == 22u) {
        return 1; /* Yellow subject box fallback */
    }
    return 0; /* Skip transparent, black outlines (5/14/18/24/28) and secondary gray */
}

/* Scan a Plane-3 record table. Supports BOTH:
 *  - Solid box rectangles (bw >= 12 && bh >= 12, e.g. draw_mode 2/3/7)
 *  - Thin-segment box outlines (bw < 12 || bh < 12, e.g. Nikon's draw_mode 1 single-point
 *    4-edge 2 px bars 36x2 / 2x40 + optional 4x4 center dot, or wide-area corner brackets),
 *    reconstructed via the union bounding box of the highest-priority segments. */
static int mf_plane3_scan_records(const uint8_t *base, uint32_t cnt,
                                  int32_t disp_w, int32_t disp_h,
                                  int16_t *out_x, int16_t *out_y,
                                  int16_t *out_w, int16_t *out_h)
{
    int32_t box_prio = 0, box_area = 0;
    int16_t box_x = 0, box_y = 0, box_w = 0, box_h = 0;

    int32_t seg_prio = 0;
    uint32_t seg_cnt = 0u;
    int32_t seg_min_x = disp_w, seg_min_y = disp_h;
    int32_t seg_max_x = 0, seg_max_y = 0;

    for (uint32_t i = 0u; i < cnt; ++i) {
        const uint8_t *rec = base + i * 16u;
        int32_t bx = (int32_t)*(const int16_t *)(const void *)(rec + 0x04u);
        int32_t by = (int32_t)*(const int16_t *)(const void *)(rec + 0x06u);
        int32_t bw = (int32_t)*(const int16_t *)(const void *)(rec + 0x08u);
        int32_t bh = (int32_t)*(const int16_t *)(const void *)(rec + 0x0Au);
        if (bw <= 0 || bh <= 0) continue;
        if (bw > (disp_w * 3) / 4 || bh > (disp_h * 3) / 4) continue;
        if (bx < 0 || by < 0 || bx + bw > disp_w || by + bh > disp_h) continue;

        uint32_t c = (*(const uint32_t *)(const void *)(rec + 0x0Cu)) & 0xFFu;
        int32_t prio = mf_plane3_color_prio(c);
        if (prio <= 0) continue;

        if (bw >= 12 && bh >= 12) {
            int32_t area = bw * bh;
            if (prio > box_prio || (prio == box_prio && area > box_area)) {
                box_prio = prio;
                box_area = area;
                box_x = (int16_t)bx;
                box_y = (int16_t)by;
                box_w = (int16_t)bw;
                box_h = (int16_t)bh;
            }
        } else {
            if (prio > seg_prio) {
                seg_prio = prio;
                seg_cnt = 0u;
                seg_min_x = disp_w;
                seg_min_y = disp_h;
                seg_max_x = 0;
                seg_max_y = 0;
            }
            if (prio == seg_prio) {
                if (bx < seg_min_x) seg_min_x = bx;
                if (by < seg_min_y) seg_min_y = by;
                if (bx + bw > seg_max_x) seg_max_x = bx + bw;
                if (by + bh > seg_max_y) seg_max_y = by + bh;
                ++seg_cnt;
            }
        }
    }

    int seg_ok = 0;
    int32_t uw = seg_max_x - seg_min_x;
    int32_t uh = seg_max_y - seg_min_y;
    if (seg_prio > 0 && seg_cnt >= 2u &&
        uw >= 16 && uh >= 16 &&
        uw <= (disp_w * 3) / 4 && uh <= (disp_h * 3) / 4) {
        seg_ok = 1;
    }

    if (seg_ok && seg_prio >= box_prio) {
        *out_x = (int16_t)seg_min_x;
        *out_y = (int16_t)seg_min_y;
        *out_w = (int16_t)uw;
        *out_h = (int16_t)uh;
        return 1;
    }
    if (box_prio > 0) {
        *out_x = box_x;
        *out_y = box_y;
        *out_w = box_w;
        *out_h = box_h;
        return 1;
    }
    return 0;
}

/* Strictly read-only observer called before Nikon's Plane-3 focus-box renderer (0x4038171C). */
void mf_confirm_plane3_observe_c(uint32_t dev_mask, const void *af_frame)
{
    (void)dev_mask;
    if (!af_frame || !mf_valid_ram_ptr((uintptr_t)af_frame, 0x40u)) return;

    const uint8_t *f = (const uint8_t *)af_frame;
    int32_t disp_w = (int32_t)*(const int16_t *)(const void *)(f + 0x0Cu);
    int32_t disp_h = (int32_t)*(const int16_t *)(const void *)(f + 0x0Eu);
    if (disp_w < 320 || disp_w > 4096 || disp_h < 240 || disp_h > 2160) return;

    uint32_t draw_mode = *(const uint32_t *)(const void *)(f + 0x00u);
    uint16_t cnt       = *(const uint16_t *)(const void *)(f + 0x20u);
    if (cnt == 0u || cnt > 64u) return;

    int16_t best_x = 0, best_y = 0, best_w = 0, best_h = 0;
    int found = 0;

    /* Primary external record table *(f + 0x18): used by draw_mode 1/2/3/4/5/6 and also
     * carries the outer Wide-Area focus box in draw_mode 7 (before inline subjects). */
    uintptr_t arr_va = *(const uintptr_t *)(const void *)(f + 0x18u);
    if (mf_valid_ram_ptr(arr_va, (uint32_t)cnt * 16u)) {
        found = mf_plane3_scan_records((const uint8_t *)arr_va, (uint32_t)cnt,
                                       disp_w, disp_h, &best_x, &best_y, &best_w, &best_h);
    }

    /* Fallback for draw_mode 7 inline records at f + 0x38 when primary array is empty/absent. */
    if (!found && draw_mode == 7u &&
        mf_valid_ram_ptr((uintptr_t)(f + 0x38u), (uint32_t)cnt * 16u)) {
        found = mf_plane3_scan_records(f + 0x38u, (uint32_t)cnt,
                                       disp_w, disp_h, &best_x, &best_y, &best_w, &best_h);
    }

    if (!found) return;

    uint32_t slot_idx = (disp_w >= 1200 || disp_h >= 1200) ? 1u : 0u;
    mf_plane3_slot_t *s = &mf_plane3_slots[slot_idx];
    uint32_t seq = __atomic_load_n(&s->seq, __ATOMIC_RELAXED);
    __atomic_store_n(&s->seq, seq + 1u, __ATOMIC_RELEASE); /* odd = writing */
    s->bx     = best_x;
    s->by     = best_y;
    s->bw     = best_w;
    s->bh     = best_h;
    s->disp_w = (int16_t)disp_w;
    s->disp_h = (int16_t)disp_h;
    s->valid  = 1u;
    s->pv_sw  = mf_read_pv_sw();
    __atomic_store_n(&s->seq, seq + 2u, __ATOMIC_RELEASE); /* even = stable */
}

static int mf_read_plane3_box_slot(uint32_t slot_idx, uint16_t vw, uint16_t vh,
                                   uint16_t *out_x, uint16_t *out_y,
                                   uint16_t *out_w, uint16_t *out_h)
{
    const mf_plane3_slot_t *s = &mf_plane3_slots[slot_idx];
    uint8_t cur_pv = mf_read_pv_sw();
    for (uint32_t tries = 0u; tries < 4u; ++tries) {
        uint32_t seq1 = __atomic_load_n(&s->seq, __ATOMIC_ACQUIRE);
        if (seq1 & 1u) continue;
        uint8_t valid = s->valid;
        uint8_t pv_sw = s->pv_sw;
        int32_t bx = s->bx, by = s->by, bw = s->bw, bh = s->bh;
        int32_t dw = s->disp_w, dh = s->disp_h;
        uint32_t seq2 = __atomic_load_n(&s->seq, __ATOMIC_ACQUIRE);
        if (seq1 != seq2) continue;

        if (!valid || pv_sw != cur_pv || dw < 320 || dh < 240 || bw <= 0 || bh <= 0) return 0;
        /* Ensure orientation parity matches current viewport */
        if ((dw < dh) != (vw < vh)) return 0;

        int32_t sx = (bx * (int32_t)vw) / dw;
        int32_t sy = (by * (int32_t)vh) / dh;
        int32_t sw = (bw * (int32_t)vw) / dw;
        int32_t sh = (bh * (int32_t)vh) / dh;
        if (sw < 12) sw = 12;
        if (sh < 12) sh = 12;
        if (sw > (int32_t)vw) sw = (int32_t)vw;
        if (sh > (int32_t)vh) sh = (int32_t)vh;
        if (sx < 0) sx = 0;
        if (sy < 0) sy = 0;
        if (sx + sw > (int32_t)vw) sx = (int32_t)vw - sw;
        if (sy + sh > (int32_t)vh) sy = (int32_t)vh - sh;

        *out_x = (uint16_t)sx;
        *out_y = (uint16_t)sy;
        *out_w = (uint16_t)sw;
        *out_h = (uint16_t)sh;
        return 1;
    }
    return 0;
}

static uint8_t mf_read_cam_pose(void)
{
#ifndef V71R7_HOST_TEST
    uint32_t raw = *(const volatile uint32_t *)(uintptr_t)Z8_DRAM_MF_POSE_VA;
    if (raw == 1u || raw == 2u) return (uint8_t)raw;
    return 0u;
#else
    return mf_runtime_host_env.cam_pose;
#endif
}

static void mf_resolve_focus_box(uint16_t vw, uint16_t vh, uint8_t cam_pose,
                                 uint16_t *bx, uint16_t *by, uint16_t *bw, uint16_t *bh)
{
    /* Tier 1: Pixel-exact live Plane-3 focus box observed from Nikon's renderer */
    uint32_t primary = (vw >= 1200u || vh >= 1200u) ? 1u : 0u;
    if (mf_read_plane3_box_slot(primary, vw, vh, bx, by, bw, bh)) {
        return;
    }
    if (mf_read_plane3_box_slot(primary ^ 1u, vw, vh, bx, by, bw, bh)) {
        return;
    }

    /* Tier 2: User focus-point grid XY (37x25) at Z8_DRAM_SS_STATE + 0x8830 */
#ifndef V71R7_HOST_TEST
    const volatile int16_t *gxy = (const volatile int16_t *)(uintptr_t)Z8_DRAM_MF_AF_GRID_XY_VA;
    int16_t gx = gxy[0];
    int16_t gy = gxy[1];
#else
    int16_t gx = mf_runtime_host_env.grid_xy[0];
    int16_t gy = mf_runtime_host_env.grid_xy[1];
#endif
    if ((uint32_t)(int32_t)gx < 37u && (uint32_t)(int32_t)gy < 25u && (gx != 0 || gy != 0)) {
        int16_t cx_q12 = (int16_t)((((int32_t)gx * 2 + 1) * 2048) / 37);
        int16_t cy_q12 = (int16_t)((((int32_t)gy * 2 + 1) * 2048) / 25);
        mf_hud_project_af_box(cx_q12, cy_q12, 240, 260, vw, vh, cam_pose, bx, by, bw, bh);
        return;
    }

    /* Tier 3: Exact viewport center fallback */
    mf_hud_project_af_box(2048, 2048, 240, 260, vw, vh, cam_pose, bx, by, bw, bh);
}

static __attribute__((noinline)) void mf_sample_l0_y_plane(uint16_t bx, uint16_t by, uint16_t bw, uint16_t bh,
                                 uint16_t vw, uint16_t vh, uint32_t now_ms)
{
    Z8Layer0YPlane yp;
#ifndef V71R7_HOST_TEST
    int got = z8_layer0_latest_y_plane(&yp);
#else
    int got = mf_runtime_host_env.y_plane_ok;
    if (got) yp = mf_runtime_host_env.y_plane;
#endif
    if (!got) {
        if (mf_meter.valid && (uint32_t)(now_ms - mf_meter.last_valid_ms) > MF_METER_STALE_MS) {
            mf_meter_reset(&mf_meter);
        }
        return;
    }
    if (yp.y_va == 0u || yp.width < 16u || yp.height < 16u || yp.y_stride < yp.width) {
        return;
    }

    uint16_t rx = (uint16_t)(((uint32_t)bx * yp.width) / (vw ? vw : 1u));
    uint16_t ry = (uint16_t)(((uint32_t)by * yp.height) / (vh ? vh : 1u));
    uint16_t rw = (uint16_t)(((uint32_t)bw * yp.width) / (vw ? vw : 1u));
    uint16_t rh = (uint16_t)(((uint32_t)bh * yp.height) / (vh ? vh : 1u));
    if (rw < 8u) rw = 8u;
    if (rh < 8u) rh = 8u;

    mf_meter_state_t staged = mf_meter;
    mf_meter_step(&staged, (const uint8_t *)(uintptr_t)yp.y_va,
                  yp.y_stride, yp.width, yp.height, rx, ry, rw, rh, now_ms);

#ifndef V71R7_HOST_TEST
    if (!z8_layer0_y_plane_still_valid(yp.seq)) return;
#else
    if (!mf_runtime_host_env.y_plane_still_valid) return;
#endif
    mf_meter = staged;
}

static void mf_reset_worker_cache(void)
{
    mf_signal_reset(&mf_filter);
    mf_meter_reset(&mf_meter);
    mf_hud_invalidate_guide_cache();
    mf_last_guide_tok = 0u;
    mf_last_sharp_tok = 0u;
    mf_has_poll = 0u;
    mf_has_sharp_sample = 0u;
    mf_last_p3_seq[0] = 0u;
    mf_last_p3_seq[1] = 0u;
    /* Keep mf_plane3_slots strictly single-writer (Plane-3 hook only). */
}

void mf_confirm_shutdown(void)
{
    mf_confirm_set_shutdown(1u);
}

void mf_confirm_resume(void)
{
    mf_confirm_set_shutdown(0u);
}

uint32_t z8_mf_confirm_overlay_built(void)
{
    return UINT32_C(0x5A4D4631);
}

uint32_t z8_mf_confirm_overlay_poll(uint32_t vw, uint32_t vh, uint32_t *out_sharp_status)
{
    if (out_sharp_status) *out_sharp_status = 0u;
    if (vw == 0u || vh == 0u || vw > 4096u || vh > 4096u) {
        mf_reset_worker_cache();
        return 0u;
    }

    if (!mf_rt_system_ready() || mf_confirm_is_shutdown()) {
        mf_reset_worker_cache();
        return 0u;
    }

    uint8_t master_on = mf_confirm_get_cfg(MF_CFG_MASTER);
    uint8_t guide_on  = mf_confirm_get_cfg(MF_CFG_GUIDE);
    uint8_t sharp_on  = mf_confirm_get_cfg(MF_CFG_SHARP);
    uint8_t ring_dir  = mf_confirm_get_cfg(MF_CFG_RING_DIR);
    uint8_t nr_always = mf_confirm_get_cfg(MF_CFG_NR_ALWAYS);

    if (!master_on && !guide_on && !sharp_on && !nr_always) {
        mf_reset_worker_cache();
        return 0u;
    }

#ifndef V71R7_HOST_TEST
    uint32_t mf_mode = *(const volatile uint32_t *)(uintptr_t)Z8_DRAM_MF_MODE_VA;
#else
    uint32_t mf_mode = mf_runtime_host_env.mf_mode;
#endif
    uint32_t now_ms = mf_rt_now_ms();

    /* Focus Guide and Sharpness Indicator run in MF mode on both CPU and non-CPU lenses.
     * In AF-S / AF-C (mf_mode != 0), stay completely hidden and reset Trap Focus state. */
    if (mf_mode != 0u) {
        mf_confirm_update_trap_state(&mf_confirm_gate_state, 0u, Z8_MF_RAW_NONE, now_ms);
        mf_reset_worker_cache();
        return 0u;
    }

    /* Fast-path live Plane-3 box moves with an 8 ms (~120 Hz) coalesce cap while
     * keeping steady-state polling and Layer 0 sharpness sampling <= 30 Hz (33 ms). */
    uint32_t p3_seq0 = __atomic_load_n(&mf_plane3_slots[0].seq, __ATOMIC_ACQUIRE);
    uint32_t p3_seq1 = __atomic_load_n(&mf_plane3_slots[1].seq, __ATOMIC_ACQUIRE);
    int p3_moved = (((p3_seq0 & 1u) == 0u && p3_seq0 != mf_last_p3_seq[0]) ||
                    ((p3_seq1 & 1u) == 0u && p3_seq1 != mf_last_p3_seq[1])) ? 1 : 0;

    if (mf_has_poll && mf_last_vw == (uint16_t)vw && mf_last_vh == (uint16_t)vh) {
        uint32_t dt_poll = (uint32_t)(now_ms - mf_last_poll_ms);
        uint32_t dt_move = (uint32_t)(now_ms - mf_last_move_ms);
        if (p3_moved) {
            if (dt_move < MF_HUD_MOVE_COALESCE_MS) {
                if (out_sharp_status) *out_sharp_status = mf_last_sharp_tok;
                return mf_last_guide_tok;
            }
        } else if (dt_poll < MF_HUD_THROTTLE_MS) {
            if (out_sharp_status) *out_sharp_status = mf_last_sharp_tok;
            return mf_last_guide_tok;
        }
    }
    if ((p3_seq0 & 1u) == 0u) mf_last_p3_seq[0] = p3_seq0;
    if ((p3_seq1 & 1u) == 0u) mf_last_p3_seq[1] = p3_seq1;
    mf_last_move_ms = now_ms;
    if (!p3_moved || !mf_has_poll || (uint32_t)(now_ms - mf_last_poll_ms) >= MF_HUD_THROTTLE_MS) {
        mf_last_poll_ms = now_ms;
    }
    mf_last_vw = (uint16_t)vw;
    mf_last_vh = (uint16_t)vh;
    mf_has_poll = 1u;

#ifndef V71R7_HOST_TEST
    uint32_t dir_raw  = *(const volatile uint32_t *)(uintptr_t)Z8_DRAM_MF_DIR_RAW_VA;
    uint8_t  in_focus = *(const volatile uint8_t *)(uintptr_t)Z8_DRAM_MF_IN_FOCUS_VA;
    int32_t  defocus  = *(const volatile int32_t *)(uintptr_t)Z8_DRAM_MF_DEFOCUS_SIGNED_VA;
    int32_t  thresh   = *(const volatile int32_t *)(uintptr_t)Z8_DRAM_MF_THRESH_VA;
#else
    uint32_t dir_raw  = mf_runtime_host_env.dir_raw;
    uint8_t  in_focus = mf_runtime_host_env.in_focus;
    int32_t  defocus  = mf_runtime_host_env.defocus_signed;
    int32_t  thresh   = mf_runtime_host_env.thresh;
#endif
    if (thresh <= 0) thresh = 100;

    mf_confirm_update_trap_state(&mf_confirm_gate_state, in_focus, dir_raw, now_ms);

    if (!guide_on && !sharp_on && !nr_always) {
        mf_last_guide_tok = 0u;
        mf_last_sharp_tok = 0u;
        return 0u;
    }

    uint8_t cam_pose = mf_read_cam_pose();
    uint16_t bx = 0u, by = 0u, bw = 0u, bh = 0u;
    mf_resolve_focus_box((uint16_t)vw, (uint16_t)vh, cam_pose, &bx, &by, &bw, &bh);

    if ((sharp_on || (guide_on && defocus == Z8_MF_DEFOCUS_INVALID)) &&
        (!mf_has_sharp_sample || (uint32_t)(now_ms - mf_last_sharp_ms) >= MF_HUD_THROTTLE_MS)) {
        mf_sample_l0_y_plane(bx, by, bw, bh, (uint16_t)vw, (uint16_t)vh, now_ms);
        mf_last_sharp_ms = now_ms;
        mf_has_sharp_sample = 1u;
    }

    mf_guide_snapshot_t snap;
    mf_signal_eval_route_b(&mf_filter, dir_raw, in_focus, defocus, thresh, now_ms, &snap);
    if (!snap.valid && guide_on && mf_meter.valid) {
        mf_signal_eval_route_a(dir_raw, in_focus, mf_meter.smooth, mf_meter.peak, now_ms, &snap);
    }
    if (!snap.valid || snap.dir == MF_GUIDE_DIR_NONE) {
        /* Searching / out of range: keep Focus Guide continuously visible in neutral gray. */
        snap.dir = MF_GUIDE_DIR_NONE;
        snap.spread_q8 = 230u;
        snap.valid = 0u;
    }

    mf_hud_input_t in;
    in.screen_w     = (uint16_t)vw;
    in.screen_h     = (uint16_t)vh;
    in.is_evf       = (vw >= 1200u || vh >= 1200u) ? 1u : 0u;
    in.portrait_rot = cam_pose;
    in.box_x        = bx;
    in.box_y        = by;
    in.box_w        = bw;
    in.box_h        = bh;
    in.guide_on     = guide_on;
    in.sharp_on     = sharp_on;
    in.ring_dir     = ring_dir;
    in.nr_always    = nr_always;

    mf_cached_in = in;
    mf_cached_snap = snap;

    /* Always visible in MF mode whenever guide_on is 1 (Canon) or 2 (Turn Hint). */
    uint32_t guide_tok = 0u;
    if (guide_on == MF_GUIDE_STYLE_CANON || guide_on == MF_GUIDE_STYLE_TURN_HINT) {
        mf_hud_input_t gin = in;
        gin.sharp_on = 0u;
        gin.nr_always = 0u;
        guide_tok = mf_hud_dirty_hash(&gin, &snap, NULL) | 1u;
    }

    uint32_t sharp_tok = 0u;
    int show_bar = (sharp_on && mf_meter.valid) ? 1 : 0;
    int show_nr  = (show_bar || nr_always) ? 1 : 0;
    if (show_bar || show_nr) {
        mf_hud_input_t sin = in;
        sin.sharp_on = (uint8_t)show_bar;
        sin.guide_on = 0u;
        sin.box_x = 0u; sin.box_y = 0u; sin.box_w = 0u; sin.box_h = 0u;
        sharp_tok = mf_hud_dirty_hash(&sin, NULL, &mf_meter) | 1u;
    }

    mf_last_guide_tok = guide_tok;
    mf_last_sharp_tok = sharp_tok;
    if (out_sharp_status) *out_sharp_status = sharp_tok;
    return guide_tok;
}

int z8_mf_confirm_overlay_compose_guide(uint32_t vw, uint32_t vh, uint8_t *buf, uint32_t cap,
                                        uint16_t out_rect[4], uint32_t *out_bytes)
{
    if (!mf_last_guide_tok || vw != mf_cached_in.screen_w || vh != mf_cached_in.screen_h) {
        return 0;
    }
    return mf_hud_compose_guide_sprite(&mf_cached_in, &mf_cached_snap, buf, cap, out_rect, out_bytes);
}

int z8_mf_confirm_overlay_compose_sharp(uint32_t vw, uint32_t vh, uint8_t *buf, uint32_t cap,
                                        uint16_t out_rect[4], uint32_t *out_bytes)
{
    if (!mf_last_sharp_tok || vw != mf_cached_in.screen_w || vh != mf_cached_in.screen_h) {
        return 0;
    }
    return mf_hud_compose_sharp_sprite(&mf_cached_in, &mf_meter, buf, cap, out_rect, out_bytes);
}
