/* SPDX-License-Identifier: GPL-3.0-only
 * Tiny Stage 1 shared Z8UI LVGL host singleton & face overlay entry thunks.
 * Heavy 5-scene model building lives in core/ui/z8_face_lvgl_adapter.c inside feature_zone.
 */
#include "z8_face_lvgl_bridge.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "z8_nf_shared.h"
#include "z8_font.h"
#include "z8ui_entry_abi.h"

extern void *memset(void *dst, int c, size_t n);

#if defined(__aarch64__) && !defined(V71R7_HOST_TEST)
#define Z8_FACE_LVGL_SEC __attribute__((section(".birdnp_v2.z8ui_face"), noinline, minsize))
#else
#define Z8_FACE_LVGL_SEC
#endif

#define Z8_ROM_LANGUAGE()         (((uint32_t (*)(void))(uintptr_t)UINT64_C(0x4032db54))())
#define Z8_ROM_HEAP_ALLOC(sz, fl) (((void *(*)(uint32_t, uint32_t))(uintptr_t)UINT64_C(0x40d2c408))((sz), (fl)))

typedef struct {
    z8_font_chain_t    chain;
    z8_font_scratch_t *scratch;
} Z8SharedFontSlot;

typedef struct {
    uint32_t            lang;
    uint32_t            ready;
    Z8SharedFontSlot    slots[6];   /* three for face overlays, three for the menu pages */
    Z8UiAbiFontProvider provs[6];
    z8_font_scratch_t   scratch;
} Z8SharedFontGlue;

extern const Z8UiEntryTableAbi z8ui_entry_table;

static Z8_FACE_LVGL_SEC const Z8UiEntryTableAbi *z8_face_entry_get(void) {
    const Z8UiEntryTableAbi *tbl = &z8ui_entry_table;
    if (tbl->magic != Z8UI_ENTRY_ABI_MAGIC || tbl->version != Z8UI_ENTRY_ABI_VERSION ||
        tbl->struct_size < sizeof(Z8UiEntryTableAbi) ||
        !tbl->host_paint_face_overlay || !tbl->host_release_face_overlay || !tbl->host_prepare_face_overlay) {
        return NULL;
    }
    return tbl;
}

static Z8_FACE_LVGL_SEC bool z8_shared_font_get_dsc(void *ud, uint32_t unicode,
                                                    uint16_t *adv_w, uint16_t *box_w, uint16_t *box_h,
                                                    int16_t *ofs_x, int16_t *ofs_y) {
    const Z8SharedFontSlot *sl = (const Z8SharedFontSlot *)ud;
    const z8_font_entry_table_t *ft = z8_font_entry_get();
    z8_font_metrics_t m;
    if (!sl || !ft || !ft->get_metrics(&sl->chain, unicode, &m)) return false;
    *adv_w = m.adv_w; *box_w = m.box_w; *box_h = m.box_h;
    *ofs_x = m.ofs_x; *ofs_y = m.ofs_y;
    return true;
}

static Z8_FACE_LVGL_SEC bool z8_shared_font_rasterize_a8(void *ud, uint32_t unicode,
                                                         uint8_t *dst, uint32_t stride,
                                                         uint16_t box_w, uint16_t box_h) {
    const Z8SharedFontSlot *sl = (const Z8SharedFontSlot *)ud;
    const z8_font_entry_table_t *ft = z8_font_entry_get();
    if (!sl || !ft) return false;
    return ft->rasterize_a8(&sl->chain, sl->scratch, unicode, dst, stride, box_w, box_h);
}

/* Load the six fonts of one language and hand them to the host. The menu pages have their
 * own sizes: number screen, rows and titles, help. */
static Z8_FACE_LVGL_SEC bool z8_shared_fonts_load(Z8SharedFontGlue *fg, void *host, uint32_t lang,
                                                  const z8_font_entry_table_t *ft,
                                                  const Z8UiEntryTableAbi *tbl) {
    static const uint16_t k_px[6] = { 28u, 24u, 19u, 112u, 29u, 23u };
    int32_t lh[6], bl[6];
    for (uint32_t i = 0u; i < 6u; ++i) {
        fg->slots[i].scratch = &fg->scratch;
        if (!ft->chain_init_stock(&fg->slots[i].chain, lang, k_px[i])) return false;
        fg->provs[i].get_glyph_dsc = z8_shared_font_get_dsc;
        fg->provs[i].rasterize_a8  = z8_shared_font_rasterize_a8;
        fg->provs[i].user_data     = &fg->slots[i];
        lh[i] = fg->slots[i].chain.line_height;
        bl[i] = fg->slots[i].chain.base_line;
    }
    if (tbl->host_set_fonts(host, &fg->provs[0], lh[0], bl[0], &fg->provs[1], lh[1], bl[1],
                            &fg->provs[2], lh[2], bl[2]) != 0u) return false;
    return !tbl->host_set_menu_fonts ||
           tbl->host_set_menu_fonts(host, &fg->provs[3], &lh[3], &bl[3]) == 0u;
}

Z8_FACE_LVGL_SEC void *z8_z8ui_shared_host_get(uint32_t lang) {
    const Z8UiEntryTableAbi *tbl = z8_face_entry_get();
    if (!tbl || !tbl->host_bytes) return NULL;

    volatile Z8UiSharedState *st = z8_z8ui_shared_state();
    uintptr_t hp = __atomic_load_n(&st->shared_host, __ATOMIC_ACQUIRE);
    if (hp == 1u) return NULL;
    if (hp == 0u) {
        uintptr_t exp = 0u;
        if (!__atomic_compare_exchange_n(&st->shared_host, &exp, (uintptr_t)1u,
                                         0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            hp = __atomic_load_n(&st->shared_host, __ATOMIC_ACQUIRE);
            if (hp <= 1u) return NULL;
        } else {
            void *mem = Z8_ROM_HEAP_ALLOC(tbl->host_bytes, 0u);
            if (!mem) {
                __atomic_store_n(&st->shared_host, 0u, __ATOMIC_RELEASE);
                return NULL;
            }
            memset(mem, 0, tbl->host_bytes);
            __atomic_store_n(&st->magic, Z8_Z8UI_STATE_MAGIC, __ATOMIC_RELAXED);
            hp = (uintptr_t)mem;
            __atomic_store_n(&st->shared_host, hp, __ATOMIC_RELEASE);
        }
    }

    void *host = (void *)hp;
    const z8_font_entry_table_t *ft = z8_font_entry_get();
    if (ft && tbl->host_set_fonts) {
        uintptr_t fp = __atomic_load_n(&st->shared_font_glue, __ATOMIC_ACQUIRE);
        if (fp == 0u) {
            uintptr_t exp = 0u;
            if (__atomic_compare_exchange_n(&st->shared_font_glue, &exp, (uintptr_t)1u,
                                            0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
                Z8SharedFontGlue *fg = (Z8SharedFontGlue *)Z8_ROM_HEAP_ALLOC((uint32_t)sizeof(Z8SharedFontGlue), 0u);
                if (fg) {
                    memset(fg, 0, sizeof(Z8SharedFontGlue));
                    if (z8_shared_fonts_load(fg, host, lang, ft, tbl)) {
                        fg->lang = lang;
                        fg->ready = 1u;
                        __atomic_store_n(&st->font_lang, lang, __ATOMIC_RELEASE);
                    }
                    fp = (uintptr_t)fg;
                    __atomic_store_n(&st->shared_font_glue, fp, __ATOMIC_RELEASE);
                } else {
                    __atomic_store_n(&st->shared_font_glue, 0u, __ATOMIC_RELEASE);
                }
            } else {
                fp = __atomic_load_n(&st->shared_font_glue, __ATOMIC_ACQUIRE);
            }
        } else if (fp > 1u) {
            Z8SharedFontGlue *fg = (Z8SharedFontGlue *)fp;
            if (!fg->ready || fg->lang != lang) {
                if (z8_shared_fonts_load(fg, host, lang, ft, tbl)) {
                    fg->lang = lang;
                    fg->ready = 1u;
                    __atomic_store_n(&st->font_lang, lang, __ATOMIC_RELEASE);
                }
            }
        }
    }
    return host;
}

Z8_FACE_LVGL_SEC int z8_face_lvgl_prepare(uint32_t status, uint32_t vw, uint32_t vh,
                                          uint16_t rot_deg, uint8_t *out_clear_transp) {
    const Z8UiEntryTableAbi *tbl = z8_face_entry_get();
    if (!tbl) return 0;
    void *host = z8_z8ui_shared_host_get(Z8_ROM_LANGUAGE());
    if (!host) return 0;
    return tbl->host_prepare_face_overlay(host, status, vw, vh, rot_deg, out_clear_transp);
}

Z8_FACE_LVGL_SEC uint32_t z8_face_lvgl_paint_locked(int32_t vx, int32_t vy,
                                                    int32_t vw, int32_t vh,
                                                    int32_t surf_h, uint8_t clear_transp) {
    const Z8UiEntryTableAbi *tbl = z8_face_entry_get();
    if (!tbl) return 3u;
    volatile Z8UiSharedState *st = z8_z8ui_shared_state();
    uintptr_t hp = __atomic_load_n(&st->shared_host, __ATOMIC_ACQUIRE);
    if (hp <= 1u) return 3u;
    return tbl->host_paint_face_overlay((void *)hp, NULL, vx, vy, vw, vh, surf_h, clear_transp);
}

Z8_FACE_LVGL_SEC uint32_t z8_face_lvgl_release_locked(void) {
    const Z8UiEntryTableAbi *tbl = z8_face_entry_get();
    if (!tbl) return 0u;
    volatile Z8UiSharedState *st = z8_z8ui_shared_state();
    uintptr_t hp = __atomic_load_n(&st->shared_host, __ATOMIC_ACQUIRE);
    if (hp <= 1u) return 0u;
    return tbl->host_release_face_overlay((void *)hp, NULL);
}
