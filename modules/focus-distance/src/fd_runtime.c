/* SPDX-License-Identifier: GPL-3.0-only
 * EL1 overlay producer for modules/focus-distance.
 * Runs exclusively on the shared LiveView UI worker thread (overlay.inc, prio 31).
 * Never attaches an independent FxNativeDisplay or touches gui_mutex from GUI events.
 */
#include <stddef.h>
#include <stdint.h>

#include "fd_abi.h"
#include "fd_format.h"
#include "fd_hud.h"

#ifndef V71R7_HOST_TEST
#include "z8_features.h"
#else
typedef struct {
    uint32_t system_ready;
    uint32_t now_ms;
    uint8_t  focus_bar_vis;
    uint8_t  power_zoom_vis;
    uint32_t dist_q8;
    uint8_t  is_video;
    uint8_t  cam_pose;
} fd_runtime_host_env_t;
extern fd_runtime_host_env_t fd_runtime_host_env;
#endif

#define FD_HUD_THROTTLE_MS   33u    /* <= 30 Hz redraw ceiling */

static uint8_t      fd_cfg[FD_CFG_COUNT];
static uint32_t     fd_shutdown_flag;
static fd_reading_t fd_cached_reading;
static fd_anchor_t  fd_cached_anchor;
static uint16_t     fd_cached_vw;
static uint16_t     fd_cached_vh;
static uint8_t      fd_cached_evf;
static uint32_t     fd_last_poll_ms;
static uint32_t     fd_last_tok;
static uint8_t      fd_has_poll;

static uint32_t fd_now_ms(void)
{
#if defined(__aarch64__) && !defined(V71R7_HOST_TEST)
    uint64_t t = 0u, f = 0u;
    __asm__ volatile("isb; mrs %0, cntpct_el0; mrs %1, cntfrq_el0"
                     : "=r"(t), "=r"(f) :: "memory");
    if (f == 0u) return 0u;
    return (uint32_t)((t / f) * 1000u + ((t % f) * 1000u) / f);
#else
    return fd_runtime_host_env.now_ms;
#endif
}

static int fd_system_ready(void)
{
#ifndef V71R7_HOST_TEST
    return z8_system_state() == Z8_SYSTEM_READY;
#else
    return fd_runtime_host_env.system_ready != 0u;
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
}

void fd_shutdown(void)
{
    __atomic_store_n(&fd_shutdown_flag, 1u, __ATOMIC_RELEASE);
}

void fd_resume(void)
{
    __atomic_store_n(&fd_shutdown_flag, 0u, __ATOMIC_RELEASE);
}

uint32_t z8_focus_distance_overlay_built(void)
{
    return UINT32_C(0x5A464431); /* 'ZFD1': distinct non-zero constant prevents ICF folding */
}

#ifndef V71R7_HOST_TEST
static uint8_t fd_ctrl_range_visible(uint32_t idx_begin, uint32_t idx_end)
{
    const uint8_t *base = (const uint8_t *)(uintptr_t)Z8_DRAM_DIST_SCALE_CTRLS_VA;
    for (uint32_t j = idx_begin; j <= idx_end; ++j) {
        const volatile uint8_t *ctrl = base + (uintptr_t)(j * Z8_DIST_SCALE_CTRL_STRIDE);
        if (ctrl[Z8_DIST_SCALE_OFF_ACTIVE] == 0u) continue;
        uint64_t obj = *(const volatile uint64_t *)(ctrl + Z8_DIST_SCALE_OFF_OBJ_PTR);
        if ((obj & 7u) != 0u) continue;
        if (obj < UINT64_C(0x0A00000000) || obj > UINT64_C(0x0A40000000) - 0x30u) continue;
        uint32_t vis = *(const volatile uint32_t *)(uintptr_t)(obj + Z8_DIST_SCALE_OBJ_OFF_VIS);
        if (vis != 0u) return 1u;
    }
    return 0u;
}
#endif

uint32_t z8_focus_distance_overlay_poll(uint32_t vw, uint32_t vh)
{
    if (vw == 0u || vh == 0u || vw > 4096u || vh > 4096u) {
        fd_last_tok = 0u;
        fd_has_poll = 0u;
        return 0u;
    }

    if (!fd_system_ready() ||
        __atomic_load_n(&fd_shutdown_flag, __ATOMIC_ACQUIRE) != 0u ||
        !__atomic_load_n(&fd_cfg[FD_CFG_MASTER], __ATOMIC_ACQUIRE)) {
        fd_last_tok = 0u;
        fd_has_poll = 0u;
        return 0u;
    }

    uint32_t now_ms = fd_now_ms();
    if (fd_has_poll &&
        fd_cached_vw == (uint16_t)vw && fd_cached_vh == (uint16_t)vh &&
        (uint32_t)(now_ms - fd_last_poll_ms) < FD_HUD_THROTTLE_MS) {
        return fd_last_tok;
    }
    fd_last_poll_ms = now_ms;
    fd_cached_vw = (uint16_t)vw;
    fd_cached_vh = (uint16_t)vh;
    fd_has_poll = 1u;

#ifndef V71R7_HOST_TEST
    uint8_t pzoom = fd_ctrl_range_visible(Z8_PZOOM_BAR_IDX_BEGIN, Z8_PZOOM_BAR_IDX_END);
    uint8_t fbar  = fd_ctrl_range_visible(Z8_DIST_BAR_IDX_BEGIN, Z8_DIST_BAR_IDX_END);
#else
    uint8_t pzoom = fd_runtime_host_env.power_zoom_vis;
    uint8_t fbar  = fd_runtime_host_env.focus_bar_vis;
#endif
    if (!fbar || pzoom) {
        fd_last_tok = 0u;
        return 0u;
    }

#ifndef V71R7_HOST_TEST
    uint32_t dist_q8 = ((uint32_t (*)(void))(uintptr_t)Z8_FN_GET_FOCUS_DIST_Q8_VA)();
    uint8_t  is_video = (*(const volatile uint32_t *)(uintptr_t)Z8_DRAM_FD_MOVIE_MODE_VA) ? 1u : 0u;
    uint32_t pose_raw = (*(const volatile uint32_t *)(uintptr_t)Z8_DRAM_FD_POSE_VA) & 0xFFu;
    uint8_t  cam_pose = (pose_raw == 1u) ? 1u : ((pose_raw == 2u || pose_raw == 3u) ? 2u : 0u);
#else
    uint32_t dist_q8  = fd_runtime_host_env.dist_q8;
    uint8_t  is_video = fd_runtime_host_env.is_video;
    uint8_t  cam_pose = fd_runtime_host_env.cam_pose;
#endif

    fd_reading_t reading;
    uint8_t unit_mode = __atomic_load_n(&fd_cfg[FD_CFG_UNIT_MODE], __ATOMIC_ACQUIRE);
    fd_format_distance_q8(dist_q8, unit_mode, &reading);
    if (!reading.valid) {
        fd_last_tok = 0u;
        return 0u;
    }

    uint8_t is_evf = (vw >= 1200u || vh >= 1200u) ? 1u : 0u;
    fd_scale_state_t st;
    st.focus_bar_active  = 1u;
    st.power_zoom_active = 0u;
    st.is_evf            = is_evf;
    st.is_video          = is_video;
    st.portrait_rot      = cam_pose;
    st.screen_w          = (uint16_t)vw;
    st.screen_h          = (uint16_t)vh;

    fd_anchor_t anchor;
    fd_compute_anchor(&st, reading.is_infinity, &anchor);
    if (!anchor.visible) {
        fd_last_tok = 0u;
        return 0u;
    }

    fd_cached_reading = reading;
    fd_cached_anchor  = anchor;
    fd_cached_evf     = is_evf;
    fd_last_tok       = fd_hud_dirty_hash(&reading, &anchor) | 1u;
    return fd_last_tok;
}

int z8_focus_distance_overlay_compose(uint32_t vw, uint32_t vh, uint8_t *buf, uint32_t cap,
                                      uint16_t out_rect[4], uint32_t *out_bytes)
{
    if (!fd_last_tok || vw != fd_cached_vw || vh != fd_cached_vh) {
        return 0;
    }
    return fd_hud_compose_pill_sprite(&fd_cached_reading, &fd_cached_anchor,
                                      (uint16_t)vw, (uint16_t)vh, fd_cached_evf,
                                      buf, cap, out_rect, out_bytes);
}
