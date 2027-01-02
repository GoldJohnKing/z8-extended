/* SPDX-License-Identifier: GPL-3.0-only
 * Nikon Z8 (C 3.11 / Pure-EL1)
 * modules/mf-confirm ABI and disassembly-verified firmware addresses.
 */
#ifndef Z8_MF_CONFIRM_ABI_H
#define Z8_MF_CONFIRM_ABI_H

#include <stdint.h>

/* Disassembly-verified Nikon Z8 C 3.11 hook & stock function VAs (BASE = 0x40160000) */
#define Z8_MF_THRESH_SITE_VA          UINT64_C(0x40E107BC) /* cbnz w10, 0x40E10820 (0x3500032A) */
#define Z8_MF_THRESH_TAKEN_VA         UINT64_C(0x40E10820)
#define Z8_MF_THRESH_NEXT_VA          UINT64_C(0x40E107C0)

#define Z8_MF_ADMIT_FN_VA             UINT64_C(0x40DEFC30) /* get_prop(0x157) */
#define Z8_MF_ADMIT_CALL_1_VA         UINT64_C(0x40DAC0C8) /* bl 0x40DEFC30 (0x94010EDA) */
#define Z8_MF_ADMIT_CALL_2_VA         UINT64_C(0x40DAC0D0) /* bl 0x40DEFC30 (0x94010ED8) */
#define Z8_MF_ADMIT_CALL_3_VA         UINT64_C(0x40DAC6A4) /* bl 0x40DEFC30 (0x94010D63) */
#define Z8_MF_PLANE3_BOX_SITE_VA      UINT64_C(0x40380A9C) /* b  0x4038171C (0x14000320) */

/* Disassembly-verified Nikon Z8 C 3.11 DRAM state VAs */
#define Z8_DRAM_MF_MODE_VA            UINT64_C(0x0A038FBC58) /* uint32_t: 0=MF, !=0=AF          */
#define Z8_DRAM_NONCPU_LENS_VA        UINT64_C(0x0A038FBC74) /* uint32_t: 0=non-CPU, 1=F, 2/3=Z */
#define Z8_DRAM_MF_DIR_RAW_VA         UINT64_C(0x0A038FBEDC) /* uint32_t: 0=NONE,1=OK,2=+,3=-,4=BLINK */
#define Z8_DRAM_MF_IN_FOCUS_VA        UINT64_C(0x0A037DBED0) /* uint8_t:  1=IN_FOCUS, 0=unlocked */
#define Z8_DRAM_MF_DEFOCUS_SIGNED_VA  UINT64_C(0x0A037DBED8) /* int32_t:  signed PDAF defocus    */
#define Z8_DRAM_MF_THRESH_VA          UINT64_C(0x0A037DBCDC) /* int32_t:  stock in-focus thresh  */

/* User focus-point grid XY (int16_t[2]: gx in 0..36, gy in 0..24) verified in z8_af_b1_abi.h */
#define Z8_DRAM_MF_SS_STATE_VA        UINT64_C(0x0A04842B00)
#define Z8_DRAM_MF_AF_GRID_XY_VA      (Z8_DRAM_MF_SS_STATE_VA + 0x8830ULL)

/* Orientation & Layer 0 pool tap VAs */
#define Z8_DRAM_MF_POSE_VA            UINT64_C(0x0A03BC8004)
#define Z8_FN_MF_UI_ORIENT_VA         UINT64_C(0x4038D59C)

/* Invalid signed PDAF defocus sentinel (initialized at 0x40E11A78) */
#define Z8_MF_DEFOCUS_INVALID         INT32_C(0x7FFFFFFF)

/* Raw 5-state direction values written by 0x40E11F70 */
enum {
    Z8_MF_RAW_NONE     = 0u,
    Z8_MF_RAW_IN_FOCUS = 1u,
    Z8_MF_RAW_POS      = 2u,
    Z8_MF_RAW_NEG      = 3u,
    Z8_MF_RAW_BLINK    = 4u
};

/* ZMF1 persistent config byte indices (0 = stock) */
enum {
    MF_CFG_MASTER    = 0u,
    MF_CFG_GUIDE     = 1u,
    MF_CFG_SHARP     = 2u,
    MF_CFG_RING_DIR  = 3u,
    MF_CFG_NR_ALWAYS = 4u,
    MF_CFG_COUNT     = 5u
};

/* Exported Trap Focus state values */
enum {
    MF_TRAP_UNKNOWN   = 0u,
    MF_TRAP_DEFOCUSED = 1u,
    MF_TRAP_CONFIRMED = 2u
};

#define MF_TRAP_DEFOCUS_DEBOUNCE_MS   150u

typedef struct {
    uint32_t enabled;
    uint32_t shutdown;
    uint32_t qualify_state;
    uint64_t gate_calls;
    uint64_t gate_accept;
    uint64_t threshold_accept;
    uint32_t last_mode;
    uint32_t last_lens;
    uint32_t last_dir_raw;
    uint64_t trap_packed;      /* ((uint64_t)state << 32) | change_ms */
    uint32_t defocus_since_ms;
} mf_confirm_gate_t;

extern uint32_t mf_confirm_enabled_flag;
extern mf_confirm_gate_t mf_confirm_gate_state;
#ifdef V71R7_HOST_TEST
extern uint32_t mf_confirm_host_now_ms;
#endif

uint32_t mf_confirm_admit_step(mf_confirm_gate_t *g, uint32_t orig_ret,
                               uint32_t mf_mode, uint32_t lens_type,
                               uint32_t dir_raw, uint32_t now_ms);
uint32_t mf_confirm_thresh_should_allow(mf_confirm_gate_t *g, uint32_t w10_lens,
                                        uint32_t x8_mode);
void     mf_confirm_update_trap_state(mf_confirm_gate_t *g, uint8_t in_focus,
                                      uint32_t dir_raw, uint32_t now_ms);
uint8_t  z8_mf_confirm_get_state(uint32_t *out_age_ms);
void     mf_confirm_apply(const uint8_t *values);
void     mf_confirm_set_shutdown(uint32_t shut);
uint32_t mf_confirm_is_shutdown(void);
uint8_t  mf_confirm_get_cfg(uint32_t idx);
uint32_t mf_confirm_admit_el1_hook(uint32_t orig_ret);
void     mf_confirm_plane3_observe_c(uint32_t dev_mask, const void *af_frame);
uint32_t mf_confirm_now_ms(void);

/* Shared LiveView overlay exports consumed by core/runtime/media/overlay.inc */
uint32_t z8_mf_confirm_overlay_built(void);
uint32_t z8_mf_confirm_overlay_poll(uint32_t vw, uint32_t vh, uint32_t *out_sharp_status);
int      z8_mf_confirm_overlay_compose_guide(uint32_t vw, uint32_t vh, uint8_t *buf, uint32_t cap,
                                             uint16_t out_rect[4], uint32_t *out_bytes);
int      z8_mf_confirm_overlay_compose_sharp(uint32_t vw, uint32_t vh, uint8_t *buf, uint32_t cap,
                                             uint16_t out_rect[4], uint32_t *out_bytes);

#endif /* Z8_MF_CONFIRM_ABI_H */
