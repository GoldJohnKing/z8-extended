/* SPDX-License-Identifier: GPL-3.0-only
 * Self-contained scalar C11 RGBA8 pill renderer for focus distance digits and infinity glyph.
 */
#include "fd_hud.h"

/* Compact 5x7 bitmap rows (bit 4 = leftmost pixel) for '0'..'9', '.', 'm', ' '. */
static const uint8_t fd_digits[10][7] = {
    { 0x0Eu, 0x11u, 0x13u, 0x15u, 0x19u, 0x11u, 0x0Eu }, /* 0 */
    { 0x04u, 0x0Cu, 0x04u, 0x04u, 0x04u, 0x04u, 0x0Eu }, /* 1 */
    { 0x0Eu, 0x11u, 0x01u, 0x06u, 0x08u, 0x10u, 0x1Fu }, /* 2 */
    { 0x1Eu, 0x01u, 0x01u, 0x0Eu, 0x01u, 0x01u, 0x1Eu }, /* 3 */
    { 0x02u, 0x06u, 0x0Au, 0x12u, 0x1Fu, 0x02u, 0x02u }, /* 4 */
    { 0x1Fu, 0x10u, 0x1Eu, 0x01u, 0x01u, 0x11u, 0x0Eu }, /* 5 */
    { 0x0Eu, 0x10u, 0x1Eu, 0x11u, 0x11u, 0x11u, 0x0Eu }, /* 6 */
    { 0x1Fu, 0x01u, 0x02u, 0x04u, 0x08u, 0x08u, 0x08u }, /* 7 */
    { 0x0Eu, 0x11u, 0x11u, 0x0Eu, 0x11u, 0x11u, 0x0Eu }, /* 8 */
    { 0x0Eu, 0x11u, 0x11u, 0x0Fu, 0x01u, 0x02u, 0x0Cu }  /* 9 */
};

static const uint8_t fd_dot[7]   = { 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x0Cu, 0x0Cu };
static const uint8_t fd_m[7]     = { 0x00u, 0x00u, 0x1Au, 0x15u, 0x15u, 0x15u, 0x15u };
static const uint8_t fd_space[7] = { 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u };

/* Crisp 15x7 infinity symbol (bit 14 = leftmost pixel) */
static const uint16_t fd_inf_rows[7] = {
    0x1C1Cu, /* ..###.....###.. */
    0x2222u, /* .#...#...#...#. */
    0x4141u, /* #.....#.#.....# */
    0x4081u, /* #......#......# */
    0x4141u, /* #.....#.#.....# */
    0x2222u, /* .#...#...#...#. */
    0x1C1Cu  /* ..###.....###.. */
};

static const uint8_t *lookup_glyph(char ch)
{
    if (ch >= '0' && ch <= '9') return fd_digits[(uint32_t)(ch - '0')];
    if (ch == '.') return fd_dot;
    if (ch == 'm') return fd_m;
    return fd_space;
}

static void put_px(uint8_t *pix, uint32_t w, uint32_t h, uint32_t x, uint32_t y,
                   uint32_t rgb, uint8_t a)
{
    if (x >= w || y >= h) return;
    uint32_t off = (y * w + x) * 4u;
    pix[off + 0u] = (uint8_t)((rgb >> 16) & 0xFFu);
    pix[off + 1u] = (uint8_t)((rgb >> 8) & 0xFFu);
    pix[off + 2u] = (uint8_t)(rgb & 0xFFu);
    pix[off + 3u] = a;
}

static uint32_t align4(uint32_t n) { return (n + 3u) & ~3u; }

uint32_t fd_hud_dirty_hash(const fd_reading_t *reading, const fd_anchor_t *anchor)
{
    uint32_t h = 2166136261u;
    if (reading) {
        h ^= ((uint32_t)reading->valid << 24) | ((uint32_t)reading->is_infinity << 16) |
             (reading->cm & 0xFFFFu);
        h *= 16777619u;
        h ^= (reading->cm >> 16);
        h *= 16777619u;
    }
    if (anchor) {
        h ^= ((uint32_t)anchor->visible << 24) | ((uint32_t)anchor->x << 12) | anchor->y;
        h *= 16777619u;
        h ^= ((uint32_t)anchor->w << 16) | anchor->h;
        h *= 16777619u;
    }
    return h;
}

int fd_hud_compose_pill_sprite(const fd_reading_t *reading, const fd_anchor_t *anchor,
                               uint16_t screen_w, uint16_t screen_h, uint8_t is_evf,
                               uint8_t *buf, uint32_t cap,
                               uint16_t out_rect[4], uint32_t *out_bytes)
{
    if (!reading || !anchor || !buf || !out_rect || !out_bytes) return 0;
    if (!reading->valid || !anchor->visible || anchor->w == 0u || anchor->h == 0u) return 0;
    if (screen_w == 0u || screen_h == 0u) return 0;
    if ((uint32_t)anchor->x + (uint32_t)anchor->w > screen_w ||
        (uint32_t)anchor->y + (uint32_t)anchor->h > screen_h) return 0;

    uint32_t pw = anchor->w;
    uint32_t ph = anchor->h;
    uint32_t stride = pw * 4u;
    uint32_t img_bytes = stride * ph;
    uint32_t pix_off = align4((uint32_t)sizeof(FxSceneImage));
    if (pix_off + img_bytes > cap) return 0;

    FxSceneImage hdr = {
        .width = pw, .height = ph, .stride = stride,
        .format = FX_SCENE_RGBA8, .pixels = pix_off, .reserved = 0u
    };
    const uint8_t *hb = (const uint8_t *)&hdr;
    for (uint32_t i = 0u; i < (uint32_t)sizeof(hdr); ++i) buf[i] = hb[i];

    uint8_t *pix = buf + pix_off;
    /* Fill semi-transparent dark backdrop (#101010 @ ~85% alpha), rounding 1 px corners */
    for (uint32_t y = 0u; y < ph; ++y) {
        for (uint32_t x = 0u; x < pw; ++x) {
            int corner = ((x == 0u || x + 1u == pw) && (y == 0u || y + 1u == ph));
            put_px(pix, pw, ph, x, y, FD_RGB_BG, corner ? 0u : 0xD9u);
        }
    }

    uint32_t scale = is_evf ? 3u : 2u;
    if (reading->is_infinity) {
        uint32_t gw = 15u * scale;
        uint32_t gh = 7u * scale;
        if (gw > pw) { scale = 1u; gw = 15u; gh = 7u; }
        uint32_t ox = (pw > gw) ? ((pw - gw) >> 1) : 0u;
        uint32_t oy = (ph > gh) ? ((ph - gh) >> 1) : 0u;
        for (uint32_t r = 0u; r < 7u; ++r) {
            uint16_t bits = fd_inf_rows[r];
            for (uint32_t c = 0u; c < 15u; ++c) {
                if (bits & (1u << (14u - c))) {
                    for (uint32_t sy = 0u; sy < scale; ++sy)
                        for (uint32_t sx = 0u; sx < scale; ++sx)
                            put_px(pix, pw, ph, ox + c * scale + sx, oy + r * scale + sy, FD_RGB_FG, 0xFFu);
                }
            }
        }
    } else {
        uint32_t len = 0u;
        while (len < 15u && reading->text[len] != '\0') ++len;
        if (len == 0u) return 0;
        uint32_t char_adv = 6u * scale;
        uint32_t total_w = len * char_adv - scale;
        if (total_w + 4u > pw && scale > 1u) {
            scale = 1u;
            char_adv = 6u;
            total_w = len * char_adv - 1u;
        }
        uint32_t gh = 7u * scale;
        uint32_t ox = (pw > total_w) ? ((pw - total_w) >> 1) : 0u;
        uint32_t oy = (ph > gh) ? ((ph - gh) >> 1) : 0u;
        for (uint32_t ci = 0u; ci < len; ++ci) {
            const uint8_t *rows = lookup_glyph(reading->text[ci]);
            uint32_t gx0 = ox + ci * char_adv;
            for (uint32_t r = 0u; r < 7u; ++r) {
                uint8_t bits = rows[r];
                for (uint32_t c = 0u; c < 5u; ++c) {
                    if (bits & (1u << (4u - c))) {
                        for (uint32_t sy = 0u; sy < scale; ++sy)
                            for (uint32_t sx = 0u; sx < scale; ++sx)
                                put_px(pix, pw, ph, gx0 + c * scale + sx, oy + r * scale + sy, FD_RGB_FG, 0xFFu);
                    }
                }
            }
        }
    }

    out_rect[0] = anchor->x;
    out_rect[1] = anchor->y;
    out_rect[2] = anchor->w;
    out_rect[3] = anchor->h;
    *out_bytes = pix_off + img_bytes;
    return 1;
}

int fd_hud_build_scene(const fd_reading_t *reading, const fd_anchor_t *anchor,
                       uint16_t screen_w, uint16_t screen_h, uint8_t is_evf,
                       FxScene *scene, FxSceneCommand *cmds, uint32_t cmd_cap,
                       uint8_t *data_buf, uint32_t data_cap)
{
    if (!scene || !cmds || cmd_cap < 3u) return 0;
    uint16_t r[4] = {0u, 0u, 0u, 0u};
    uint32_t bytes = 0u;
    if (!fd_hud_compose_pill_sprite(reading, anchor, screen_w, screen_h, is_evf,
                                    data_buf, data_cap, r, &bytes)) {
        return 0;
    }
    cmds[0] = (FxSceneCommand){ FX_SCENE_CLEAR, FX_SCENE_KEEP, 0u, 0u, 0u, 0u };
    cmds[1] = (FxSceneCommand){ FX_SCENE_RECT, r[0], r[1], 1u, 1u, FD_RGB_BG };
    cmds[2] = (FxSceneCommand){ FX_SCENE_IMAGE, r[0], r[1], r[2], r[3], 0u };

    scene->width = screen_w;
    scene->height = screen_h;
    scene->capacity = cmd_cap;
    scene->count = 3u;
    scene->commands = cmds;
    scene->data = data_buf;
    scene->data_bytes = bytes;
    scene->data_capacity = data_cap;
    return 1;
}
