/* SPDX-License-Identifier: GPL-3.0-only
 * Focus distance RGBA8 pill and infinity glyph sprite/FxScene composer.
 */
#ifndef Z8_FD_HUD_H
#define Z8_FD_HUD_H

#include <stdint.h>
#include "fd_format.h"
#include "z8_display_scene.h"

#define FD_RGB_BG       0x101010u /* Dark semi-transparent backdrop */
#define FD_RGB_FG       0xFFFFFFu /* Crisp white digits and infinity glyph */

uint32_t fd_hud_dirty_hash(const fd_reading_t *reading, const fd_anchor_t *anchor);
int      fd_hud_compose_pill_sprite(const fd_reading_t *reading, const fd_anchor_t *anchor,
                                    uint16_t screen_w, uint16_t screen_h, uint8_t is_evf,
                                    uint8_t *buf, uint32_t cap,
                                    uint16_t out_rect[4], uint32_t *out_bytes);
int      fd_hud_build_scene(const fd_reading_t *reading, const fd_anchor_t *anchor,
                            uint16_t screen_w, uint16_t screen_h, uint8_t is_evf,
                            FxScene *scene, FxSceneCommand *cmds, uint32_t cmd_cap,
                            uint8_t *data_buf, uint32_t data_cap);

#endif /* Z8_FD_HUD_H */
