/* SPDX-License-Identifier: GPL-3.0-only
 * EL1 runtime loop for modules/mf-confirm (events.tick + events.shutdown).
 * Runs on the low-priority extension worker thread; never runs on CPU2 prio <= 30.
 */
#include <stddef.h>
#include <stdint.h>

#include "mf_confirm_abi.h"
#include "mf_signal.h"
#include "mf_meter.h"
#include "mf_hud.h"
#include "z8_display_vg.h"

#ifndef V71R7_HOST_TEST
#include "z8_nf_shared.h"
#endif

/* Always-on Layer 0 completed Pool 0 frame tap (core/layer0/v71r7_lut_abi.h) */
#define MF_POOL0_TAP_VA          UINT64_C(0xA11640300)
#define MF_POOL0_TAP_MAGIC       UINT32_C(0x50543050)
#define MF_POOL0_TAP_SLOTS       4u

typedef struct {
    uint64_t seq;
    uint64_t y_norm;
    uint64_t uv_norm;
    uint64_t enq_us;
    uint64_t source_stamp;
    uint16_t width;
    uint16_t height;
    uint16_t y_stride;
    uint16_t uv_stride;
} mf_pool0_slot_t;

typedef struct {
    uint32_t        magic;
    uint32_t        active_route;
    uint64_t        alloc_seq;
    uint64_t        head_seq;
    uint64_t        last_enq_us;
    uint32_t        last_dt_us;
    uint32_t        route_epoch;
    uint32_t        last_wh;
    uint32_t        reserved[5];
    mf_pool0_slot_t slots[MF_POOL0_TAP_SLOTS];
} mf_pool0_tap_t;

#define MF_HUD_THROTTLE_MS       33u  /* <= 30 Hz redraw ceiling for 120 Hz EVF safety */
#define MF_HUD_CMD_CAP           16u
#define MF_HUD_DATA_CAP          20480u

static FxNativeDisplay     mf_disp;
static FxScene             mf_scene;
static FxSceneCommand      mf_cmds[MF_HUD_CMD_CAP];
static _Alignas(8) uint8_t mf_img_data[MF_HUD_DATA_CAP];
static mf_route_b_filter_t mf_filter;
static mf_meter_state_t    mf_meter;
static uint32_t            mf_last_tick_ms;
static uint32_t            mf_last_hash;
static uint8_t             mf_has_hash;

static void mf_detach_overlay(void)
{
    if (mf_disp.attached) {
        fx_native_display_detach(&mf_disp);
    }
    mf_has_hash = 0u;
    mf_last_hash = 0u;
}

static uint8_t mf_read_portrait_rot(void)
{
#ifndef V71R7_HOST_TEST
    uint32_t pose = *(const volatile uint32_t *)(uintptr_t)Z8_DRAM_MF_POSE_VA;
    uint32_t p = pose & 0xFFu;
    if (p == 1u) return 1u;
    if (p == 2u || p == 3u) return 2u;
#endif
    return 0u;
}

static void mf_read_active_af_box_px(uint16_t sw, uint16_t sh,
                                     uint16_t *bx, uint16_t *by,
                                     uint16_t *bw, uint16_t *bh)
{
    uint16_t def_w = sw / 10u;
    uint16_t def_h = sh / 10u;
    if (def_w < 32u) def_w = 32u;
    if (def_h < 32u) def_h = 32u;
    *bx = (uint16_t)((sw - def_w) >> 1);
    *by = (uint16_t)((sh - def_h) >> 1);
    *bw = def_w;
    *bh = def_h;
#ifndef V71R7_HOST_TEST
    const volatile int16_t *q12 = (const volatile int16_t *)(uintptr_t)Z8_DRAM_MF_AF_AREA_Q12_VA;
    int32_t cx = q12[0];
    int32_t cy = q12[1];
    int32_t rw = q12[2];
    int32_t rh = q12[3];
    if (cx > 0 && cx < 4096 && cy > 0 && cy < 4096 && rw > 16 && rw <= 4096 && rh > 16 && rh <= 4096) {
        int32_t pw = (rw * (int32_t)sw) >> 12;
        int32_t ph = (rh * (int32_t)sh) >> 12;
        int32_t px = ((cx * (int32_t)sw) >> 12) - (pw >> 1);
        int32_t py = ((cy * (int32_t)sh) >> 12) - (ph >> 1);
        if (pw < 20) pw = 20;
        if (ph < 20) ph = 20;
        if (px < 0) px = 0;
        if (py < 0) py = 0;
        if (px + pw > (int32_t)sw) px = (int32_t)sw - pw;
        if (py + ph > (int32_t)sh) py = (int32_t)sh - ph;
        *bx = (uint16_t)px;
        *by = (uint16_t)py;
        *bw = (uint16_t)pw;
        *bh = (uint16_t)ph;
    }
#endif
}

static int mf_sample_l0_y_plane(uint16_t box_x, uint16_t box_y,
                                uint16_t box_w, uint16_t box_h,
                                uint16_t screen_w, uint16_t screen_h,
                                uint32_t now_ms)
{
#ifndef V71R7_HOST_TEST
    const volatile mf_pool0_tap_t *tap = (const volatile mf_pool0_tap_t *)(uintptr_t)MF_POOL0_TAP_VA;
    if (tap->magic != MF_POOL0_TAP_MAGIC) return 0;
    uint64_t head = __atomic_load_n(&tap->head_seq, __ATOMIC_ACQUIRE);
    if (head == 0u) return 0;

    const volatile mf_pool0_slot_t *slot = &tap->slots[head & (MF_POOL0_TAP_SLOTS - 1u)];
    uint64_t s1 = __atomic_load_n(&slot->seq, __ATOMIC_ACQUIRE);
    if (s1 == 0u || s1 != head) return 0;
    uint64_t y_va = slot->y_norm;
    uint16_t fw = slot->width;
    uint16_t fh = slot->height;
    uint16_t st = slot->y_stride;
    if (y_va < UINT64_C(0x0A00000000) || y_va >= UINT64_C(0x0A40000000)) return 0;
    if (fw < 64u || fh < 64u || fw > 4096u || fh > 4096u || st < fw) return 0;

    uint16_t rx = (uint16_t)(((uint32_t)box_x * (uint32_t)fw) / (screen_w ? screen_w : 1u));
    uint16_t ry = (uint16_t)(((uint32_t)box_y * (uint32_t)fh) / (screen_h ? screen_h : 1u));
    uint16_t rw = (uint16_t)(((uint32_t)box_w * (uint32_t)fw) / (screen_w ? screen_w : 1u));
    uint16_t rh = (uint16_t)(((uint32_t)box_h * (uint32_t)fh) / (screen_h ? screen_h : 1u));
    if (rw < 8u) rw = 8u;
    if (rh < 8u) rh = 8u;

    int updated = mf_meter_step(&mf_meter, (const uint8_t *)(uintptr_t)y_va,
                                fw, fh, st, rx, ry, rw, rh, now_ms);
    uint64_t s2 = __atomic_load_n(&slot->seq, __ATOMIC_ACQUIRE);
    if (s2 != s1) return 0;
    return updated;
#else
    (void)box_x; (void)box_y; (void)box_w; (void)box_h;
    (void)screen_w; (void)screen_h; (void)now_ms;
    return 0;
#endif
}

void mf_confirm_shutdown(void)
{
    __atomic_store_n(&mf_confirm_enabled_flag, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&mf_confirm_gate_state.enabled, 0u, __ATOMIC_RELEASE);
    mf_detach_overlay();
    mf_signal_reset(&mf_filter);
    mf_meter_reset(&mf_meter);
}

void mf_confirm_tick(void)
{
#ifndef V71R7_HOST_TEST
    if (z8_nf_is_safe_bypass() || !mf_confirm_get_cfg(MF_CFG_MASTER)) {
        mf_detach_overlay();
        return;
    }

    uint32_t mf_mode = *(const volatile uint32_t *)(uintptr_t)Z8_DRAM_MF_MODE_VA;
    uint32_t lens_type = *(const volatile uint32_t *)(uintptr_t)Z8_DRAM_NONCPU_LENS_VA;
    if (mf_mode != 0u || lens_type != 0u) {
        mf_confirm_update_trap_state(&mf_confirm_gate_state, 0u, Z8_MF_RAW_NONE, mf_confirm_now_ms());
        mf_detach_overlay();
        return;
    }

    FxNativeView view = fx_native_current_view();
    if (view.id != fx_native_display_profile.shooting_view_id) {
        mf_detach_overlay();
        return;
    }

    uint32_t now_ms = mf_confirm_now_ms();
    if (mf_last_tick_ms != 0u && (uint32_t)(now_ms - mf_last_tick_ms) < MF_HUD_THROTTLE_MS) {
        return;
    }
    mf_last_tick_ms = now_ms;

    uint8_t  in_focus = *(const volatile uint8_t *)(uintptr_t)Z8_DRAM_MF_IN_FOCUS_VA;
    uint32_t dir_raw  = *(const volatile uint32_t *)(uintptr_t)Z8_DRAM_MF_DIR_RAW_VA;
    int32_t  defocus  = *(const volatile int32_t *)(uintptr_t)Z8_DRAM_MF_DEFOCUS_SIGNED_VA;
    int32_t  thresh   = *(const volatile int32_t *)(uintptr_t)Z8_DRAM_MF_THRESH_VA;

    mf_confirm_update_trap_state(&mf_confirm_gate_state, in_focus, dir_raw, now_ms);

    uint8_t guide_on = mf_confirm_get_cfg(MF_CFG_GUIDE);
    uint8_t sharp_on = mf_confirm_get_cfg(MF_CFG_SHARP);
    if (!guide_on && !sharp_on) {
        mf_detach_overlay();
        return;
    }

    if (mf_disp.attached && !fx_native_display_is_current(&mf_disp)) {
        mf_detach_overlay();
    }

    uint16_t sw = mf_disp.attached && mf_disp.width ? (uint16_t)mf_disp.width : 1024u;
    uint16_t sh = mf_disp.attached && mf_disp.height ? (uint16_t)mf_disp.height : 682u;
    uint8_t is_evf = (sw >= 1200u) ? 1u : 0u;

    uint16_t bx, by, bw, bh;
    mf_read_active_af_box_px(sw, sh, &bx, &by, &bw, &bh);

    if (sharp_on) {
        (void)mf_sample_l0_y_plane(bx, by, bw, bh, sw, sh, now_ms);
    }

    mf_guide_snapshot_t snap;
    mf_signal_eval_route_b(&mf_filter, dir_raw, in_focus, defocus, thresh, now_ms, &snap);
    if (!snap.valid && guide_on && sharp_on && mf_meter.valid) {
        mf_signal_eval_route_a(dir_raw, in_focus, mf_meter.smooth, mf_meter.peak, now_ms, &snap);
    }

    mf_hud_input_t in = {
        .screen_w = sw, .screen_h = sh, .is_evf = is_evf,
        .portrait_rot = mf_read_portrait_rot(),
        .box_x = bx, .box_y = by, .box_w = bw, .box_h = bh,
        .guide_on = guide_on, .sharp_on = sharp_on,
        .ring_dir = mf_confirm_get_cfg(MF_CFG_RING_DIR),
        .nr_always = mf_confirm_get_cfg(MF_CFG_NR_ALWAYS)
    };

    if (!((guide_on && snap.valid) || (sharp_on && mf_meter.valid))) {
        mf_detach_overlay();
        return;
    }

    uint32_t h = mf_hud_dirty_hash(&in, &snap, &mf_meter);
    if (mf_disp.attached && mf_has_hash && h == mf_last_hash) {
        return;
    }

    if (!mf_disp.attached) {
        mf_disp.exact_colors = FX_NATIVE_EXACT_COLORS;
        mf_cmds[0] = (FxSceneCommand){ FX_SCENE_CLEAR, FX_SCENE_KEEP, 0u, 0u, 0u, 0u };
        mf_scene.width = sw;
        mf_scene.height = sh;
        mf_scene.capacity = MF_HUD_CMD_CAP;
        mf_scene.count = 1u;
        mf_scene.commands = mf_cmds;
        mf_scene.data = mf_img_data;
        mf_scene.data_bytes = 0u;
        mf_scene.data_capacity = MF_HUD_DATA_CAP;
        if (fx_native_display_attach_global(&mf_disp, &mf_scene) != FX_OK) {
            return;
        }
        in.screen_w = (uint16_t)mf_disp.width;
        in.screen_h = (uint16_t)mf_disp.height;
        in.is_evf = (in.screen_w >= 1200u) ? 1u : 0u;
        mf_read_active_af_box_px(in.screen_w, in.screen_h, &in.box_x, &in.box_y, &in.box_w, &in.box_h);
    }

    if (!mf_hud_build_scene(&in, &snap, &mf_meter, &mf_scene,
                            mf_cmds, MF_HUD_CMD_CAP, mf_img_data, MF_HUD_DATA_CAP)) {
        mf_detach_overlay();
        return;
    }

    if (fx_native_display_present(&mf_disp, &mf_scene) == FX_OK) {
        mf_last_hash = h;
        mf_has_hash = 1u;
    }
#endif
}
