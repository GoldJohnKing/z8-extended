/* SPDX-License-Identifier: GPL-3.0-only
 * Nikon Z8 (C 3.11 / Pure-EL1)
 * modules/focus-distance ABI and disassembly-verified firmware addresses.
 */
#ifndef Z8_FD_ABI_H
#define Z8_FD_ABI_H

#include <stdint.h>

/* Disassembly-verified Z8 C 3.11 focus distance helper:
 * Queries prop 0x157 (lens type), then prop 0x117 (electronic Z) or 0x1E7/0x1F4 (FTZ).
 * Returns Q8 meters (1/256 m), 0 when unavailable / non-CPU, or 0x7FFFFFFF for infinity. */
#define Z8_FN_GET_FOCUS_DIST_Q8_VA    UINT64_C(0x40E3F35C)
#define Z8_FD_INFINITY_Q8             UINT32_C(0x7FFFFFFF)

/* Widget Group 65 (0x42AE79A0[65] -> 0x0A0282F348, n=21 controls, stride 0x50 B) */
#define Z8_DRAM_DIST_SCALE_CTRLS_VA   UINT64_C(0x0A02838D88)
#define Z8_DIST_SCALE_CTRL_STRIDE     0x50u
#define Z8_DIST_SCALE_OFF_ACTIVE      0x01u /* uint8_t: 1 = active */
#define Z8_DIST_SCALE_OFF_OBJ_PTR     0x40u /* void *: live GUI object ptr */
#define Z8_DIST_SCALE_OBJ_OFF_VIS     0x28u /* uint32_t: non-zero when visible */

/* Disassembly-verified Group 65 control index ranges:
 * j = 4..7  : Focus Distance Bar (LCD L/P, EVF photo L/P, EVF video L/P)
 * j = 14..17: Power Zoom Bar (must be excluded) */
#define Z8_DIST_BAR_IDX_BEGIN         4u
#define Z8_DIST_BAR_IDX_END           7u
#define Z8_PZOOM_BAR_IDX_BEGIN        14u
#define Z8_PZOOM_BAR_IDX_END          17u

/* Camera pose & movie mode DRAM flags */
#define Z8_DRAM_FD_POSE_VA            UINT64_C(0x0A03BC8004)
#define Z8_DRAM_FD_MOVIE_MODE_VA      UINT64_C(0x0A03D7C94C) /* uint32_t: 0=photo, !=0=movie */

/* ZFD1 persistent config byte indices (0 = stock) */
enum {
    FD_CFG_MASTER    = 0u,
    FD_CFG_UNIT_MODE = 1u,
    FD_CFG_COUNT     = 2u
};

void     fd_apply(const uint8_t *values);
void     fd_resume(void);
void     fd_shutdown(void);

/* Shared LiveView overlay exports consumed by core/runtime/media/overlay.inc */
uint32_t z8_focus_distance_overlay_built(void);
uint32_t z8_focus_distance_overlay_poll(uint32_t vw, uint32_t vh);
int      z8_focus_distance_overlay_compose(uint32_t vw, uint32_t vh, uint8_t *buf, uint32_t cap,
                                           uint16_t out_rect[4], uint32_t *out_bytes);

#endif /* Z8_FD_ABI_H */
