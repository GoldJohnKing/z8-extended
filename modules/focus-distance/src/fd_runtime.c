/* SPDX-License-Identifier: GPL-3.0-only
 * EL1 runtime loop for modules/focus-distance (events.tick + events.shutdown).
 * Draws exact meters / infinity directly above the stock focus distance bar
 * on electronic Z and FTZ lenses, immediately detaching on timeout or Power Zoom.
 */
#include <stddef.h>
#include <stdint.h>

#include "fd_abi.h"
#include "fd_format.h"
#include "fd_hud.h"
#include "z8_display_vg.h"

#ifndef V71R7_HOST_TEST
#include "z8_nf_shared.h"
#endif

#define FD_HUD_THROTTLE_MS   33u    /* <= 30 Hz redraw ceiling */
#define FD_HUD_CMD_CAP       8u
#define FD_HUD_DATA_CAP      28672u /* fits 176x38x4 = 26,752 B EVF pill + header */

static uint8_t             fd_cfg[FD_CFG_COUNT];
static FxNativeDisplay     fd_disp;
static FxScene             fd_scene;
static FxSceneCommand      fd_cmds[FD_HUD_CMD_CAP];
static _Alignas(8) uint8_t fd_img_data[FD_HUD_DATA_CAP];
static uint32_t            fd_last_tick_ms;
static uint32_t            fd_last_hash;
static uint8_t             fd_has_hash;

static void fd_detach_overlay(void)
{
    if (fd_disp.attached) {
        fx_native_display_detach(&fd_disp);
    }
    fd_has_hash = 0u;
    fd_last_hash = 0u;
}

static uint32_t fd_now_ms(void)
{
#if defined(__aarch64__) && !defined(V71R7_HOST_TEST)
    uint64_t t = 0u, f = 0u;
    __asm__ volatile("isb; mrs %0, cntpct_el0; mrs %1, cntfrq_el0"
                     : "=r"(t), "=r"(f) :: "memory");
    if (f == 0u) return 0u;
    return (uint32_t)((t / f) * 1000u + ((t % f) * 1000u) / f);
#else
    return 0u;
#endif
}

void fd_apply(const uint8_t *values)
{
    if (values) {
        for (uint32_t i = 0u; i < FD_CFG_COUNT; ++i) {
            __atomic_store_n(&fd_cfg[i], values[i], __ATOMIC_RELEASE);
        }
    } else {
        for (uint32_t i = 0u; i < FD_CFG_COUNT; ++i) {
            __atomic_store_n(&fd_cfg[i], 0u, __ATOMIC_RELEASE);
        }
    }
    if (!__atomic_load_n(&fd_cfg[FD_CFG_MASTER], __ATOMIC_ACQUIRE)) {
        fd_detach_overlay();
    }
}

void fd_shutdown(void)
{
    __atomic_store_n(&fd_cfg[FD_CFG_MASTER], 0u, __ATOMIC_RELEASE);
    fd_detach_overlay();
}

#ifndef V71R7_HOST_TEST
static uint8_t fd_ctrl_range_visible(uint32_t idx_begin, uint32_t idx_end)
{
    uint64_t base = Z8_DRAM_DIST_SCALE_CTRLS_VA;
    for (uint32_t j = idx_begin; j < idx_end; ++j) {
        const volatile uint8_t *ctrl =
            (const volatile uint8_t *)(uintptr_t)(base + (uint64_t)j * Z8_DIST_SCALE_CTRL_STRIDE);
        if (ctrl[Z8_DIST_SCALE_OFF_ACTIVE] != 0u) {
            uint64_t obj = *(const volatile uint64_t *)(uintptr_t)(ctrl + Z8_DIST_SCALE_OFF_OBJ_PTR);
            if (obj >= UINT64_C(0x0A00000000) && obj < UINT64_C(0x0A40000000)) {
                const volatile uint8_t *op = (const volatile uint8_t *)(uintptr_t)obj;
                if (op[Z8_DIST_SCALE_OBJ_OFF_VIS] != 0u) {
                    return 1u;
                }
            }
        }
    }
    return 0u;
}
#endif

void fd_tick(void)
{
#ifndef V71R7_HOST_TEST
    if (z8_nf_is_safe_bypass() || !__atomic_load_n(&fd_cfg[FD_CFG_MASTER], __ATOMIC_ACQUIRE)) {
        fd_detach_overlay();
        return;
    }

    FxNativeView view = fx_native_current_view();
    if (view.id != fx_native_display_profile.shooting_view_id) {
        fd_detach_overlay();
        return;
    }

    uint32_t now_ms = fd_now_ms();
    if (fd_last_tick_ms != 0u && (uint32_t)(now_ms - fd_last_tick_ms) < FD_HUD_THROTTLE_MS) {
        return;
    }
    fd_last_tick_ms = now_ms;

    uint8_t pzoom = fd_ctrl_range_visible(Z8_PZOOM_BAR_IDX_BEGIN, Z8_PZOOM_BAR_IDX_END);
    uint8_t fbar  = fd_ctrl_range_visible(Z8_DIST_BAR_IDX_BEGIN, Z8_DIST_BAR_IDX_END);
    if (!fbar || pzoom) {
        fd_detach_overlay();
        return;
    }

    uint32_t dist_q8 = ((uint32_t (*)(void))(uintptr_t)Z8_FN_GET_FOCUS_DIST_Q8_VA)();
    fd_reading_t reading;
    fd_format_distance_q8(dist_q8, __atomic_load_n(&fd_cfg[FD_CFG_UNIT], __ATOMIC_ACQUIRE), &reading);
    if (!reading.valid) {
        fd_detach_overlay();
        return;
    }

    if (fd_disp.attached && !fx_native_display_is_current(&fd_disp)) {
        fd_detach_overlay();
    }

    uint16_t sw = fd_disp.attached && fd_disp.width ? (uint16_t)fd_disp.width : 1024u;
    uint16_t sh = fd_disp.attached && fd_disp.height ? (uint16_t)fd_disp.height : 682u;
    uint8_t is_evf = (sw >= 1200u) ? 1u : 0u;
    uint8_t is_video = (*(const volatile uint32_t *)(uintptr_t)Z8_DRAM_FD_MOVIE_MODE_VA != 0u) ? 1u : 0u;
    uint32_t pose = *(const volatile uint32_t *)(uintptr_t)Z8_DRAM_FD_POSE_VA & 0xFFu;
    uint8_t rot = (pose == 1u) ? 1u : ((pose == 2u || pose == 3u) ? 2u : 0u);

    fd_scale_state_t st = {
        .focus_bar_active = fbar, .power_zoom_active = pzoom,
        .is_evf = is_evf, .is_video = is_video, .portrait_rot = rot,
        .screen_w = sw, .screen_h = sh
    };
    fd_anchor_t anchor;
    fd_compute_anchor(&st, reading.is_infinity, &anchor);
    if (!anchor.visible) {
        fd_detach_overlay();
        return;
    }

    uint32_t h = fd_hud_dirty_hash(&reading, &anchor);
    if (fd_disp.attached && fd_has_hash && h == fd_last_hash) {
        return;
    }

    if (!fd_disp.attached) {
        fd_disp.exact_colors = FX_NATIVE_EXACT_COLORS;
        fd_cmds[0] = (FxSceneCommand){ FX_SCENE_CLEAR, FX_SCENE_KEEP, 0u, 0u, 0u, 0u };
        fd_scene.width = sw;
        fd_scene.height = sh;
        fd_scene.capacity = FD_HUD_CMD_CAP;
        fd_scene.count = 1u;
        fd_scene.commands = fd_cmds;
        fd_scene.data = fd_img_data;
        fd_scene.data_bytes = 0u;
        fd_scene.data_capacity = FD_HUD_DATA_CAP;
        if (fx_native_display_attach_global(&fd_disp, &fd_scene) != FX_OK) {
            return;
        }
        st.screen_w = (uint16_t)fd_disp.width;
        st.screen_h = (uint16_t)fd_disp.height;
        st.is_evf = (st.screen_w >= 1200u) ? 1u : 0u;
        fd_compute_anchor(&st, reading.is_infinity, &anchor);
        if (!anchor.visible) {
            fd_detach_overlay();
            return;
        }
        h = fd_hud_dirty_hash(&reading, &anchor);
    }

    if (!fd_hud_build_scene(&reading, &anchor, st.screen_w, st.screen_h, st.is_evf,
                            &fd_scene, fd_cmds, FD_HUD_CMD_CAP, fd_img_data, FD_HUD_DATA_CAP)) {
        fd_detach_overlay();
        return;
    }

    if (fx_native_display_present(&fd_disp, &fd_scene) == FX_OK) {
        fd_last_hash = h;
        fd_has_hash = 1u;
    }
#endif
}
