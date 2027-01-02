/* SPDX-License-Identifier: GPL-3.0-only
 * Pure scalar C11 Q8 focus distance formatting and Group 65 anchor layout.
 */
#include "fd_format.h"
#include "fd_abi.h"

static uint16_t clamp_u16(int32_t v, int32_t lo, int32_t hi)
{
    if (v < lo) return (uint16_t)lo;
    if (v > hi) return (uint16_t)hi;
    return (uint16_t)v;
}

void fd_format_distance_q8(uint32_t dist_q8, uint8_t unit_mode, fd_reading_t *out)
{
    (void)unit_mode;
    if (!out) return;
    out->valid = 0u;
    out->is_infinity = 0u;
    out->cm = 0u;
    out->text[0] = '\0';

    if (dist_q8 == 0u) return;

    out->valid = 1u;
    if (dist_q8 == Z8_FD_INFINITY_Q8) {
        out->is_infinity = 1u;
        out->text[0] = 'I';
        out->text[1] = 'N';
        out->text[2] = 'F';
        out->text[3] = '\0';
        return;
    }

    /* 64-bit intermediate avoids overflow even at 0x658C00 (25996.00 m). */
    uint32_t cm = (uint32_t)(((uint64_t)dist_q8 * 100u + 128u) >> 8);
    out->cm = cm;

    uint32_t meters = cm / 100u;
    uint32_t frac = cm % 100u;

    char rev[10];
    uint32_t rlen = 0u;
    if (meters == 0u) {
        rev[rlen++] = '0';
    } else {
        uint32_t tmp = meters;
        while (tmp > 0u && rlen < 8u) {
            rev[rlen++] = (char)('0' + (tmp % 10u));
            tmp /= 10u;
        }
    }

    uint32_t pos = 0u;
    while (rlen > 0u && pos < 10u) {
        out->text[pos++] = rev[--rlen];
    }
    out->text[pos++] = '.';
    out->text[pos++] = (char)('0' + (frac / 10u));
    out->text[pos++] = (char)('0' + (frac % 10u));
    out->text[pos++] = ' ';
    out->text[pos++] = 'm';
    out->text[pos] = '\0';
}

void fd_compute_anchor(const fd_scale_state_t *st, uint8_t is_infinity, fd_anchor_t *out)
{
    if (!st || !out) return;
    out->visible = 0u;
    out->x = 0u;
    out->y = 0u;
    out->w = 0u;
    out->h = 0u;

    /* Must have Focus Distance Bar active and Power Zoom Bar inactive. */
    if (!st->focus_bar_active || st->power_zoom_active) return;

    uint16_t sw = st->screen_w ? st->screen_w : (st->is_evf ? 1280u : 720u);
    uint16_t sh = st->screen_h ? st->screen_h : (st->is_evf ? 960u : 480u);

    /* Disassembly-verified Group 65 j=4 bar rects:
     * LCD logical (720x480): L=(246, 366, 474, 388), P=(126, 606, 354, 628)
     * EVF photo (1280x960):  L=(458, 736, 822, 764), P=(298, 1078, 662, 1106)
     * EVF video (1280x960):  L=(458, 664, 822, 692), P=(298, 1012, 662, 1040) */
    uint32_t ref_w = st->is_evf ? 1280u : 720u;
    uint32_t ref_h = st->is_evf ? 960u : 480u;
    uint32_t bar_l, bar_t, bar_r;
    if (st->is_evf) {
        bar_l = 458u;
        bar_r = 822u;
        bar_t = st->is_video ? 664u : 736u;
    } else {
        bar_l = 246u;
        bar_r = 474u;
        bar_t = 366u;
    }

    /* Scale reference bar coordinates to actual display backing viewport */
    uint32_t sl = (bar_l * (uint32_t)sw + (ref_w >> 1)) / ref_w;
    uint32_t sr = (bar_r * (uint32_t)sw + (ref_w >> 1)) / ref_w;
    uint32_t st_y = (bar_t * (uint32_t)sh + (ref_h >> 1)) / ref_h;

    uint16_t gap = st->is_evf ? 8u : 6u;
    uint16_t pill_w = is_infinity ? (st->is_evf ? 56u : 40u) : (st->is_evf ? 176u : 120u);
    uint16_t pill_h = st->is_evf ? 38u : 26u;
    if (pill_w > sw) pill_w = sw;
    if (pill_h > sh) pill_h = sh;

    int32_t cx = (int32_t)((sl + sr) >> 1);
    int32_t px = cx - (int32_t)(pill_w >> 1);
    int32_t py = (int32_t)st_y - (int32_t)gap - (int32_t)pill_h;

    if (st->portrait_rot != 0u) {
        /* Map into rotated 9:16 portrait layout while staying inside viewport bounds */
        int32_t rcx = px + (int32_t)(pill_w >> 1);
        int32_t rcy = py + (int32_t)(pill_h >> 1);
        int32_t ncx, ncy;
        if (st->portrait_rot == 1u) {
            ncx = (int32_t)sw - (rcy * (int32_t)sw) / (int32_t)sh;
            ncy = (rcx * (int32_t)sh) / (int32_t)sw;
        } else {
            ncx = (rcy * (int32_t)sw) / (int32_t)sh;
            ncy = (int32_t)sh - (rcx * (int32_t)sh) / (int32_t)sw;
        }
        px = ncx - (int32_t)(pill_w >> 1);
        py = ncy - (int32_t)(pill_h >> 1);
    }

    out->x = clamp_u16(px, 0, (int32_t)sw - (int32_t)pill_w);
    out->y = clamp_u16(py, 0, (int32_t)sh - (int32_t)pill_h);
    out->w = pill_w;
    out->h = pill_h;
    out->visible = 1u;
}
