/* SPDX-License-Identifier: GPL-3.0-only
 * Q8 focus distance formatter and Group 65 scale-bar anchor calculator.
 */
#ifndef Z8_FD_FORMAT_H
#define Z8_FD_FORMAT_H

#include <stdint.h>

typedef struct {
    uint8_t  valid;
    uint8_t  is_infinity;
    uint32_t cm;
    char     text[16];
} fd_reading_t;

typedef struct {
    uint8_t  focus_bar_active;
    uint8_t  power_zoom_active;
    uint8_t  is_evf;
    uint8_t  is_video;
    uint8_t  portrait_rot; /* 0 = landscape, 1 = 90 CW, 2 = 270 CW */
    uint16_t screen_w;
    uint16_t screen_h;
} fd_scale_state_t;

typedef struct {
    uint8_t  visible;
    uint16_t x;
    uint16_t y;
    uint16_t w;
    uint16_t h;
} fd_anchor_t;

void fd_format_distance_q8(uint32_t dist_q8, uint8_t unit_mode, fd_reading_t *out);
void fd_compute_anchor(const fd_scale_state_t *st, uint8_t is_infinity, fd_anchor_t *out);

#endif /* Z8_FD_FORMAT_H */
