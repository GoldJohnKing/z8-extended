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
#define Z8_DIST_SCALE_OBJ_OFF_VIS     0x28u /* uint8_t: GUI object visible */

/* Control indices within Widget Group 65 */
#define Z8_DIST_BAR_IDX_BEGIN         4u
#define Z8_DIST_BAR_IDX_END           8u    /* j = 4..7: Focus Distance Bar */
#define Z8_PZOOM_BAR_IDX_BEGIN        14u
#define Z8_PZOOM_BAR_IDX_END          18u   /* j = 14..17: Power Zoom Bar (must exclude) */

/* Video mode flag (0 = photo, != 0 = movie) & camera orientation pose */
#define Z8_DRAM_FD_MOVIE_MODE_VA      UINT64_C(0x0A03D7C94C)
#define Z8_DRAM_FD_POSE_VA            UINT64_C(0x0A03BC8004)

/* ZFD1 config byte indices (0 = stock) */
enum {
    FD_CFG_MASTER = 0u,
    FD_CFG_UNIT   = 1u, /* 0 = Meters, 1 = Feet (reserved) */
    FD_CFG_COUNT  = 2u
};

#endif /* Z8_FD_ABI_H */
