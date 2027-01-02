/* SPDX-License-Identifier: GPL-3.0-only
 * Pure-integer 3-Arrow Focus Guide, Y-luma Sharpness Bar, and N/R badge
 * layout + RGBA8 sprite / FxScene composer. Zero FP, zero SIMD.
 */
#include "mf_hud.h"

/* Crisp 5x7 bitmaps for 'N' and 'R' (LSB = leftmost column) */
static const uint8_t glyph_N[7] = {
    0x11u, 0x13u, 0x15u, 0x19u, 0x11u, 0x11u, 0x11u
};
static const uint8_t glyph_R[7] = {
    0x0Fu, 0x11u, 0x11u, 0x0Fu, 0x05u, 0x09u, 0x11u
};

static uint16_t clamp_u16(int32_t v, int32_t lo, int32_t hi)
{
    if (hi < lo) hi = lo;
    if (v < lo) return (uint16_t)lo;
    if (v > hi) return (uint16_t)hi;
    return (uint16_t)v;
}

static uint32_t align4(uint32_t v)
{
    return (v + 3u) & ~3u;
}

static void put_rgba(uint8_t *img, uint32_t w, uint32_t h,
                     int32_t x, int32_t y, uint32_t rgb, uint8_t a)
{
    if (x < 0 || y < 0 || (uint32_t)x >= w || (uint32_t)y >= h) return;
    uint32_t idx = ((uint32_t)y * w + (uint32_t)x) * 4u;
    img[idx + 0u] = (uint8_t)((rgb >> 16) & 0xFFu);
    img[idx + 1u] = (uint8_t)((rgb >> 8) & 0xFFu);
    img[idx + 2u] = (uint8_t)(rgb & 0xFFu);
    img[idx + 3u] = a;
}

static void draw_tri_down(uint8_t *img, uint32_t w, uint32_t h,
                          int32_t cx, int32_t top_y, int32_t th,
                          uint32_t fill_rgb, uint32_t outline_rgb)
{
    for (int32_t dy = -1; dy <= th; ++dy) {
        int32_t half = (dy < 0) ? (th - 1) : ((th - 1 - dy) + 1);
        if (half < 0) half = 0;
        for (int32_t dx = -half; dx <= half; ++dx) {
            put_rgba(img, w, h, cx + dx, top_y + dy, outline_rgb, 0xFFu);
        }
    }
    for (int32_t dy = 0; dy < th; ++dy) {
        int32_t half = th - 1 - dy;
        for (int32_t dx = -half; dx <= half; ++dx) {
            put_rgba(img, w, h, cx + dx, top_y + dy, fill_rgb, 0xFFu);
        }
    }
}

static void draw_tri_up(uint8_t *img, uint32_t w, uint32_t h,
                        int32_t cx, int32_t top_y, int32_t th,
                        uint32_t fill_rgb, uint32_t outline_rgb)
{
    for (int32_t dy = -1; dy <= th; ++dy) {
        int32_t half = (dy < 0) ? 0 : ((dy >= th) ? th : (dy + 1));
        for (int32_t dx = -half; dx <= half; ++dx) {
            put_rgba(img, w, h, cx + dx, top_y + dy, outline_rgb, 0xFFu);
        }
    }
    for (int32_t dy = 0; dy < th; ++dy) {
        int32_t half = dy;
        for (int32_t dx = -half; dx <= half; ++dx) {
            put_rgba(img, w, h, cx + dx, top_y + dy, fill_rgb, 0xFFu);
        }
    }
}

static void draw_glyph_5x7_outlined(uint8_t *img, uint32_t w, uint32_t h,
                                    int32_t ox, int32_t oy, uint32_t scale,
                                    const uint8_t rows[7],
                                    uint32_t fg_rgb, uint32_t outline_rgb)
{
    /* 1 px dark outline pass */
    for (uint32_t r = 0u; r < 7u; ++r) {
        uint8_t bits = rows[r];
        for (uint32_t c = 0u; c < 5u; ++c) {
            if (!(bits & (1u << c))) continue;
            for (uint32_t sy = 0u; sy < scale; ++sy) {
                for (uint32_t sx = 0u; sx < scale; ++sx) {
                    int32_t px = ox + (int32_t)(c * scale + sx);
                    int32_t py = oy + (int32_t)(r * scale + sy);
                    for (int32_t dy = -1; dy <= 1; ++dy) {
                        for (int32_t dx = -1; dx <= 1; ++dx) {
                            put_rgba(img, w, h, px + dx, py + dy, outline_rgb, 0xE6u);
                        }
                    }
                }
            }
        }
    }
    /* Crisp foreground pass */
    for (uint32_t r = 0u; r < 7u; ++r) {
        uint8_t bits = rows[r];
        for (uint32_t c = 0u; c < 5u; ++c) {
            if (!(bits & (1u << c))) continue;
            for (uint32_t sy = 0u; sy < scale; ++sy) {
                for (uint32_t sx = 0u; sx < scale; ++sx) {
                    put_rgba(img, w, h,
                             ox + (int32_t)(c * scale + sx),
                             oy + (int32_t)(r * scale + sy),
                             fg_rgb, 0xFFu);
                }
            }
        }
    }
}

static uint8_t effective_evf(const mf_hud_input_t *in, uint16_t sw, uint16_t sh)
{
    return (in->is_evf || sw >= 1200u || sh >= 1200u) ? 1u : 0u;
}

void mf_hud_project_af_box(int16_t cx_q12, int16_t cy_q12, int16_t w_q12, int16_t h_q12,
                           uint16_t vw, uint16_t vh, uint8_t cam_pose,
                           uint16_t *out_x, uint16_t *out_y,
                           uint16_t *out_w, uint16_t *out_h)
{
    if (!out_x || !out_y || !out_w || !out_h) return;
    if (vw == 0u || vh == 0u) {
        *out_x = 0u; *out_y = 0u; *out_w = 0u; *out_h = 0u;
        return;
    }

    /* Default centered 64x64 fallback when AF area Q12 is invalid */
    if (w_q12 <= 0 || h_q12 <= 0 || cx_q12 < 0 || cx_q12 > 4096 || cy_q12 < 0 || cy_q12 > 4096) {
        uint16_t dw = (vw >= 128u) ? 64u : (uint16_t)(vw >> 1);
        uint16_t dh = (vh >= 128u) ? 64u : (uint16_t)(vh >> 1);
        *out_x = (uint16_t)((vw - dw) >> 1);
        *out_y = (uint16_t)((vh - dh) >> 1);
        *out_w = dw;
        *out_h = dh;
        return;
    }

    int32_t pcx = cx_q12;
    int32_t pcy = cy_q12;
    int32_t pw_q = w_q12;
    int32_t ph_q = h_q12;

    /* On Nikon's transposed portrait canvas (vw < vh), project sensor-landscape Q12
     * into upright portrait coordinates (matching pose18 st_build_view_map).
     * On a landscape canvas (vw >= vh), LiveView and the AF box stay unrotated. */
    if (vw < vh) {
        if (cam_pose == 1u) {
            pcx = cy_q12;
            pcy = 4096 - cx_q12;
        } else {
            pcx = 4096 - cy_q12;
            pcy = cx_q12;
        }
        pw_q = h_q12;
        ph_q = w_q12;
    }

    int32_t pw = (pw_q * (int32_t)vw) / 4096;
    int32_t ph = (ph_q * (int32_t)vh) / 4096;
    if (pw < 24) pw = 24;
    if (ph < 24) ph = 24;
    if (pw > (int32_t)vw) pw = (int32_t)vw;
    if (ph > (int32_t)vh) ph = (int32_t)vh;

    int32_t px = (pcx * (int32_t)vw) / 4096 - (pw >> 1);
    int32_t py = (pcy * (int32_t)vh) / 4096 - (ph >> 1);
    *out_x = clamp_u16(px, 0, (int32_t)vw - pw);
    *out_y = clamp_u16(py, 0, (int32_t)vh - ph);
    *out_w = (uint16_t)pw;
    *out_h = (uint16_t)ph;
}

void mf_hud_compute_layout(const mf_hud_input_t *in, mf_hud_layout_t *out)
{
    if (!in || !out) return;
    uint16_t sw = in->screen_w ? in->screen_w : 1024u;
    uint16_t sh = in->screen_h ? in->screen_h : 682u;
    uint8_t is_evf = effective_evf(in, sw, sh);

    /* Sharpness bar + optional N/R badge: top-center, >= 24 px clear of top-right badges */
    uint16_t bar_w = is_evf ? 184u : 136u;
    uint16_t bar_h = is_evf ? 18u : 12u;
    uint16_t sharp_y = is_evf ? 18u : 12u;
    uint16_t nr_w = is_evf ? 18u : 12u;
    uint16_t nr_gap = is_evf ? 6u : 4u;
    int show_nr = (in->sharp_on || in->nr_always) ? 1 : 0;

    uint16_t total_w = 0u;
    uint16_t total_h = bar_h;
    if (in->sharp_on) {
        total_w = show_nr ? (uint16_t)(bar_w + nr_gap + nr_w) : bar_w;
    } else if (show_nr) {
        total_w = nr_w;
        total_h = is_evf ? 20u : 13u;
    }
    if (total_w > sw) total_w = sw;
    if (bar_w > total_w && in->sharp_on) bar_w = total_w;

    int32_t right_margin = is_evf ? ((sw < sh) ? 180 : 280) : ((sw < sh) ? 140 : 220);
    int32_t right_guard = (int32_t)sw - right_margin - 24;
    int32_t sharp_x = ((int32_t)sw - (int32_t)total_w) / 2;
    if (total_w > 0u && right_guard > (int32_t)total_w + 4 &&
        sharp_x + (int32_t)total_w > right_guard) {
        sharp_x = right_guard - (int32_t)total_w;
    }
    int32_t max_sx = (sw > total_w) ? (int32_t)(sw - total_w) : 0;
    int32_t min_sx = (max_sx >= 4) ? 4 : 0;

    out->sharp_w = bar_w;
    out->sharp_h = bar_h;
    out->sharp_total_w = total_w;
    out->sharp_total_h = total_h;
    out->sharp_x = clamp_u16(sharp_x, min_sx, max_sx);
    out->sharp_y = clamp_u16((int32_t)sharp_y, 0, (sh > total_h) ? (int32_t)(sh - total_h) : 0);
    if (in->sharp_on) {
        out->nr_x = clamp_u16((int32_t)out->sharp_x + (int32_t)bar_w + (int32_t)nr_gap,
                              0, (sw > nr_w) ? (int32_t)(sw - nr_w) : 0);
    } else {
        out->nr_x = out->sharp_x;
    }
    out->nr_y = out->sharp_y;

    /* 3-Arrow Focus Guide anchored centered above active AF box (6 px LCD / 8 px EVF) */
    uint16_t gap = is_evf ? 8u : 6u;
    uint16_t gw = MF_HUD_GUIDE_W;
    uint16_t gh = MF_HUD_GUIDE_H;
    int32_t bx_center = (int32_t)in->box_x + (int32_t)(in->box_w >> 1);
    int32_t max_gx = (sw > gw + 2u) ? (int32_t)(sw - gw - 2u) : 0;
    int32_t min_gx = (max_gx >= 2) ? 2 : 0;
    uint16_t gx = clamp_u16(bx_center - (int32_t)(gw >> 1), min_gx, max_gx);

    int32_t above_y = (int32_t)in->box_y - (int32_t)gap - (int32_t)gh;
    int flip = (in->box_y < 36u) || (above_y < 2);
    if (!flip && (in->sharp_on || in->nr_always) && out->sharp_total_w > 0u) {
        int32_t top_bottom = (int32_t)out->sharp_y + (int32_t)out->sharp_total_h + 4;
        int overlap_x = ((int32_t)gx < (int32_t)(out->sharp_x + out->sharp_total_w + 4u)) &&
                        ((int32_t)(gx + gw) > (int32_t)out->sharp_x);
        if (overlap_x && above_y < top_bottom) {
            flip = 1;
        }
    }

    int32_t max_gy = (sh > gh + 2u) ? (int32_t)(sh - gh - 2u) : 0;
    int32_t min_gy = (max_gy >= 2) ? 2 : 0;
    uint16_t gy;
    if (flip) {
        int32_t below_y = (int32_t)in->box_y + (int32_t)in->box_h + (int32_t)gap;
        gy = clamp_u16(below_y, min_gy, max_gy);
    } else {
        gy = clamp_u16(above_y, min_gy, max_gy);
    }

    out->guide_x = gx;
    out->guide_y = gy;
    out->guide_w = gw;
    out->guide_h = gh;
    out->guide_flipped = (uint8_t)(flip ? 1u : 0u);
}

static uint32_t fnv1a_u32(uint32_t h, uint32_t v)
{
    for (uint32_t i = 0u; i < 4u; ++i) {
        h ^= (v >> (i * 8u)) & 0xFFu;
        h *= 16777619u;
    }
    return h;
}

uint32_t mf_hud_dirty_hash(const mf_hud_input_t *in,
                           const mf_guide_snapshot_t *snap,
                           const mf_meter_state_t *meter)
{
    uint32_t h = 2166136261u;
    if (in) {
        h = fnv1a_u32(h, ((uint32_t)in->screen_w << 16) | in->screen_h);
        h = fnv1a_u32(h, ((uint32_t)in->box_x << 16) | in->box_y);
        h = fnv1a_u32(h, ((uint32_t)in->box_w << 16) | in->box_h);
        h = fnv1a_u32(h, ((uint32_t)in->is_evf << 24) | ((uint32_t)in->portrait_rot << 16) |
                         ((uint32_t)in->guide_on << 8) | in->sharp_on);
        h = fnv1a_u32(h, ((uint32_t)in->ring_dir << 8) | in->nr_always);
    }
    if (snap) {
        h = fnv1a_u32(h, ((uint32_t)snap->dir << 16) | ((uint32_t)snap->spread_q8 << 8) | snap->valid);
    }
    if (meter) {
        h = fnv1a_u32(h, ((uint32_t)meter->fill_q8 << 8) | meter->valid);
    }
    return h;
}

int mf_hud_compose_guide_sprite(const mf_hud_input_t *in,
                                const mf_guide_snapshot_t *snap,
                                uint8_t *buf, uint32_t cap,
                                uint16_t out_rect[4], uint32_t *out_bytes)
{
    if (!in || !snap || !buf || !out_rect || !out_bytes) return 0;
    if (in->screen_w == 0u || in->screen_h == 0u) return 0;
    if (!in->guide_on || !snap->valid || snap->dir == MF_GUIDE_DIR_NONE) return 0;

    mf_hud_layout_t lay;
    mf_hud_compute_layout(in, &lay);
    if ((uint32_t)lay.guide_x + lay.guide_w > in->screen_w ||
        (uint32_t)lay.guide_y + lay.guide_h > in->screen_h) {
        return 0;
    }

    uint32_t gw = lay.guide_w;
    uint32_t gh = lay.guide_h;
    uint32_t stride = gw * 4u;
    uint32_t img_bytes = stride * gh;
    uint32_t pix_off = align4((uint32_t)sizeof(FxSceneImage));
    if (pix_off + img_bytes > cap) return 0;

    FxSceneImage hdr = {
        .width = gw, .height = gh, .stride = stride,
        .format = FX_SCENE_RGBA8, .pixels = pix_off, .reserved = 0u
    };
    const uint8_t *hb = (const uint8_t *)&hdr;
    for (uint32_t i = 0u; i < (uint32_t)sizeof(hdr); ++i) buf[i] = hb[i];

    uint8_t *pix = buf + pix_off;
    for (uint32_t i = 0u; i < img_bytes; ++i) pix[i] = 0u;

    int32_t mid_x = (int32_t)(gw >> 1);
    int32_t spread_px = (int32_t)(((uint32_t)snap->spread_q8 * MF_HUD_MAX_SPREAD_PX + 127u) / 255u);

    int turn_right = (snap->dir == MF_GUIDE_DIR_NEAR) ? 1 : 0;
    if (in->ring_dir) turn_right = !turn_right;

    uint32_t top_rgb, left_rgb, right_rgb;
    int32_t bias_x = 0;
    if (snap->dir == MF_GUIDE_DIR_IN_FOCUS) {
        top_rgb = left_rgb = right_rgb = MF_RGB_IN_FOCUS;
        spread_px = 0;
    } else {
        top_rgb = MF_RGB_WHITE;
        left_rgb  = turn_right ? MF_RGB_WHITE : MF_RGB_AMBER;
        right_rgb = turn_right ? MF_RGB_AMBER : MF_RGB_WHITE;
        bias_x = turn_right ? 4 : -4;
    }

    draw_tri_down(pix, gw, gh, mid_x, 2, 8, top_rgb, MF_RGB_OUTLINE);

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

    out_rect[0] = lay.guide_x;
    out_rect[1] = lay.guide_y;
    out_rect[2] = lay.guide_w;
    out_rect[3] = lay.guide_h;
    *out_bytes = pix_off + img_bytes;
    return 1;
}

int mf_hud_compose_sharp_sprite(const mf_hud_input_t *in,
                                const mf_meter_state_t *meter,
                                uint8_t *buf, uint32_t cap,
                                uint16_t out_rect[4], uint32_t *out_bytes)
{
    if (!in || !buf || !out_rect || !out_bytes) return 0;
    if (in->screen_w == 0u || in->screen_h == 0u) return 0;

    int show_bar = (in->sharp_on && meter && meter->valid) ? 1 : 0;
    int show_nr  = (show_bar || in->nr_always) ? 1 : 0;
    if (!show_bar && !show_nr) return 0;

    mf_hud_input_t adj = *in;
    adj.sharp_on = (uint8_t)show_bar;
    mf_hud_layout_t lay;
    mf_hud_compute_layout(&adj, &lay);

    uint32_t tw = lay.sharp_total_w;
    uint32_t th = lay.sharp_total_h;
    if (tw == 0u || th == 0u) return 0;
    if ((uint32_t)lay.sharp_x + tw > in->screen_w ||
        (uint32_t)lay.sharp_y + th > in->screen_h) {
        return 0;
    }

    uint32_t stride = tw * 4u;
    uint32_t img_bytes = stride * th;
    uint32_t pix_off = align4((uint32_t)sizeof(FxSceneImage));
    if (pix_off + img_bytes > cap) return 0;

    FxSceneImage hdr = {
        .width = tw, .height = th, .stride = stride,
        .format = FX_SCENE_RGBA8, .pixels = pix_off, .reserved = 0u
    };
    const uint8_t *hb = (const uint8_t *)&hdr;
    for (uint32_t i = 0u; i < (uint32_t)sizeof(hdr); ++i) buf[i] = hb[i];

    uint8_t *pix = buf + pix_off;
    for (uint32_t i = 0u; i < img_bytes; ++i) pix[i] = 0u;

    uint8_t is_evf = effective_evf(in, in->screen_w, in->screen_h);

    if (show_bar) {
        uint32_t bw = lay.sharp_w;
        uint32_t bh = lay.sharp_h;
        uint32_t inner_w = (bw > 4u) ? (bw - 4u) : bw;
        uint32_t fill_px = (inner_w * (uint32_t)meter->fill_q8 + 127u) / 255u;
        if (fill_px > inner_w) fill_px = inner_w;
        for (uint32_t y = 0u; y < bh && y < th; ++y) {
            for (uint32_t x = 0u; x < bw && x < tw; ++x) {
                int border = (x == 0u || x + 1u == bw || y == 0u || y + 1u == bh);
                int inside = (x >= 2u && x < 2u + fill_px && y >= 2u && y + 2u < bh);
                if (border) {
                    put_rgba(pix, tw, th, (int32_t)x, (int32_t)y, MF_RGB_BAR_BORDER, 0xE6u);
                } else if (inside) {
                    put_rgba(pix, tw, th, (int32_t)x, (int32_t)y, MF_RGB_BAR_FILL, 0xFFu);
                } else {
                    put_rgba(pix, tw, th, (int32_t)x, (int32_t)y, MF_RGB_BAR_BG, 0xC0u);
                }
            }
        }
    }

    if (show_nr) {
        uint32_t scale = is_evf ? 2u : 1u;
        uint32_t gw = 5u * scale;
        uint32_t gh = 7u * scale;
        uint32_t bx = show_bar ? (uint32_t)(lay.nr_x - lay.sharp_x) : 0u;
        uint32_t bw_nr = (tw > bx) ? (tw - bx) : 0u;
        int32_t gx = (int32_t)bx + (int32_t)((bw_nr > gw) ? ((bw_nr - gw) >> 1) : 0u);
        int32_t gy = (int32_t)((th > gh) ? ((th - gh) >> 1) : 0u);
        draw_glyph_5x7_outlined(pix, tw, th, gx, gy, scale,
                                in->ring_dir ? glyph_R : glyph_N,
                                MF_RGB_NR_BADGE, MF_RGB_OUTLINE);
    }

    out_rect[0] = lay.sharp_x;
    out_rect[1] = lay.sharp_y;
    out_rect[2] = (uint16_t)tw;
    out_rect[3] = (uint16_t)th;
    *out_bytes = pix_off + img_bytes;
    return 1;
}

int mf_hud_build_scene(const mf_hud_input_t *in,
                       const mf_guide_snapshot_t *snap,
                       const mf_meter_state_t *meter,
                       FxScene *scene,
                       FxSceneCommand *cmds, uint32_t cmd_cap,
                       uint8_t *data_buf, uint32_t data_cap)
{
    if (!in || !scene || !cmds || cmd_cap < 4u || !data_buf) return 0;
    if (in->screen_w == 0u || in->screen_h == 0u) return 0;

    uint32_t n = 0u;
    uint32_t data_pos = 0u;
    cmds[n++] = (FxSceneCommand){ FX_SCENE_CLEAR, FX_SCENE_KEEP, 0u, 0u, 0u, 0u };
    cmds[n++] = (FxSceneCommand){ FX_SCENE_RECT, 0u, 0u, 1u, 1u, MF_RGB_BAR_BG };

    uint16_t gr[4] = {0u, 0u, 0u, 0u};
    uint32_t gbytes = 0u;
    int has_guide = mf_hud_compose_guide_sprite(in, snap, data_buf, data_cap, gr, &gbytes);
    if (has_guide) {
        cmds[1] = (FxSceneCommand){ FX_SCENE_RECT, gr[0], gr[1], 1u, 1u, MF_RGB_BAR_BG };
        cmds[n++] = (FxSceneCommand){ FX_SCENE_IMAGE, gr[0], gr[1], gr[2], gr[3], 0u };
        data_pos = align4(gbytes);
    }

    uint16_t sr[4] = {0u, 0u, 0u, 0u};
    uint32_t sbytes = 0u;
    if (data_pos < data_cap && n < cmd_cap &&
        mf_hud_compose_sharp_sprite(in, meter, data_buf + data_pos, data_cap - data_pos, sr, &sbytes)) {
        /* Rebase FxSceneImage.pixels relative to data_buf */
        FxSceneImage hdr;
        for (uint32_t i = 0u; i < (uint32_t)sizeof(hdr); ++i) {
            ((uint8_t *)&hdr)[i] = data_buf[data_pos + i];
        }
        hdr.pixels += data_pos;
        for (uint32_t i = 0u; i < (uint32_t)sizeof(hdr); ++i) {
            data_buf[data_pos + i] = ((const uint8_t *)&hdr)[i];
        }
        if (!has_guide) {
            cmds[1] = (FxSceneCommand){ FX_SCENE_RECT, sr[0], sr[1], 1u, 1u, MF_RGB_BAR_BG };
        }
        cmds[n++] = (FxSceneCommand){ FX_SCENE_IMAGE, sr[0], sr[1], sr[2], sr[3], data_pos };
        data_pos += sbytes;
    }

    if (n <= 2u) return 0;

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
