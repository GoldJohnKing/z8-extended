/* SPDX-License-Identifier: GPL-3.0-only
 * EL1 overlay producer for modules/mf-confirm.
 * Runs exclusively on the shared LiveView UI worker thread (overlay.inc, prio 31).
 * Never attaches an independent FxNativeDisplay or touches gui_mutex from GUI events.
 */
#include <stddef.h>
#include <stdint.h>

#include "mf_confirm_abi.h"
#include "mf_signal.h"
#include "mf_meter.h"
#include "mf_hud.h"

#ifndef V71R7_HOST_TEST
#include "z8_features.h"
#include "z8_layer0_tap.h"
#else
#include "z8_layer0_tap.h"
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
    uint8_t  cam_pose;
    int      y_plane_ok;
    Z8Layer0YPlane y_plane;
    int      y_plane_still_valid;
} mf_runtime_host_env_t;
extern mf_runtime_host_env_t mf_runtime_host_env;
#endif

#define MF_HUD_THROTTLE_MS       33u  /* <= 30 Hz redraw ceiling for 120 Hz EVF safety */

/* UI-worker-only state (lives in zero-init .feature_state) */
static mf_route_b_filter_t mf_filter;
static mf_meter_state_t    mf_meter;
static mf_hud_input_t      mf_cached_in;
static mf_guide_snapshot_t mf_cached_snap;
static uint32_t            mf_last_poll_ms;
static uint32_t            mf_last_guide_tok;
static uint32_t            mf_last_sharp_tok;
static uint16_t            mf_last_vw;
static uint16_t            mf_last_vh;
static uint8_t             mf_has_poll;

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
    return z8_system_state() == Z8_SYSTEM_READY;
#else
    return mf_runtime_host_env.system_ready != 0u;
#endif
}

static uint8_t mf_read_cam_pose(void)
{
#ifndef V71R7_HOST_TEST
    uint32_t p = (*(const volatile uint32_t *)(uintptr_t)Z8_DRAM_MF_POSE_VA) & 0xFFu;
    if (p == 1u) return 1u;
    if (p == 2u || p == 3u) return 2u;
    return 0u;
#else
    return mf_runtime_host_env.cam_pose;
#endif
}

static void mf_read_af_box_q12(int16_t q12[4])
{
#ifndef V71R7_HOST_TEST
    const volatile int16_t *src = (const volatile int16_t *)(uintptr_t)Z8_DRAM_MF_AF_AREA_Q12_VA;
    q12[0] = src[0];
    q12[1] = src[1];
    q12[2] = src[2];
    q12[3] = src[3];
#else
    q12[0] = mf_runtime_host_env.af_q12[0];
    q12[1] = mf_runtime_host_env.af_q12[1];
    q12[2] = mf_runtime_host_env.af_q12[2];
    q12[3] = mf_runtime_host_env.af_q12[3];
#endif
}

static void mf_sample_l0_y_plane(uint16_t box_x, uint16_t box_y,
                                 uint16_t box_w, uint16_t box_h,
                                 uint16_t screen_w, uint16_t screen_h,
                                 uint32_t now_ms)
{
    Z8Layer0YPlane yplane;
#ifndef V71R7_HOST_TEST
    int got = z8_layer0_latest_y_plane(&yplane);
#else
    int got = mf_runtime_host_env.y_plane_ok;
    yplane = mf_runtime_host_env.y_plane;
#endif
    if (!got) {
        if (mf_meter.valid && (uint32_t)(now_ms - mf_meter.last_valid_ms) > MF_METER_STALE_MS) {
            mf_meter_reset(&mf_meter);
        }
        return;
    }

    uint16_t fw = yplane.width;
    uint16_t fh = yplane.height;
    uint16_t rx = (uint16_t)(((uint32_t)box_x * (uint32_t)fw) / (screen_w ? screen_w : 1u));
    uint16_t ry = (uint16_t)(((uint32_t)box_y * (uint32_t)fh) / (screen_h ? screen_h : 1u));
    uint16_t rw = (uint16_t)(((uint32_t)box_w * (uint32_t)fw) / (screen_w ? screen_w : 1u));
    uint16_t rh = (uint16_t)(((uint32_t)box_h * (uint32_t)fh) / (screen_h ? screen_h : 1u));
    if (rw < 8u) rw = 8u;
    if (rh < 8u) rh = 8u;

    /* Stage into a local copy and commit ONLY if the Pool 0 ring slot did not wrap. */
    mf_meter_state_t tmp = mf_meter;
    (void)mf_meter_step(&tmp, (const uint8_t *)(uintptr_t)yplane.y_va,
                        fw, fh, yplane.y_stride, rx, ry, rw, rh, now_ms);
#ifndef V71R7_HOST_TEST
    int valid = z8_layer0_y_plane_still_valid(yplane.seq);
#else
    int valid = mf_runtime_host_env.y_plane_still_valid;
#endif
    if (valid) {
        mf_meter = tmp;
    }
}

static void mf_reset_worker_cache(void)
{
    mf_signal_reset(&mf_filter);
    mf_meter_reset(&mf_meter);
    mf_last_guide_tok = 0u;
    mf_last_sharp_tok = 0u;
    mf_has_poll = 0u;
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
    return UINT32_C(0x5A4D4631); /* 'ZMF1': distinct non-zero constant prevents ICF folding */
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

    /* Throttle hardware reads & Y-plane sampling to <= 30 Hz unless viewport changed. */
    if (mf_has_poll &&
        mf_last_vw == (uint16_t)vw && mf_last_vh == (uint16_t)vh &&
        (uint32_t)(now_ms - mf_last_poll_ms) < MF_HUD_THROTTLE_MS) {
        if (out_sharp_status) *out_sharp_status = mf_last_sharp_tok;
        return mf_last_guide_tok;
    }
    mf_last_poll_ms = now_ms;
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
    int16_t q12[4];
    mf_read_af_box_q12(q12);

    uint16_t bx = 0u, by = 0u, bw = 0u, bh = 0u;
    mf_hud_project_af_box(q12[0], q12[1], q12[2], q12[3],
                          (uint16_t)vw, (uint16_t)vh, cam_pose,
                          &bx, &by, &bw, &bh);

    if (sharp_on || (guide_on && defocus == Z8_MF_DEFOCUS_INVALID)) {
        mf_sample_l0_y_plane(bx, by, bw, bh, (uint16_t)vw, (uint16_t)vh, now_ms);
    }

    mf_guide_snapshot_t snap;
    mf_signal_eval_route_b(&mf_filter, dir_raw, in_focus, defocus, thresh, now_ms, &snap);
    if (!snap.valid && guide_on && mf_meter.valid) {
        mf_signal_eval_route_a(dir_raw, in_focus, mf_meter.smooth, mf_meter.peak, now_ms, &snap);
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

    uint32_t guide_tok = 0u;
    if (guide_on && snap.valid && snap.dir != MF_GUIDE_DIR_NONE) {
        mf_hud_input_t gin = in;
        gin.sharp_on = (sharp_on && mf_meter.valid) ? 1u : 0u;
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
    mf_hud_input_t gin = mf_cached_in;
    gin.sharp_on = (mf_cached_in.sharp_on && mf_meter.valid) ? 1u : 0u;
    return mf_hud_compose_guide_sprite(&gin, &mf_cached_snap, buf, cap, out_rect, out_bytes);
}

int z8_mf_confirm_overlay_compose_sharp(uint32_t vw, uint32_t vh, uint8_t *buf, uint32_t cap,
                                        uint16_t out_rect[4], uint32_t *out_bytes)
{
    if (!mf_last_sharp_tok || vw != mf_cached_in.screen_w || vh != mf_cached_in.screen_h) {
        return 0;
    }
    return mf_hud_compose_sharp_sprite(&mf_cached_in, &mf_meter, buf, cap, out_rect, out_bytes);
}
