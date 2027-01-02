/* SPDX-License-Identifier: GPL-3.0-only
 * 3-Arrow Focus Guide, Y-luma Sharpness Bar, and N/R badge layout + sprite/FxScene composer.
 */
#ifndef Z8_MF_HUD_H
#define Z8_MF_HUD_H

#include <stdint.h>
#include "mf_signal.h"
#include "mf_meter.h"
#include "z8_display_scene.h"

#define MF_HUD_GUIDE_W          76u
#define MF_HUD_GUIDE_H          24u
#define MF_HUD_MAX_SPREAD_PX    22u

/* Colors (RGB888) */
#define MF_RGB_IN_FOCUS         0x22C55Eu /* Nikon focus green */
#define MF_RGB_WHITE            0xF8FAFCu /* High-contrast white */
#define MF_RGB_AMBER            0xF59E0Bu /* Directional amber highlight */
#define MF_RGB_OUTLINE          0x080808u /* Dark outline for Focus Guide arrows */
#define MF_RGB_BAR_OUTLINE      0x000000u /* Nikon stock 2 px pure-black outer stroke */
#define MF_RGB_BAR_FILL         0xFFFFFFu /* Nikon stock pure-white U-bracket & fill */
#define MF_RGB_NR_BADGE         0xFFFFFFu /* Nikon stock Font[20] white glyph + 2 px black halo */

typedef struct {
    uint16_t screen_w;
    uint16_t screen_h;
    uint8_t  is_evf;
    uint8_t  portrait_rot; /* Camera pose: 0=landscape, 1=90 CCW, 2=90 CW (applied when screen_w < screen_h) */
    uint16_t box_x;
    uint16_t box_y;
    uint16_t box_w;
    uint16_t box_h;
    uint8_t  guide_on;
    uint8_t  sharp_on;
    uint8_t  ring_dir;     /* 0 = Nikon (N), 1 = Reversed (R) */
    uint8_t  nr_always;    /* 0 = Auto, 1 = Always */
} mf_hud_input_t;

typedef struct {
    uint16_t guide_x;
    uint16_t guide_y;
    uint16_t guide_w;
    uint16_t guide_h;
    uint8_t  guide_flipped;
    uint16_t sharp_x;
    uint16_t sharp_y;
    uint16_t sharp_w;
    uint16_t sharp_h;
    uint16_t sharp_total_w; /* Covers sharpness bar + N/R badge (or standalone N/R pill) */
    uint16_t sharp_total_h;
    uint16_t nr_x;
    uint16_t nr_y;
} mf_hud_layout_t;

/* Optional host-test override for Nikon stock HIF font blob (unused on Z8 target). */
void     mf_hud_set_stock_font_blob(const uint8_t *blob, uint32_t size);
void     mf_hud_project_af_box(int16_t cx_q12, int16_t cy_q12, int16_t w_q12, int16_t h_q12,
                               uint16_t vw, uint16_t vh, uint8_t cam_pose,
                               uint16_t *out_x, uint16_t *out_y,
                               uint16_t *out_w, uint16_t *out_h);
void     mf_hud_compute_layout(const mf_hud_input_t *in, mf_hud_layout_t *out);
uint32_t mf_hud_dirty_hash(const mf_hud_input_t *in,
                           const mf_guide_snapshot_t *snap,
                           const mf_meter_state_t *meter);
int      mf_hud_compose_guide_sprite(const mf_hud_input_t *in,
                                     const mf_guide_snapshot_t *snap,
                                     uint8_t *buf, uint32_t cap,
                                     uint16_t out_rect[4], uint32_t *out_bytes);
int      mf_hud_compose_sharp_sprite(const mf_hud_input_t *in,
                                     const mf_meter_state_t *meter,
                                     uint8_t *buf, uint32_t cap,
                                     uint16_t out_rect[4], uint32_t *out_bytes);
int      mf_hud_build_scene(const mf_hud_input_t *in,
                            const mf_guide_snapshot_t *snap,
                            const mf_meter_state_t *meter,
                            FxScene *scene,
                            FxSceneCommand *cmds, uint32_t cmd_cap,
                            uint8_t *data_buf, uint32_t data_cap);

#endif /* Z8_MF_HUD_H */
