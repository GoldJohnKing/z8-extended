/* SPDX-License-Identifier: GPL-3.0-only
 * Pure-integer 3-Arrow Focus Guide, Nikon Focus-Distance-style Sharpness Bar,
 * and stock HIF vector N/R glyph layout + RGBA8 sprite / FxScene composer.
 * Zero FP, zero SIMD, zero writable .data.
 */
#include "mf_hud.h"

/* Nikon Z8 C 3.11 stock HIF font pointer & size tables (Font[20] proportional HUD,
 * Font[18] monospace fallback). Read directly from ROM at runtime on target. */
#define MF_STOCK_FONT_PTR_TABLE   UINT64_C(0x42DEC310)
#define MF_STOCK_FONT_SIZE_TABLE  UINT64_C(0x42DEC3D0)
#define MF_STOCK_FONT_COUNT       24u
#define MF_HIF_MAX_DIM            32u
#define MF_HIF_MAX_PTS            96u

typedef struct {
    const uint8_t *blob;
    uint32_t       size;
} mf_font_override_t;

static mf_font_override_t mf_font_override;

/* Cached tight-cropped A8 vector glyph mask (all zero-initialized in .bss). */
typedef struct {
    const uint8_t *src_blob;
    uint32_t       src_size;
    uint16_t       px_size;
    uint8_t        ch;
    uint8_t        valid;
    uint16_t       gw;
    uint16_t       gh;
    uint8_t        a8[MF_HIF_MAX_DIM * MF_HIF_MAX_DIM];
} mf_glyph_cache_t;

static mf_glyph_cache_t mf_glyph_cache;

typedef struct {
    int16_t area[MF_HIF_MAX_DIM][MF_HIF_MAX_DIM];
    int32_t pt_x[MF_HIF_MAX_PTS];
    int32_t pt_y[MF_HIF_MAX_PTS];
    uint8_t on_curve[MF_HIF_MAX_PTS];
    uint8_t full_a8[MF_HIF_MAX_DIM][MF_HIF_MAX_DIM];
} mf_hif_scratch_t;

static mf_hif_scratch_t mf_hif_scratch;

void mf_hud_set_stock_font_blob(const uint8_t *blob, uint32_t size)
{
    mf_font_override.blob = blob;
    mf_font_override.size = size;
    mf_glyph_cache.valid = 0u;
}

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

static inline uint16_t rd_u16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static inline uint32_t rd_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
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

static void fill_rect_rgba(uint8_t *img, uint32_t w, uint32_t h,
                           int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                           uint32_t rgb, uint8_t a)
{
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int32_t)w) x1 = (int32_t)w;
    if (y1 > (int32_t)h) y1 = (int32_t)h;
    for (int32_t y = y0; y < y1; ++y) {
        for (int32_t x = x0; x < x1; ++x) {
            put_rgba(img, w, h, x, y, rgb, a);
        }
    }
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

/* --- Pure-integer Nikon stock HIF vector glyph rasterizer (flags == 0 ASCII) --- */

static uint8_t mf_hif_alpha(int32_t acc)
{
    int32_t a = (acc < 0) ? -acc : acc;
    if (a >= 64) return 255u;
    return (uint8_t)(a * 4 + (a * (64 - a)) / 32);
}

static void mf_hif_trace_edge(mf_hif_scratch_t *sc, int32_t mw, int32_t mh,
                              int32_t ax, int32_t ay, int32_t bx, int32_t by)
{
    int32_t sign = 1;
    if (ay > by) {
        int32_t tx = ax, ty = ay;
        ax = bx; ay = by;
        bx = tx; by = ty;
        sign = -1;
    }
    int32_t dy = by - ay;
    if (dy == 0) return;
    int32_t y_max_sub = mh * 16;
    int32_t x_max_sub = mw * 16;
    for (int32_t y = ((ay + 1) & ~3) + 2; y < by; y += 4) {
        if (y < 0 || y >= y_max_sub) continue;
        int32_t x = ax + (int32_t)(((int64_t)(bx - ax) * (int64_t)(y - ay)) / (int64_t)dy);
        if (x < 0) x = 0;
        if (x >= x_max_sub) continue;
        int16_t *row = sc->area[y >> 4];
        int32_t ix = x >> 4;
        row[ix] = (int16_t)(row[ix] + sign * (16 - (x & 15)));
        if (ix + 1 < mw) {
            row[ix + 1] = (int16_t)(row[ix + 1] + sign * (x & 15));
        }
    }
}

static int32_t mf_hif_rd_delta(const uint8_t **p, const uint8_t *end, int is_small)
{
    if (is_small) {
        if (*p >= end) return 0;
        return (int8_t)(*(*p)++);
    }
    if (*p + 2 > end) return 0;
    int32_t lo = (int32_t)(*(*p)++);
    int32_t hi = (int32_t)(*(*p)++);
    return (int16_t)(lo | (hi << 8));
}

static __attribute__((noinline)) int mf_hif_raster_from_blob(
                                   mf_hif_scratch_t *sc,
                                   const uint8_t *blob, uint32_t size,
                                   uint32_t cp, uint16_t px_size,
                                   uint8_t out_a8[MF_HIF_MAX_DIM * MF_HIF_MAX_DIM],
                                   uint16_t *out_w, uint16_t *out_h)
{
    if (!blob || size < 0x48u || px_size < 8u || px_size > MF_HIF_MAX_DIM) return 0;
    if (blob[0] != 'h' || blob[1] != 'i' || blob[2] != 'f' || blob[3] != 0x01u) return 0;

    uint16_t flags = rd_u16(blob + 6u);
    uint16_t asc   = rd_u16(blob + 8u);
    uint32_t idx_off  = rd_u32(blob + 0x2Cu);
    uint32_t data_off = rd_u32(blob + 0x30u);
    uint32_t cmap_off = 0u;
    if (flags == 0u) {
        cmap_off = rd_u32(blob + 0x28u);
    } else if (flags == 6u) {
        if (0x42u > size) return 0;
        uint16_t sections = rd_u16(blob + 0x40u);
        if (sections == 0u) return 0;
        cmap_off = 0x40u + 6u + 5u * (uint32_t)(sections - 1u);
    } else {
        return 0;
    }
    if (cmap_off + 2u > size || idx_off + 2u > size || data_off >= size) return 0;

    uint16_t cmap_cnt   = rd_u16(blob + cmap_off);
    uint16_t idx_ranges = rd_u16(blob + idx_off);
    if (cmap_off + 2u + (uint32_t)cmap_cnt * 6u > size) return 0;

    /* Binary search cmap */
    int32_t gid = -1;
    uint32_t lo = 0u, hi = cmap_cnt;
    const uint8_t *cbase = blob + cmap_off + 2u;
    while (lo < hi) {
        uint32_t mid = lo + ((hi - lo) >> 1);
        const uint8_t *e = cbase + mid * 6u;
        uint16_t first = rd_u16(e);
        uint16_t base_gid = rd_u16(e + 2u);
        uint16_t run = rd_u16(e + 4u);
        if (cp < first) {
            hi = mid;
        } else if (cp >= (uint32_t)first + (uint32_t)run) {
            lo = mid + 1u;
        } else {
            gid = (int32_t)((uint32_t)base_gid + (cp - (uint32_t)first));
            break;
        }
    }
    if (gid < 0) return 0;

    /* Lookup glyph offset */
    uint32_t g_off = 0u;
    uint32_t pos = idx_off + 2u;
    for (uint16_t r = 0u; r < idx_ranges; ++r) {
        if (pos + 8u > size) return 0;
        uint16_t first = rd_u16(blob + pos);
        uint32_t base  = rd_u32(blob + pos + 2u);
        uint16_t cnt   = rd_u16(blob + pos + 6u);
        uint32_t tend  = pos + 8u + (uint32_t)cnt * 2u;
        if (tend > size) return 0;
        if ((uint32_t)gid >= first && (uint32_t)gid < (uint32_t)first + (uint32_t)cnt) {
            uint16_t off = rd_u16(blob + pos + 8u + ((uint32_t)gid - first) * 2u);
            if (off == 0u && ((uint32_t)gid - first) != 0u) return 0;
            g_off = data_off + base + (uint32_t)off;
            break;
        }
        pos = tend;
    }
    if (!g_off || g_off + 10u > size) return 0;

    /* Parse glyph header */
    const uint8_t *p = blob + g_off;
    const uint8_t *bend = blob + size;
    uint16_t fl = rd_u16(p); p += 2;
    if (fl & 0x0008u) return 0;
    uint16_t contours = 0u;
    if (fl & 0x0002u) {
        if (p + 2 > bend) return 0;
        contours = rd_u16(p); p += 2;
    }
    if (contours == 0u) return 0;
    if (((fl >> 7) & 3u) == 3u) {
        if (p + 2 > bend) return 0;
        p += 2;
    }
    if (((fl >> 5) & 3u) == 3u) {
        if (p + 2 > bend) return 0;
        p += 2;
    }
    if (p + 8 > bend) return 0;
    p += 8; /* gw, gh, xmin, ymax */
    if (!(fl & 0x0400u)) {
        if (p + 4 > bend) return 0;
        p += 4;
    }
    if (fl & 0x0200u) {
        if (p + 2 > bend) return 0;
        p += 2;
    }
    if (p + 2 > bend) return 0;

    uint16_t npts = rd_u16(p);
    if (npts == 0u) return 0;
    int wide_ends = (npts > 255u);
    const uint8_t *ends = p + 2;
    uint32_t ends_bytes = (uint32_t)(contours - 1u) * (wide_ends ? 2u : 1u);
    const uint8_t *on = ends + ends_bytes;
    uint32_t on_bytes = ((uint32_t)npts + 7u) / 8u;
    const uint8_t *runs_hdr = on + on_bytes;
    if (runs_hdr + 2 > bend) return 0;
    uint16_t dcount = rd_u16(runs_hdr);
    const uint8_t *runs = runs_hdr + 2;
    const uint8_t *dp = runs + dcount;
    if (dp > bend) return 0;

    int32_t dim = (int32_t)MF_HIF_MAX_DIM;
    for (int32_t ry = 0; ry < dim; ++ry) {
        for (int32_t rx = 0; rx < dim; ++rx) {
            sc->area[ry][rx] = 0;
        }
    }

    int32_t asc_units = (asc > 0u) ? (int32_t)asc : 1760;
    uint32_t start = 0u, kind = 0u, left = 0u;
    int32_t x = 0, y = 0;

    for (uint16_t c = 0u; c < contours; ++c) {
        uint32_t end;
        if (c + 1u < contours) {
            end = wide_ends ? ((uint32_t)rd_u16(ends + (uint32_t)c * 2u) + 1u)
                            : ((uint32_t)ends[c] + 1u);
        } else {
            end = npts;
        }
        if (end > npts || end < start) break;

        uint32_t cnt = 0u;
        for (uint32_t i = start; i < end; ++i) {
            if (left == 0u) {
                if (runs >= dp) break;
                kind = *runs++;
                left = (kind & 63u) + 1u;
            }
            --left;
            x += mf_hif_rd_delta(&dp, bend, (int)(kind & 128u));
            y += mf_hif_rd_delta(&dp, bend, (int)(kind & 64u));
            if (cnt < MF_HIF_MAX_PTS) {
                sc->pt_x[cnt] = (x * (int32_t)px_size + 64) / 128 + 32;
                sc->pt_y[cnt] = ((asc_units - y) * (int32_t)px_size + 64) / 128 + 32;
                sc->on_curve[cnt] = (uint8_t)((on[i >> 3] >> (i & 7u)) & 1u);
                ++cnt;
            }
        }
        start = end;
        if (cnt < 2u) continue;

        int32_t p0x = sc->pt_x[0];
        int32_t p0y = sc->pt_y[0];
        int32_t plx = sc->pt_x[cnt - 1u];
        int32_t ply = sc->pt_y[cnt - 1u];
        int32_t first_x, first_y;
        uint32_t idx0 = 0u;
        if (sc->on_curve[0]) {
            first_x = p0x;
            first_y = p0y;
            idx0 = 1u;
        } else if (sc->on_curve[cnt - 1u]) {
            first_x = plx;
            first_y = ply;
        } else {
            first_x = (plx + p0x) / 2;
            first_y = (ply + p0y) / 2;
        }

        int32_t last_x = first_x, last_y = first_y;
        int32_t ctrl_x = first_x, ctrl_y = first_y;
        int pending = 0;

        for (uint32_t step = 0u; step <= cnt - idx0; ++step) {
            int32_t qx, qy;
            int curve;
            if (step < cnt - idx0) {
                uint32_t k = idx0 + step;
                qx = sc->pt_x[k];
                qy = sc->pt_y[k];
                curve = !sc->on_curve[k];
            } else {
                qx = first_x;
                qy = first_y;
                curve = 0;
            }

            int32_t dest_x = curve ? ((ctrl_x + qx) / 2) : qx;
            int32_t dest_y = curve ? ((ctrl_y + qy) / 2) : qy;

            if (pending) {
                int32_t ax = last_x, ay = last_y;
                for (int32_t s = 1; s <= 4; ++s) {
                    int32_t u = 4 - s;
                    int32_t bx = (last_x * u * u + 2 * ctrl_x * u * s + dest_x * s * s) / 16;
                    int32_t by = (last_y * u * u + 2 * ctrl_y * u * s + dest_y * s * s) / 16;
                    mf_hif_trace_edge(sc, dim, dim, ax, ay, bx, by);
                    ax = bx; ay = by;
                }
                last_x = dest_x;
                last_y = dest_y;
            } else if (!curve) {
                mf_hif_trace_edge(sc, dim, dim, last_x, last_y, qx, qy);
                last_x = qx;
                last_y = qy;
            }
            pending = curve;
            ctrl_x = qx;
            ctrl_y = qy;
        }
    }

    int32_t min_x = dim, min_y = dim, max_x = -1, max_y = -1;
    for (int32_t py = 0; py < dim; ++py) {
        int32_t acc = 0;
        for (int32_t px = 0; px < dim; ++px) {
            acc += sc->area[py][px];
            uint8_t a = mf_hif_alpha(acc);
            sc->full_a8[py][px] = a;
            if (a > 0u) {
                if (px < min_x) min_x = px;
                if (py < min_y) min_y = py;
                if (px > max_x) max_x = px;
                if (py > max_y) max_y = py;
            }
        }
    }
    if (max_x < min_x || max_y < min_y) return 0;

    uint16_t tw = (uint16_t)(max_x - min_x + 1);
    uint16_t th = (uint16_t)(max_y - min_y + 1);
    for (uint16_t ry = 0u; ry < th; ++ry) {
        for (uint16_t rx = 0u; rx < tw; ++rx) {
            out_a8[(uint32_t)ry * tw + rx] = sc->full_a8[min_y + ry][min_x + rx];
        }
    }
    *out_w = tw;
    *out_h = th;
    return 1;
}

/* Smooth integer SDF vector fallback (only used in host tests when no ROM font is loaded). */
static uint32_t isqrt_u32(uint32_t v)
{
    uint32_t r = 0u;
    uint32_t bit = 1u << 30;
    while (bit > v) bit >>= 2;
    while (bit != 0u) {
        if (v >= r + bit) {
            v -= r + bit;
            r = (r >> 1) + bit;
        } else {
            r >>= 1;
        }
        bit >>= 2;
    }
    return r;
}

static uint32_t dist_seg_q4(int32_t px, int32_t py, int32_t ax, int32_t ay, int32_t bx, int32_t by)
{
    int32_t vx = bx - ax, vy = by - ay;
    int32_t wx = px - ax, wy = py - ay;
    int32_t len2 = vx * vx + vy * vy;
    int32_t dx, dy;
    if (len2 <= 0) {
        dx = wx; dy = wy;
    } else {
        int32_t dot = wx * vx + wy * vy;
        if (dot <= 0) {
            dx = wx; dy = wy;
        } else if (dot >= len2) {
            dx = px - bx; dy = py - by;
        } else {
            int32_t cx = ax + (dot * vx) / len2;
            int32_t cy = ay + (dot * vy) / len2;
            dx = px - cx; dy = py - cy;
        }
    }
    return isqrt_u32((uint32_t)(dx * dx + dy * dy));
}

static void mf_fallback_vector_nr(uint8_t ch, uint16_t px_size,
                                  uint8_t out_a8[MF_HIF_MAX_DIM * MF_HIF_MAX_DIM],
                                  uint16_t *out_w, uint16_t *out_h)
{
    uint16_t gh = (uint16_t)((px_size * 4u) / 5u);
    if (gh < 12u) gh = 12u;
    if (gh > 24u) gh = 24u;
    uint16_t gw = (uint16_t)((gh * 13u) / 16u);
    if (gw < 10u) gw = 10u;

    /* Coordinates in Q4 subpixels */
    int32_t W = (int32_t)gw * 16;
    int32_t H = (int32_t)gh * 16;
    int32_t half_sw = (px_size >= 22u) ? 20 : 17; /* ~1.1..1.25 px half stroke */
    int32_t pad = half_sw + 4;
    int32_t xL = pad, xR = W - pad, yT = pad, yB = H - pad;
    int32_t yM = (yT + yB) / 2;

    for (uint16_t y = 0u; y < gh; ++y) {
        int32_t py = (int32_t)y * 16 + 8;
        for (uint16_t x = 0u; x < gw; ++x) {
            int32_t px = (int32_t)x * 16 + 8;
            uint32_t d = 0xFFFFu;
            if (ch == 'N') {
                uint32_t d1 = dist_seg_q4(px, py, xL, yT, xL, yB);
                uint32_t d2 = dist_seg_q4(px, py, xR, yT, xR, yB);
                uint32_t d3 = dist_seg_q4(px, py, xL, yT, xR, yB);
                d = (d1 < d2) ? d1 : d2;
                if (d3 < d) d = d3;
            } else {
                int32_t xBowl = xR - 20;
                uint32_t d1 = dist_seg_q4(px, py, xL, yT, xL, yB);
                uint32_t d2 = dist_seg_q4(px, py, xL, yT, xBowl, yT);
                uint32_t d3 = dist_seg_q4(px, py, xL, yM, xBowl, yM);
                uint32_t d4 = dist_seg_q4(px, py, xBowl, yT, xR, (yT + yM) / 2);
                uint32_t d5 = dist_seg_q4(px, py, xR, (yT + yM) / 2, xBowl, yM);
                uint32_t d6 = dist_seg_q4(px, py, (xL + xBowl) / 2 + 8, yM, xR, yB);
                d = d1;
                if (d2 < d) d = d2;
                if (d3 < d) d = d3;
                if (d4 < d) d = d4;
                if (d5 < d) d = d5;
                if (d6 < d) d = d6;
            }
            int32_t edge = (int32_t)d - half_sw;
            uint8_t a;
            if (edge <= -8) {
                a = 255u;
            } else if (edge >= 8) {
                a = 0u;
            } else {
                a = (uint8_t)(((8 - edge) * 255) / 16);
            }
            out_a8[(uint32_t)y * gw + x] = a;
        }
    }
    *out_w = gw;
    *out_h = gh;
}

static void mf_get_stock_glyph_a8(uint8_t ch, uint16_t px_size,
                                  const uint8_t **out_a8, uint16_t *out_w, uint16_t *out_h)
{
    const uint8_t *blob = mf_font_override.blob;
    uint32_t bsz = mf_font_override.size;

#if defined(__aarch64__) && !defined(V71R7_HOST_TEST) && !defined(MF_HOST_TEST)
    if (!blob) {
        const uint64_t *ptrs  = (const uint64_t *)(uintptr_t)MF_STOCK_FONT_PTR_TABLE;
        const uint32_t *sizes = (const uint32_t *)(uintptr_t)MF_STOCK_FONT_SIZE_TABLE;
        /* Font[20] is Nikon Z8 proportional LiveView HUD font; fallback Font[18] */
        uint32_t pref[2] = { 20u, 18u };
        for (uint32_t i = 0u; i < 2u; ++i) {
            uint64_t va = ptrs[pref[i]];
            uint32_t sz = sizes[pref[i]];
            if (va >= UINT64_C(0x40000000) && sz >= 0x48u && sz <= (2u * 1024u * 1024u)) {
                const uint8_t *cand = (const uint8_t *)(uintptr_t)va;
                if (cand[0] == 'h' && cand[1] == 'i' && cand[2] == 'f' && cand[3] == 0x01u) {
                    blob = cand;
                    bsz = sz;
                    break;
                }
            }
        }
    }
#endif

    if (mf_glyph_cache.valid &&
        mf_glyph_cache.ch == ch &&
        mf_glyph_cache.px_size == px_size &&
        mf_glyph_cache.src_blob == blob &&
        mf_glyph_cache.src_size == bsz) {
        *out_a8 = mf_glyph_cache.a8;
        *out_w = mf_glyph_cache.gw;
        *out_h = mf_glyph_cache.gh;
        return;
    }

    uint16_t gw = 0u, gh = 0u;
    int ok = 0;
    if (blob && bsz >= 0x48u) {
        ok = mf_hif_raster_from_blob(&mf_hif_scratch, blob, bsz, (uint32_t)ch, px_size,
                                     mf_glyph_cache.a8, &gw, &gh);
    }
    if (!ok) {
        mf_fallback_vector_nr(ch, px_size, mf_glyph_cache.a8, &gw, &gh);
    }
    mf_glyph_cache.src_blob = blob;
    mf_glyph_cache.src_size = bsz;
    mf_glyph_cache.px_size  = px_size;
    mf_glyph_cache.ch       = ch;
    mf_glyph_cache.gw       = gw;
    mf_glyph_cache.gh       = gh;
    mf_glyph_cache.valid    = 1u;

    *out_a8 = mf_glyph_cache.a8;
    *out_w = gw;
    *out_h = gh;
}

/* Composite antialiased A8 glyph in pure white with a 2 px smooth pure-black outer halo,
 * matching Nikon Z8 stock LiveView HUD typography (straight-alpha VG_sABGR_8888). */
static void draw_stock_glyph_outlined(uint8_t *img, uint32_t w, uint32_t h,
                                      int32_t ox, int32_t oy,
                                      uint8_t ch, uint16_t px_size)
{
    const uint8_t *a8 = 0;
    uint16_t gw = 0u, gh = 0u;
    mf_get_stock_glyph_a8(ch, px_size, &a8, &gw, &gh);
    if (!a8 || gw == 0u || gh == 0u) return;

    int32_t ow = (int32_t)gw + 4;
    int32_t oh = (int32_t)gh + 4;
    for (int32_t y = 0; y < oh; ++y) {
        int32_t gy = y - 2;
        for (int32_t x = 0; x < ow; ++x) {
            int32_t gx = x - 2;
            uint32_t fg = (gx >= 0 && gy >= 0 && gx < (int32_t)gw && gy < (int32_t)gh)
                          ? a8[(uint32_t)gy * gw + (uint32_t)gx] : 0u;

            /* 2 px Euclidean disk halo around glyph coverage */
            uint32_t bg = 0u;
            for (int32_t dy = -2; dy <= 2; ++dy) {
                int32_t ny = gy + dy;
                if (ny < 0 || ny >= (int32_t)gh) continue;
                for (int32_t dx = -2; dx <= 2; ++dx) {
                    int32_t d2 = dx * dx + dy * dy;
                    if (d2 > 5) continue;
                    int32_t nx = gx + dx;
                    if (nx < 0 || nx >= (int32_t)gw) continue;
                    uint32_t na = a8[(uint32_t)ny * gw + (uint32_t)nx];
                    if (d2 == 5) na = (na * 180u + 127u) / 255u;
                    if (na > bg) bg = na;
                }
            }

            if (fg == 0u && bg == 0u) continue;
            uint32_t out_a = fg + (bg * (255u - fg) + 127u) / 255u;
            if (out_a > 255u) out_a = 255u;
            uint32_t c = (out_a > 0u) ? ((fg * 255u + (out_a >> 1)) / out_a) : 0u;
            if (c > 255u) c = 255u;
            uint32_t rgb = (c << 16) | (c << 8) | c;
            put_rgba(img, w, h, ox + x, oy + y, rgb, (uint8_t)out_a);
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

    /* Nikon stock Focus-Distance-style sharpness bar + Font[20] N/R glyph */
    uint16_t bar_w   = is_evf ? 240u : 180u;
    uint16_t bar_h   = is_evf ? 24u  : 20u;
    uint16_t sharp_y = is_evf ? 18u  : 14u;
    uint16_t nr_w    = is_evf ? 28u  : 24u;
    uint16_t nr_h    = is_evf ? 26u  : 22u;
    uint16_t nr_gap  = is_evf ? 10u  : 8u;
    int show_nr = (in->sharp_on || in->nr_always) ? 1 : 0;

    uint16_t total_w = 0u;
    uint16_t total_h = bar_h;
    if (in->sharp_on) {
        total_w = show_nr ? (uint16_t)(bar_w + nr_gap + nr_w) : bar_w;
        total_h = show_nr ? ((nr_h > bar_h) ? nr_h : bar_h) : bar_h;
    } else if (show_nr) {
        total_w = nr_w;
        total_h = nr_h;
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
    out->guide_flipped = (uint8_t)flip;
}

uint32_t mf_hud_dirty_hash(const mf_hud_input_t *in,
                           const mf_guide_snapshot_t *snap,
                           const mf_meter_state_t *meter)
{
    uint32_t h = 2166136261u;
    if (in) {
        h = (h ^ in->screen_w) * 16777619u;
        h = (h ^ in->screen_h) * 16777619u;
        h = (h ^ in->is_evf) * 16777619u;
        h = (h ^ in->portrait_rot) * 16777619u;
        h = (h ^ in->box_x) * 16777619u;
        h = (h ^ in->box_y) * 16777619u;
        h = (h ^ in->box_w) * 16777619u;
        h = (h ^ in->box_h) * 16777619u;
        h = (h ^ in->guide_on) * 16777619u;
        h = (h ^ in->sharp_on) * 16777619u;
        h = (h ^ in->ring_dir) * 16777619u;
        h = (h ^ in->nr_always) * 16777619u;
    }
    if (snap) {
        h = (h ^ snap->valid) * 16777619u;
        h = (h ^ snap->dir) * 16777619u;
        h = (h ^ (snap->spread_q8 >> 2)) * 16777619u;
    }
    if (meter) {
        h = (h ^ meter->valid) * 16777619u;
        h = (h ^ (meter->fill_q8 >> 1)) * 16777619u;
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

    int turn_right = 0;
    if (snap->dir == MF_GUIDE_DIR_FAR) {
        turn_right = (in->ring_dir == 0u) ? 1 : 0;
    } else if (snap->dir == MF_GUIDE_DIR_NEAR) {
        turn_right = (in->ring_dir == 0u) ? 0 : 1;
    }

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

    /* Nikon stock Focus Distance bar style (BMP[2396]/BMP[2397] + 0x40420194):
     * transparent open-top U-bracket (3 px end ticks + 2 px bottom rail) +
     * inner white fill bar inset by 2 px on all 4 sides inside a 2 px pure-black stroke. */
    if (show_bar) {
        int32_t bw = (int32_t)lay.sharp_w;
        int32_t bh = (int32_t)lay.sharp_h;
        int32_t by = (int32_t)((th > (uint32_t)bh) ? ((th - (uint32_t)bh) >> 1) : 0u);
        int32_t max_fill = (bw > 14) ? (bw - 14) : 0;
        int32_t fill_px = (max_fill > 0)
            ? (int32_t)(((uint32_t)max_fill * (uint32_t)meter->fill_q8 + 127u) / 255u) : 0;
        if (fill_px > max_fill) fill_px = max_fill;

        /* Pass 1: 2 px pure-black outer strokes */
        fill_rect_rgba(pix, tw, th, 0, by, 7, by + bh, MF_RGB_BAR_OUTLINE, 0xFFu);
        fill_rect_rgba(pix, tw, th, bw - 7, by, bw, by + bh, MF_RGB_BAR_OUTLINE, 0xFFu);
        fill_rect_rgba(pix, tw, th, 0, by + bh - 6, bw, by + bh, MF_RGB_BAR_OUTLINE, 0xFFu);
        if (fill_px > 0) {
            int32_t fx1 = 7 + fill_px + 2;
            if (fx1 > bw - 5) fx1 = bw - 5;
            fill_rect_rgba(pix, tw, th, 5, by, fx1, by + bh - 4, MF_RGB_BAR_OUTLINE, 0xFFu);
        }

        /* Pass 2: pure-white foreground strokes & fill */
        fill_rect_rgba(pix, tw, th, 2, by + 2, 5, by + bh - 2, MF_RGB_BAR_FILL, 0xFFu);
        fill_rect_rgba(pix, tw, th, bw - 5, by + 2, bw - 2, by + bh - 2, MF_RGB_BAR_FILL, 0xFFu);
        fill_rect_rgba(pix, tw, th, 2, by + bh - 4, bw - 2, by + bh - 2, MF_RGB_BAR_FILL, 0xFFu);
        if (fill_px > 0) {
            fill_rect_rgba(pix, tw, th, 7, by + 2, 7 + fill_px, by + bh - 6, MF_RGB_BAR_FILL, 0xFFu);
        }
    }

    if (show_nr) {
        uint16_t px_size = is_evf ? 24u : 20u;
        uint8_t ch = in->ring_dir ? (uint8_t)'R' : (uint8_t)'N';
        const uint8_t *a8 = 0;
        uint16_t gw = 0u, gh = 0u;
        mf_get_stock_glyph_a8(ch, px_size, &a8, &gw, &gh);
        uint32_t ow = (uint32_t)gw + 4u;
        uint32_t oh = (uint32_t)gh + 4u;
        uint32_t bx = show_bar ? (uint32_t)(lay.nr_x - lay.sharp_x) : 0u;
        uint32_t bw_nr = (tw > bx) ? (tw - bx) : 0u;
        int32_t ox = (int32_t)bx + (int32_t)((bw_nr > ow) ? ((bw_nr - ow) >> 1) : 0u);
        int32_t oy = (int32_t)((th > oh) ? ((th - oh) >> 1) : 0u);
        draw_stock_glyph_outlined(pix, tw, th, ox, oy, ch, px_size);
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
    cmds[n++] = (FxSceneCommand){ FX_SCENE_RECT, 0u, 0u, 1u, 1u, MF_RGB_BAR_OUTLINE };

    uint16_t gr[4] = {0u, 0u, 0u, 0u};
    uint32_t gbytes = 0u;
    int has_guide = mf_hud_compose_guide_sprite(in, snap, data_buf, data_cap, gr, &gbytes);
    if (has_guide) {
        cmds[1] = (FxSceneCommand){ FX_SCENE_RECT, gr[0], gr[1], 1u, 1u, MF_RGB_BAR_OUTLINE };
        cmds[n++] = (FxSceneCommand){ FX_SCENE_IMAGE, gr[0], gr[1], gr[2], gr[3], 0u };
        data_pos = align4(gbytes);
    }

    uint16_t sr[4] = {0u, 0u, 0u, 0u};
    uint32_t sbytes = 0u;
    if (data_pos < data_cap && n < cmd_cap &&
        mf_hud_compose_sharp_sprite(in, meter, data_buf + data_pos, data_cap - data_pos, sr, &sbytes)) {
        FxSceneImage hdr;
        for (uint32_t i = 0u; i < (uint32_t)sizeof(hdr); ++i) {
            ((uint8_t *)&hdr)[i] = data_buf[data_pos + i];
        }
        hdr.pixels += data_pos;
        for (uint32_t i = 0u; i < (uint32_t)sizeof(hdr); ++i) {
            data_buf[data_pos + i] = ((const uint8_t *)&hdr)[i];
        }
        if (!has_guide) {
            cmds[1] = (FxSceneCommand){ FX_SCENE_RECT, sr[0], sr[1], 1u, 1u, MF_RGB_BAR_OUTLINE };
        }
        cmds[n++] = (FxSceneCommand){ FX_SCENE_IMAGE, sr[0], sr[1], sr[2], sr[3], data_pos };
        data_pos = align4(data_pos + sbytes);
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
