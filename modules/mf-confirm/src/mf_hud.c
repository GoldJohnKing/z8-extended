/* SPDX-License-Identifier: GPL-3.0-only
 * Pure scalar C11 3-Arrow Focus Guide, Y-luma Sharpness Bar, and N/R badge
 * layout engine and RGBA8 FxScene composer.
 */
#include "mf_hud.h"

static uint16_t clamp_u16(int32_t v, int32_t lo, int32_t hi)
{
    if (v < lo) return (uint16_t)lo;
    if (v > hi) return (uint16_t)hi;
    return (uint16_t)v;
}

static void put_rgba(uint8_t *img, uint32_t w, uint32_t h, int32_t x, int32_t y,
                     uint32_t rgb, uint8_t alpha)
{
    if (x < 0 || y < 0 || (uint32_t)x >= w || (uint32_t)y >= h) return;
    uint32_t off = ((uint32_t)y * w + (uint32_t)x) * 4u;
    img[off + 0u] = (uint8_t)((rgb >> 16) & 0xFFu);
    img[off + 1u] = (uint8_t)((rgb >> 8) & 0xFFu);
    img[off + 2u] = (uint8_t)(rgb & 0xFFu);
    img[off + 3u] = alpha;
}

static void draw_tri_down(uint8_t *img, uint32_t w, uint32_t h,
                          int32_t cx, int32_t top_y, int32_t tri_h,
                          uint32_t fill_rgb, uint32_t outline_rgb)
{
    /* 1 px dark outline pass */
    for (int32_t dy = -1; dy <= tri_h; ++dy) {
        int32_t half = (dy < 0) ? tri_h : (tri_h - dy);
        if (half < 0) half = 0;
        for (int32_t dx = -(half + 1); dx <= (half + 1); ++dx) {
            put_rgba(img, w, h, cx + dx, top_y + dy, outline_rgb, 0xE6u);
        }
    }
    /* Solid fill pass */
    for (int32_t dy = 0; dy < tri_h; ++dy) {
        int32_t half = tri_h - 1 - dy;
        for (int32_t dx = -half; dx <= half; ++dx) {
            put_rgba(img, w, h, cx + dx, top_y + dy, fill_rgb, 0xFFu);
        }
    }
}

static void draw_tri_up(uint8_t *img, uint32_t w, uint32_t h,
                        int32_t cx, int32_t top_y, int32_t tri_h,
                        uint32_t fill_rgb, uint32_t outline_rgb)
{
    /* 1 px dark outline pass */
    for (int32_t dy = -1; dy <= tri_h; ++dy) {
        int32_t half = (dy < 0) ? 0 : (dy >= tri_h ? tri_h : dy);
        for (int32_t dx = -(half + 1); dx <= (half + 1); ++dx) {
            put_rgba(img, w, h, cx + dx, top_y + dy, outline_rgb, 0xE6u);
        }
    }
    /* Solid fill pass */
    for (int32_t dy = 0; dy < tri_h; ++dy) {
        int32_t half = dy;
        for (int32_t dx = -half; dx <= half; ++dx) {
            put_rgba(img, w, h, cx + dx, top_y + dy, fill_rgb, 0xFFu);
        }
    }
}

static void transform_rect_portrait(uint8_t rot, uint16_t sw, uint16_t sh,
                                    uint16_t *rx, uint16_t *ry,
                                    uint16_t rw, uint16_t rh)
{
    if (rot == 0u || sw == 0u || sh == 0u) return;
    /* Map logical landscape center into rotated 9:16 coordinate frame while preserving
     * crisp unrotated sprite orientation and strict viewport clamping. */
    int32_t cx = (int32_t)(*rx) + (int32_t)(rw >> 1);
    int32_t cy = (int32_t)(*ry) + (int32_t)(rh >> 1);
    int32_t ncx, ncy;
    if (rot == 1u) {
        ncx = (int32_t)sw - (cy * (int32_t)sw) / (int32_t)sh;
        ncy = (cx * (int32_t)sh) / (int32_t)sw;
    } else {
        ncx = (cy * (int32_t)sw) / (int32_t)sh;
        ncy = (int32_t)sh - (cx * (int32_t)sh) / (int32_t)sw;
    }
    int32_t max_x = (sw > rw) ? (int32_t)(sw - rw) : 0;
    int32_t max_y = (sh > rh) ? (int32_t)(sh - rh) : 0;
    *rx = clamp_u16(ncx - (int32_t)(rw >> 1), 0, max_x);
    *ry = clamp_u16(ncy - (int32_t)(rh >> 1), 0, max_y);
}

void mf_hud_compute_layout(const mf_hud_input_t *in, mf_hud_layout_t *out)
{
    if (!in || !out) return;
    uint16_t sw = in->screen_w ? in->screen_w : 1024u;
    uint16_t sh = in->screen_h ? in->screen_h : 682u;

    /* Sharpness bar: top-center (136x12 LCD, scaled ~1.35x EVF), >= 24 px clear of right badges */
    uint16_t sharp_w = in->is_evf ? 184u : 136u;
    uint16_t sharp_h = in->is_evf ? 16u : 12u;
    uint16_t sharp_y = in->is_evf ? 18u : 12u;
    int32_t right_guard = (int32_t)sw - (in->is_evf ? 280 : 220) - 24;
    int32_t sharp_x = ((int32_t)sw - (int32_t)sharp_w) / 2;
    if (sharp_x + (int32_t)sharp_w > right_guard) {
        sharp_x = right_guard - (int32_t)sharp_w;
    }
    out->sharp_w = sharp_w;
    out->sharp_h = sharp_h;
    out->sharp_x = clamp_u16(sharp_x, 4, (int32_t)sw - (int32_t)sharp_w);
    out->sharp_y = sharp_y;
    out->nr_x = clamp_u16((int32_t)out->sharp_x + (int32_t)sharp_w + 6, 0, (int32_t)sw - 14);
    out->nr_y = out->sharp_y;

    /* 3-Arrow Focus Guide anchored centered above active AF box (6 px LCD / 8 px EVF) */
    uint16_t gap = in->is_evf ? 8u : 6u;
    uint16_t gw = MF_HUD_GUIDE_W;
    uint16_t gh = MF_HUD_GUIDE_H;
    int32_t bx_center = (int32_t)in->box_x + (int32_t)(in->box_w >> 1);
    uint16_t gx = clamp_u16(bx_center - (int32_t)(gw >> 1), 2,
                            (sw > gw + 2u) ? (int32_t)(sw - gw - 2u) : 0);

    int32_t above_y = (int32_t)in->box_y - (int32_t)gap - (int32_t)gh;
    int flip = (in->box_y < 36u) || (above_y < 2);
    if (!flip && in->sharp_on) {
        int32_t sharp_bottom = (int32_t)out->sharp_y + (int32_t)out->sharp_h + 4;
        int overlap_x = ((int32_t)gx < (int32_t)(out->sharp_x + out->sharp_w + 20u)) &&
                        ((int32_t)(gx + gw) > (int32_t)out->sharp_x);
        if (overlap_x && above_y < sharp_bottom) {
            flip = 1;
        }
    }

    uint16_t gy;
    if (flip) {
        int32_t below_y = (int32_t)in->box_y + (int32_t)in->box_h + (int32_t)gap;
        gy = clamp_u16(below_y, 2, (sh > gh + 2u) ? (int32_t)(sh - gh - 2u) : 0);
    } else {
        gy = (uint16_t)above_y;
    }

    out->guide_x = gx;
    out->guide_y = gy;
    out->guide_w = gw;
    out->guide_h = gh;
    out->guide_flipped = (uint8_t)flip;

    if (in->portrait_rot) {
        transform_rect_portrait(in->portrait_rot, sw, sh, &out->guide_x, &out->guide_y, gw, gh);
        transform_rect_portrait(in->portrait_rot, sw, sh, &out->sharp_x, &out->sharp_y, sharp_w, sharp_h);
        out->nr_x = clamp_u16((int32_t)out->sharp_x + (int32_t)sharp_w + 6, 0, (int32_t)sw - 14);
        out->nr_y = out->sharp_y;
    }
}

uint32_t mf_hud_dirty_hash(const mf_hud_input_t *in,
                           const mf_guide_snapshot_t *snap,
                           const mf_meter_state_t *meter)
{
    uint32_t h = 2166136261u;
    if (in) {
        uint32_t vals[6] = {
            ((uint32_t)in->screen_w << 16) | in->screen_h,
            ((uint32_t)in->box_x << 16) | in->box_y,
            ((uint32_t)in->box_w << 16) | in->box_h,
            ((uint32_t)in->is_evf << 8) | in->portrait_rot,
            ((uint32_t)in->guide_on << 8) | in->sharp_on,
            ((uint32_t)in->ring_dir << 8) | in->nr_always
        };
        for (uint32_t i = 0u; i < 6u; ++i) { h ^= vals[i]; h *= 16777619u; }
    }
    if (snap) {
        /* Quantize spread_q8 to 2-unit steps so 1-LSB jitter does not force redraws */
        uint32_t v = ((uint32_t)snap->valid << 24) |
                     ((uint32_t)snap->dir << 16) |
                     ((uint32_t)(snap->spread_q8 & 0xFEu) << 8) |
                     snap->source_mode;
        h ^= v; h *= 16777619u;
    }
    if (meter) {
        uint32_t v = ((uint32_t)meter->valid << 16) | (uint32_t)(meter->fill_q8 & 0xFCu);
        h ^= v; h *= 16777619u;
    }
    return h;
}

static uint32_t align4(uint32_t n) { return (n + 3u) & ~3u; }

int mf_hud_build_scene(const mf_hud_input_t *in,
                       const mf_guide_snapshot_t *snap,
                       const mf_meter_state_t *meter,
                       FxScene *scene,
                       FxSceneCommand *cmds, uint32_t cmd_cap,
                       uint8_t *data_buf, uint32_t data_cap)
{
    if (!in || !scene || !cmds || cmd_cap < 4u || !data_buf) return 0;

    int show_guide = (in->guide_on && snap && snap->valid && snap->dir != MF_GUIDE_DIR_NONE);
    int show_sharp = (in->sharp_on && meter && meter->valid);
    int show_nr = (show_sharp && (in->nr_always || in->ring_dir != 0u)) ||
                  (in->nr_always && show_guide);
    if (!show_guide && !show_sharp) return 0;

    mf_hud_layout_t lay;
    mf_hud_compute_layout(in, &lay);

    uint32_t n = 0u;
    uint32_t data_pos = 0u;

    /* Command 0: KEEP existing LiveView / live-photo / face-priority pixels */
    cmds[n++] = (FxSceneCommand){ FX_SCENE_CLEAR, FX_SCENE_KEEP, 0u, 0u, 0u, 0u };
    /* Command 1: required FX_SCENE_RECT anchor for fx_scene_validate() under FX_SCENE_KEEP */
    uint16_t anchor_x = show_sharp ? lay.sharp_x : lay.guide_x;
    uint16_t anchor_y = show_sharp ? lay.sharp_y : lay.guide_y;
    cmds[n++] = (FxSceneCommand){ FX_SCENE_RECT, anchor_x, anchor_y, 1u, 1u, MF_RGB_BAR_BG };

    if (show_guide) {
        uint32_t gw = lay.guide_w;
        uint32_t gh = lay.guide_h;
        uint32_t stride = gw * 4u;
        uint32_t img_bytes = stride * gh;
        uint32_t hdr_off = align4(data_pos);
        uint32_t pix_off = align4(hdr_off + (uint32_t)sizeof(FxSceneImage));
        if (pix_off + img_bytes > data_cap || n >= cmd_cap) return 0;

        FxSceneImage hdr = {
            .width = gw, .height = gh, .stride = stride,
            .format = FX_SCENE_RGBA8, .pixels = pix_off, .reserved = 0u
        };
        const uint8_t *hb = (const uint8_t *)&hdr;
        for (uint32_t i = 0u; i < (uint32_t)sizeof(hdr); ++i) data_buf[hdr_off + i] = hb[i];

        uint8_t *pix = data_buf + pix_off;
        for (uint32_t i = 0u; i < img_bytes; ++i) pix[i] = 0u;

        int32_t mid_x = (int32_t)(gw >> 1);
        int32_t spread_px = (int32_t)(((uint32_t)snap->spread_q8 * MF_HUD_MAX_SPREAD_PX + 127u) / 255u);

        /* Effective visual direction respects N/R ring_dir toggle */
        int turn_right = (snap->dir == MF_GUIDE_DIR_NEAR) ? 1 : 0;
        if (in->ring_dir) turn_right = !turn_right;

        uint32_t top_rgb, left_rgb, right_rgb;
        int32_t bias_x = 0;
        if (snap->dir == MF_GUIDE_DIR_IN_FOCUS) {
            top_rgb = left_rgb = right_rgb = MF_RGB_IN_FOCUS;
            spread_px = 0;
        } else {
            top_rgb = MF_RGB_WHITE;
            /* Highlight the side indicating rotation direction in amber + subtle 4 px bias */
            left_rgb  = turn_right ? MF_RGB_WHITE : MF_RGB_AMBER;
            right_rgb = turn_right ? MF_RGB_AMBER : MF_RGB_WHITE;
            bias_x = turn_right ? 4 : -4;
        }

        /* Fixed top reference downward triangle (y = 2..10) */
        draw_tri_down(pix, gw, gh, mid_x, 2, 8, top_rgb, MF_RGB_OUTLINE);

        /* Two lower moving upward triangles (y = 13..21) */
        if (spread_px == 0) {
            draw_tri_up(pix, gw, gh, mid_x, 13, 8, left_rgb, MF_RGB_OUTLINE);
        } else {
            int32_t lx = mid_x - spread_px + bias_x;
            int32_t rx = mid_x + spread_px + bias_x;
            if (lx < 9) lx = 9;
            if (rx > (int32_t)gw - 10) rx = (int32_t)gw - 10;
            draw_tri_up(pix, gw, gh, lx, 13, 8, left_rgb, MF_RGB_OUTLINE);
            draw_tri_up(pix, gw, gh, rx, 13, 8, right_rgb, MF_RGB_OUTLINE);
        }

        cmds[n++] = (FxSceneCommand){
            FX_SCENE_IMAGE, lay.guide_x, lay.guide_y,
            (uint16_t)gw, gh, hdr_off
        };
        data_pos = pix_off + img_bytes;
    }

    if (show_sharp) {
        uint32_t bw = lay.sharp_w;
        uint32_t bh = lay.sharp_h;
        uint32_t stride = bw * 4u;
        uint32_t img_bytes = stride * bh;
        uint32_t hdr_off = align4(data_pos);
        uint32_t pix_off = align4(hdr_off + (uint32_t)sizeof(FxSceneImage));
        if (pix_off + img_bytes > data_cap || n >= cmd_cap) return 0;

        FxSceneImage hdr = {
            .width = bw, .height = bh, .stride = stride,
            .format = FX_SCENE_RGBA8, .pixels = pix_off, .reserved = 0u
        };
        const uint8_t *hb = (const uint8_t *)&hdr;
        for (uint32_t i = 0u; i < (uint32_t)sizeof(hdr); ++i) data_buf[hdr_off + i] = hb[i];

        uint8_t *pix = data_buf + pix_off;
        uint32_t inner_w = (bw > 4u) ? (bw - 4u) : bw;
        uint32_t fill_px = (inner_w * (uint32_t)meter->fill_q8 + 127u) / 255u;
        if (fill_px > inner_w) fill_px = inner_w;

        for (uint32_t y = 0u; y < bh; ++y) {
            for (uint32_t x = 0u; x < bw; ++x) {
                int inside = (x >= 2u && x < 2u + fill_px && y >= 2u && y + 2u < bh);
                if (inside) {
                    put_rgba(pix, bw, bh, (int32_t)x, (int32_t)y, MF_RGB_BAR_FILL, 0xFFu);
                } else {
                    put_rgba(pix, bw, bh, (int32_t)x, (int32_t)y, MF_RGB_BAR_BG, 0xD9u); /* ~85% */
                }
            }
        }

        cmds[n++] = (FxSceneCommand){
            FX_SCENE_IMAGE, lay.sharp_x, lay.sharp_y,
            (uint16_t)bw, bh, hdr_off
        };
        data_pos = pix_off + img_bytes;
    }

    if (show_nr && n + 1u <= cmd_cap) {
        uint32_t scale = in->is_evf ? 2u : 1u;
        uint16_t glyph = in->ring_dir ? (uint16_t)'R' : (uint16_t)'N';
        if ((uint32_t)lay.nr_x + 5u * scale <= in->screen_w &&
            (uint32_t)lay.nr_y + 7u * scale <= in->screen_h) {
            cmds[n++] = (FxSceneCommand){
                FX_SCENE_GLYPH, lay.nr_x, lay.nr_y, glyph, scale, MF_RGB_NR_BADGE
            };
        }
    }

    scene->width = in->screen_w;
    scene->height = in->screen_h;
    scene->capacity = cmd_cap;
    scene->count = n;
    scene->commands = cmds;
    scene->data = data_buf;
    scene->data_bytes = data_pos;
    scene->data_capacity = data_cap;
    return 1;
}
