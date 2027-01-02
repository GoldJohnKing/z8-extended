/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mf_hud.h"
#include "mf_confirm_abi.h"
#include "z8_layer0_tap.h"

typedef struct {
    uint32_t system_ready;
    uint32_t now_ms;
    uint32_t mf_mode;
    uint32_t lens_type;
    uint32_t dir_raw;
    uint8_t  in_focus;
    int32_t  defocus_signed;
    int32_t  thresh;
    int16_t  af_q12[4];
    int16_t  grid_xy[2];
    uint8_t  cam_pose;
    int      y_plane_ok;
    Z8Layer0YPlane y_plane;
    int      y_plane_still_valid;
} mf_runtime_host_env_t;

mf_runtime_host_env_t mf_runtime_host_env;

static int sprite_has_rgb(const uint8_t *buf, uint32_t bytes,
                          uint8_t tr, uint8_t tg, uint8_t tb, int min_alpha)
{
    for (uint32_t off = sizeof(FxSceneImage); off + 4u <= bytes; off += 4u) {
        if (buf[off + 0u] == tr && buf[off + 1u] == tg &&
            buf[off + 2u] == tb && buf[off + 3u] >= (uint8_t)min_alpha) {
            return 1;
        }
    }
    return 0;
}

static void test_bottom_sharpness_placement_and_clear_top(void)
{
    /* LCD landscape 1024x682: sharpness indicator sits below stock distance bar (520..551) */
    mf_hud_input_t in = {
        .screen_w = 1024u, .screen_h = 682u, .is_evf = 0u, .portrait_rot = 0u,
        .box_x = 494u, .box_y = 321u, .box_w = 36u, .box_h = 40u,
        .guide_on = MF_GUIDE_STYLE_CANON, .sharp_on = 1u, .ring_dir = 0u, .nr_always = 1u
    };
    mf_hud_layout_t lay;
    mf_hud_compute_layout(&in, &lay);
    assert(lay.sharp_w == 180u && lay.sharp_h == 20u);
    assert(lay.sharp_y >= 556u && lay.sharp_y + lay.sharp_total_h <= 610u);
    assert(lay.sharp_x >= 380u && lay.sharp_x + lay.sharp_total_w <= 644u);

    /* EVF landscape 1280x960: sits below stock distance bar (736..764) */
    in.screen_w = 1280u; in.screen_h = 960u; in.is_evf = 1u;
    mf_hud_compute_layout(&in, &lay);
    assert(lay.sharp_w == 240u && lay.sharp_h == 24u);
    assert(lay.sharp_y >= 770u && lay.sharp_y + lay.sharp_total_h <= 840u);

    /* EVF portrait 960x1280: auto-detects EVF via vh >= 1200, sits below stock portrait bar (1078..1106) */
    in.screen_w = 960u; in.screen_h = 1280u; in.is_evf = 0u;
    mf_hud_compute_layout(&in, &lay);
    assert(lay.sharp_w == 240u);
    assert(lay.sharp_y >= 1110u && lay.sharp_y + lay.sharp_total_h <= 1180u);
}

static void test_canon_and_turn_hint_styles_and_ring_linkage(void)
{
    static uint8_t buf_a[262144];
    static uint8_t buf_b[262144];
    uint16_t rect_a[4], rect_b[4];
    uint32_t bytes_a = 0u, bytes_b = 0u;

    /* 1. Mode 1 (Canon): independent of ring_dir, green on IN_FOCUS, gray on NONE (always visible) */
    mf_hud_input_t in = {
        .screen_w = 1024u, .screen_h = 682u, .is_evf = 0u,
        .box_x = 494u, .box_y = 321u, .box_w = 36u, .box_h = 40u,
        .guide_on = MF_GUIDE_STYLE_CANON, .sharp_on = 1u, .ring_dir = 0u, .nr_always = 0u
    };
    mf_guide_snapshot_t snap = {
        .dir = MF_GUIDE_DIR_FAR, .spread_q8 = 200u, .source_mode = 1u, .valid = 1u
    };
    assert(mf_hud_compose_guide_sprite(&in, &snap, buf_a, sizeof(buf_a), rect_a, &bytes_a) == 1);
    in.ring_dir = 1u;
    assert(mf_hud_compose_guide_sprite(&in, &snap, buf_b, sizeof(buf_b), rect_b, &bytes_b) == 1);
    assert(bytes_a == bytes_b && memcmp(buf_a, buf_b, bytes_a) == 0); /* Canon ignores ring_dir */
    assert(sprite_has_rgb(buf_a, bytes_a, 0xFFu, 0xFFu, 0xFFu, 250) == 1);

    /* Canon IN_FOCUS -> green #22D35E */
    snap.dir = MF_GUIDE_DIR_IN_FOCUS; snap.spread_q8 = 0u;
    assert(mf_hud_compose_guide_sprite(&in, &snap, buf_a, sizeof(buf_a), rect_a, &bytes_a) == 1);
    assert(sprite_has_rgb(buf_a, bytes_a, 0x22u, 0xD3u, 0x5Eu, 250) == 1);

    /* Canon Searching (NONE, valid=0) -> stays visible in neutral gray #AAB2BA */
    snap.dir = MF_GUIDE_DIR_NONE; snap.valid = 0u;
    assert(mf_hud_compose_guide_sprite(&in, &snap, buf_a, sizeof(buf_a), rect_a, &bytes_a) == 1);
    assert(sprite_has_rgb(buf_a, bytes_a, 0xAAu, 0xB2u, 0xBAu, 240) == 1);

    /* 2. Mode 2 (Focus Ring Turn Hint): linked to ring_dir (N vs R flips orange left/right) */
    in.guide_on = MF_GUIDE_STYLE_TURN_HINT;
    in.ring_dir = 0u; /* Nikon standard (N) */
    snap.dir = MF_GUIDE_DIR_FAR; /* Back-focused -> need closer -> turn_right=1 -> LEFT arrow orange! */
    snap.valid = 1u; snap.spread_q8 = 200u;
    assert(mf_hud_compose_guide_sprite(&in, &snap, buf_a, sizeof(buf_a), rect_a, &bytes_a) == 1);

    FxSceneImage hdr;
    memcpy(&hdr, buf_a, sizeof(hdr));
    const uint8_t *pix = buf_a + hdr.pixels;
    uint32_t orange_left = 0u, orange_right = 0u;
    for (uint32_t y = 0u; y < hdr.height; ++y) {
        for (uint32_t x = 0u; x < hdr.width; ++x) {
            uint32_t o = (y * hdr.width + x) * 4u;
            if (pix[o] == 0xF5u && pix[o + 1u] == 0x9Eu && pix[o + 2u] == 0x0Bu && pix[o + 3u] == 0xFFu) {
                if (x < hdr.width / 2u) ++orange_left;
                else ++orange_right;
            }
        }
    }
    assert(orange_left > 20u && orange_right == 0u);

    /* Flip ring_dir=1 (R) -> same FAR optical error now highlights RIGHT arrow orange! */
    in.ring_dir = 1u;
    assert(mf_hud_compose_guide_sprite(&in, &snap, buf_b, sizeof(buf_b), rect_b, &bytes_b) == 1);
    memcpy(&hdr, buf_b, sizeof(hdr));
    pix = buf_b + hdr.pixels;
    orange_left = 0u; orange_right = 0u;
    for (uint32_t y = 0u; y < hdr.height; ++y) {
        for (uint32_t x = 0u; x < hdr.width; ++x) {
            uint32_t o = (y * hdr.width + x) * 4u;
            if (pix[o] == 0xF5u && pix[o + 1u] == 0x9Eu && pix[o + 2u] == 0x0Bu && pix[o + 3u] == 0xFFu) {
                if (x < hdr.width / 2u) ++orange_left;
                else ++orange_right;
            }
        }
    }
    assert(orange_right > 20u && orange_left == 0u);

    /* Edge-clipped focus box near top-left corner stays in bounds and passes fx_scene_validate */
    in.box_x = 10u; in.box_y = 10u; in.box_w = 36u; in.box_h = 40u;
    mf_meter_state_t meter;
    memset(&meter, 0, sizeof(meter));
    meter.valid = 1u; meter.fill_q8 = 180u;
    FxScene scene;
    FxSceneCommand cmds[8];
    assert(mf_hud_build_scene(&in, &snap, &meter, &scene, cmds, 8u, buf_a, sizeof(buf_a)) == 1);
    assert(fx_scene_validate(&scene) == FX_OK);

    /* Zero screen rejected */
    mf_hud_input_t zero_in;
    memset(&zero_in, 0, sizeof(zero_in));
    assert(mf_hud_build_scene(&zero_in, &snap, &meter, &scene, cmds, 8u, buf_a, sizeof(buf_a)) == 0);
}

static void test_plane3_box_observer_and_runtime_lifecycle(void)
{
    static uint8_t ybuf[256 * 256];
    for (uint32_t y = 0u; y < 256u; ++y) {
        for (uint32_t x = 0u; x < 256u; ++x) {
            ybuf[y * 256u + x] = (uint8_t)(((x ^ y) & 1u) ? 220u : 20u);
        }
    }
    memset(&mf_runtime_host_env, 0, sizeof(mf_runtime_host_env));
    mf_runtime_host_env.system_ready = 1u;
    mf_runtime_host_env.now_ms = 1000u;
    mf_runtime_host_env.mf_mode = 0u;
    mf_runtime_host_env.lens_type = 2u; /* CPU lens in MF mode */
    mf_runtime_host_env.dir_raw = Z8_MF_RAW_NONE; /* Searching state */
    mf_runtime_host_env.defocus_signed = Z8_MF_DEFOCUS_INVALID;
    mf_runtime_host_env.thresh = 100;
    mf_runtime_host_env.y_plane_ok = 1;
    mf_runtime_host_env.y_plane.seq = 5u;
    mf_runtime_host_env.y_plane.y_va = (uint64_t)(uintptr_t)ybuf;
    mf_runtime_host_env.y_plane.width = 256u;
    mf_runtime_host_env.y_plane.height = 256u;
    mf_runtime_host_env.y_plane.y_stride = 256u;
    mf_runtime_host_env.y_plane_still_valid = 1;

    /* Enable Mode 2 (Focus Ring Turn Hint) + Sharpness Bar with master=0 (CPU lens MF) */
    uint8_t cfg[5] = { 0u, MF_GUIDE_STYLE_TURN_HINT, 1u, 0u, 0u };
    mf_confirm_apply(cfg);
    assert(mf_confirm_enabled_flag == 0u); /* 4 non-CPU unlock hooks stay OFF */

    /* Feed synthetic Plane-3 af_frame (inline draw_mode=7) with black shadow, yellow face, and RED user box */
    uint8_t af_frame[0x38 + 3 * 16];
    memset(af_frame, 0, sizeof(af_frame));
    *(uint32_t *)(af_frame + 0x00) = 7u;      /* inline */
    *(int16_t  *)(af_frame + 0x0C) = 1024;    /* disp_w */
    *(int16_t  *)(af_frame + 0x0E) = 682;     /* disp_h */
    *(uint16_t *)(af_frame + 0x20) = 3u;      /* cnt */
    /* Record 0: black shadow */
    *(int16_t  *)(af_frame + 0x38 + 4)  = 100;
    *(int16_t  *)(af_frame + 0x38 + 6)  = 100;
    *(int16_t  *)(af_frame + 0x38 + 8)  = 40;
    *(int16_t  *)(af_frame + 0x38 + 10) = 40;
    *(uint32_t *)(af_frame + 0x38 + 12) = 5u; /* black */
    /* Record 1: yellow subject box far away */
    *(int16_t  *)(af_frame + 0x48 + 4)  = 800;
    *(int16_t  *)(af_frame + 0x48 + 6)  = 500;
    *(int16_t  *)(af_frame + 0x48 + 8)  = 80;
    *(int16_t  *)(af_frame + 0x48 + 10) = 80;
    *(uint32_t *)(af_frame + 0x48 + 12) = 3u; /* yellow */
    /* Record 2: RED active user MF box at (240, 200, 36, 40) -> center (258, 220) */
    *(int16_t  *)(af_frame + 0x58 + 4)  = 240;
    *(int16_t  *)(af_frame + 0x58 + 6)  = 200;
    *(int16_t  *)(af_frame + 0x58 + 8)  = 36;
    *(int16_t  *)(af_frame + 0x58 + 10) = 40;
    *(uint32_t *)(af_frame + 0x58 + 12) = 7u; /* Nikon red */
    mf_confirm_plane3_observe_c(1u, af_frame);

    /* Even with PDAF dir_raw == NONE (searching), Focus Guide MUST stay active in MF mode! */
    uint32_t sharp_st = 0u;
    uint32_t guide_st = z8_mf_confirm_overlay_poll(1024u, 682u, &sharp_st);
    assert(guide_st != 0u && sharp_st != 0u);

    static uint8_t sbuf[262144];
    uint16_t r[4];
    uint32_t bytes = 0u;
    assert(z8_mf_confirm_overlay_compose_guide(1024u, 682u, sbuf, sizeof(sbuf), r, &bytes) == 1);
    /* Guide must be centered right on the RED box center (258, 220) */
    uint32_t gcx = r[0] + r[2] / 2u;
    uint32_t gcy = r[1] + r[3] / 2u;
    assert(gcx >= 256u && gcx <= 260u && gcy >= 218u && gcy <= 222u);

    /* Move RED box to Video Wide-L at (500, 260, 292, 184) -> center (646, 352) */
    *(int16_t  *)(af_frame + 0x58 + 4)  = 500;
    *(int16_t  *)(af_frame + 0x58 + 6)  = 260;
    *(int16_t  *)(af_frame + 0x58 + 8)  = 292;
    *(int16_t  *)(af_frame + 0x58 + 10) = 184;
    mf_confirm_plane3_observe_c(1u, af_frame);
    mf_runtime_host_env.now_ms = 1050u;
    guide_st = z8_mf_confirm_overlay_poll(1024u, 682u, &sharp_st);
    assert(guide_st != 0u);
    assert(z8_mf_confirm_overlay_compose_guide(1024u, 682u, sbuf, sizeof(sbuf), r, &bytes) == 1);
    gcx = r[0] + r[2] / 2u;
    gcy = r[1] + r[3] / 2u;
    assert(gcx >= 644u && gcx <= 648u && gcy >= 350u && gcy <= 354u);
    /* Entire guide sprite (134x134) fits strictly INSIDE Wide-L (292x184) with zero collision */
    assert(r[0] > 500u && r[0] + r[2] < 500u + 292u);
    assert(r[1] > 260u && r[1] + r[3] < 260u + 184u);

    /* Verify stock Focus-Distance-style sharpness bar pixels */
    assert(z8_mf_confirm_overlay_compose_sharp(1024u, 682u, sbuf, sizeof(sbuf), r, &bytes) == 1);
    assert(r[1] >= 556u); /* Bottom-center below stock distance bar */
    assert(sprite_has_rgb(sbuf, bytes, 0xFFu, 0xFFu, 0xFFu, 255) == 1);
    assert(sprite_has_rgb(sbuf, bytes, 0x00u, 0x00u, 0x00u, 255) == 1);
    assert(sprite_has_rgb(sbuf, bytes, 0x54u, 0xDEu, 0xDCu, 1) == 0);

    /* Torn Pool 0 read (still_valid=0) must NOT alter sharp_st */
    mf_runtime_host_env.now_ms = 1100u;
    mf_runtime_host_env.y_plane_still_valid = 0;
    uint32_t sharp_before = sharp_st;
    (void)z8_mf_confirm_overlay_poll(1024u, 682u, &sharp_st);
    assert(sharp_st == sharp_before);

    /* Pool 0 silence > 300 ms resets mf_meter.valid so sharpness bar clears */
    mf_runtime_host_env.y_plane_ok = 0;
    mf_runtime_host_env.now_ms = 1450u;
    (void)z8_mf_confirm_overlay_poll(1024u, 682u, &sharp_st);
    assert(sharp_st == 0u);

    /* Shutdown -> 0, resume -> restores active */
    extern void mf_confirm_shutdown(void);
    extern void mf_confirm_resume(void);
    mf_confirm_shutdown();
    mf_runtime_host_env.now_ms = 1500u;
    assert(z8_mf_confirm_overlay_poll(1024u, 682u, &sharp_st) == 0u && sharp_st == 0u);
    mf_confirm_resume();
    mf_runtime_host_env.y_plane_ok = 1;
    mf_runtime_host_env.y_plane_still_valid = 1;
    mf_runtime_host_env.now_ms = 1550u;
    assert(z8_mf_confirm_overlay_poll(1024u, 682u, &sharp_st) != 0u && sharp_st != 0u);

    /* Switching CPU lens to AF-C (mf_mode=2) immediately hides both HUD layers */
    mf_runtime_host_env.mf_mode = 2u;
    mf_runtime_host_env.now_ms = 1650u;
    assert(z8_mf_confirm_overlay_poll(1024u, 682u, &sharp_st) == 0u && sharp_st == 0u);

    /* Safe Bypass (system_ready=0) immediately returns 0 */
    mf_runtime_host_env.mf_mode = 0u;
    mf_runtime_host_env.system_ready = 0u;
    mf_runtime_host_env.now_ms = 1700u;
    assert(z8_mf_confirm_overlay_poll(1024u, 682u, &sharp_st) == 0u && sharp_st == 0u);
}

static void test_hud_stock_hif_font_raster(void)
{
    const char *stock_path = getenv("Z8_STOCK_MAIN");
    if (!stock_path || !stock_path[0]) return;
    FILE *f = fopen(stock_path, "rb");
    if (!f) return;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return; }
    long sz = ftell(f);
    if (sz < 0x02C00000L || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return; }
    uint8_t *rom = (uint8_t *)malloc((size_t)sz);
    assert(rom != NULL);
    assert(fread(rom, 1u, (size_t)sz, f) == (size_t)sz);
    fclose(f);

    uint64_t base = UINT64_C(0x40160000);
    uint64_t fva = 0u;
    uint32_t fsz = 0u;
    memcpy(&fva, rom + (UINT64_C(0x42DEC310) - base) + 20u * 8u, 8u);
    memcpy(&fsz, rom + (UINT64_C(0x42DEC3D0) - base) + 20u * 4u, 4u);
    assert(fva >= base && (fva - base) + fsz <= (uint64_t)sz);
    mf_hud_set_stock_font_blob(rom + (fva - base), fsz);

    mf_hud_input_t in = {
        .screen_w = 1024u, .screen_h = 682u, .is_evf = 0u,
        .box_x = 494u, .box_y = 321u, .box_w = 36u, .box_h = 40u,
        .guide_on = MF_GUIDE_STYLE_CANON, .sharp_on = 1u, .ring_dir = 0u, .nr_always = 1u
    };
    mf_meter_state_t meter;
    memset(&meter, 0, sizeof(meter));
    meter.valid = 1u;
    meter.fill_q8 = 160u;

    static uint8_t sbuf[65536];
    uint16_t r[4];
    uint32_t bytes = 0u;
    for (uint8_t dir = 0u; dir <= 1u; ++dir) {
        in.ring_dir = dir;
        assert(mf_hud_compose_sharp_sprite(&in, &meter, sbuf, (uint32_t)sizeof(sbuf), r, &bytes) == 1);
        int aa_cnt = 0;
        for (uint32_t off = sizeof(FxSceneImage); off + 4u <= bytes; off += 4u) {
            if (sbuf[off + 3u] > 0u && sbuf[off + 3u] < 0xFFu) ++aa_cnt;
        }
        assert(aa_cnt >= 20);
    }
    mf_hud_set_stock_font_blob(NULL, 0u);
    free(rom);
}

static void put_p3_rec(uint8_t *dst, int16_t bx, int16_t by, int16_t bw, int16_t bh, uint32_t col)
{
    memset(dst, 0, 16u);
    *(int16_t  *)(dst + 4u)  = bx;
    *(int16_t  *)(dst + 6u)  = by;
    *(int16_t  *)(dst + 8u)  = bw;
    *(int16_t  *)(dst + 10u) = bh;
    *(uint32_t *)(dst + 12u) = col;
}

static void test_plane3_thin_edges_and_wide_area(void)
{
    memset(&mf_runtime_host_env, 0, sizeof(mf_runtime_host_env));
    mf_runtime_host_env.system_ready = 1u;
    mf_runtime_host_env.now_ms = 2000u;
    mf_runtime_host_env.mf_mode = 0u;
    mf_runtime_host_env.defocus_signed = Z8_MF_DEFOCUS_INVALID;
    mf_runtime_host_env.thresh = 100;

    /* Test BOTH Mode 1 (Canon) and Mode 2 (Turn Hint) tracking Nikon's real draw_mode=1
     * 4-edge 2 px single-point focus box + stale 5th tail record beyond cnt! */
    uint8_t recs[6 * 16];
    memset(recs, 0, sizeof(recs));
    put_p3_rec(recs + 0 * 16, 238, 322, 36, 2, 2u); /* top edge */
    put_p3_rec(recs + 1 * 16, 238, 322, 2, 40, 2u); /* left edge */
    put_p3_rec(recs + 2 * 16, 272, 322, 2, 40, 2u); /* right edge */
    put_p3_rec(recs + 3 * 16, 238, 360, 36, 2, 2u); /* bottom edge */
    put_p3_rec(recs + 4 * 16, 494, 360, 36, 2, 2u); /* stale record beyond cnt=4 -> MUST ignore */

    uint8_t af_frame[0x40];
    memset(af_frame, 0, sizeof(af_frame));
    *(uint32_t *)(af_frame + 0x00) = 1u;    /* draw_mode=1 single-point */
    *(int16_t  *)(af_frame + 0x0C) = 1024;
    *(int16_t  *)(af_frame + 0x0E) = 682;
    uintptr_t arr_ptr = (uintptr_t)recs;
    memcpy(af_frame + 0x18, &arr_ptr, sizeof(arr_ptr));
    *(uint16_t *)(af_frame + 0x20) = 4u;    /* cnt=4 */

    mf_confirm_plane3_observe_c(1u, af_frame);

    /* Switch to Mode 1 (Canon) on LCD 720x480 global overlay viewport */
    uint8_t cfg_canon[5] = { 1u, MF_GUIDE_STYLE_CANON, 1u, 0u, 0u };
    mf_confirm_apply(cfg_canon);
    uint32_t sharp_st = 0u;
    assert(z8_mf_confirm_overlay_poll(720u, 480u, &sharp_st) != 0u);

    static uint8_t sbuf[262144];
    uint16_t r[4];
    uint32_t bytes = 0u;
    assert(z8_mf_confirm_overlay_compose_guide(720u, 480u, sbuf, sizeof(sbuf), r, &bytes) == 1);
    /* Union box (238,322,36,40) scaled 1024x682 -> 720x480:
     * sx=167, sy=226, sw=25, sh=28 -> center (179, 240).
     * Canon window: x in [179-81, 179+81] = [98, 260], y in [240-81, 240+4] = [159, 244]. */
    assert(r[0] >= 96u && r[0] <= 100u);
    assert(r[0] + r[2] / 2u >= 177u && r[0] + r[2] / 2u <= 181u);
    assert(r[1] + r[3] >= 242u && r[1] + r[3] <= 246u);

    /* Now test draw_mode=7 (Video Wide-L) where outer Wide-L box lives in *(f + 0x18)
     * as 4 corner/edge bars while inline f + 0x38 is empty (MF mode, no detected faces). */
    memset(recs, 0, sizeof(recs));
    put_p3_rec(recs + 0 * 16, 620, 120, 200, 3, 7u); /* top */
    put_p3_rec(recs + 1 * 16, 620, 120, 3, 140, 7u); /* left */
    put_p3_rec(recs + 2 * 16, 817, 120, 3, 140, 7u); /* right */
    put_p3_rec(recs + 3 * 16, 620, 257, 200, 3, 7u); /* bottom */
    *(uint32_t *)(af_frame + 0x00) = 7u; /* draw_mode=7 Wide-Area */
    *(uint16_t *)(af_frame + 0x20) = 4u;
    mf_confirm_plane3_observe_c(1u, af_frame);

    mf_runtime_host_env.now_ms = 2100u;
    uint8_t cfg_hint[5] = { 1u, MF_GUIDE_STYLE_TURN_HINT, 1u, 1u, 1u };
    mf_confirm_apply(cfg_hint);
    assert(z8_mf_confirm_overlay_poll(720u, 480u, &sharp_st) != 0u);
    assert(z8_mf_confirm_overlay_compose_guide(720u, 480u, sbuf, sizeof(sbuf), r, &bytes) == 1);
    /* Wide-L union (620,120,200,140) scaled 1024x682 -> 720x480:
     * sx=435, sy=84, sw=140, sh=98 -> center (505, 133). */
    uint32_t gcx = r[0] + r[2] / 2u;
    uint32_t gcy = r[1] + r[3] / 2u;
    assert(gcx >= 503u && gcx <= 507u && gcy >= 131u && gcy <= 135u);

    /* Extreme top-left corner clip (box at 0,0,36,40) in BOTH Canon & Turn Hint modes */
    memset(recs, 0, sizeof(recs));
    put_p3_rec(recs + 0 * 16, 0, 0, 36, 2, 7u);
    put_p3_rec(recs + 1 * 16, 0, 0, 2, 40, 7u);
    put_p3_rec(recs + 2 * 16, 34, 0, 2, 40, 7u);
    put_p3_rec(recs + 3 * 16, 0, 38, 36, 2, 7u);
    *(uint32_t *)(af_frame + 0x00) = 1u;
    mf_confirm_plane3_observe_c(1u, af_frame);
    for (uint8_t style = 1u; style <= 2u; ++style) {
        uint8_t c[5] = { 1u, style, 1u, 0u, 0u };
        mf_confirm_apply(c);
        mf_runtime_host_env.now_ms += 50u;
        assert(z8_mf_confirm_overlay_poll(720u, 480u, &sharp_st) != 0u);
        assert(z8_mf_confirm_overlay_compose_guide(720u, 480u, sbuf, sizeof(sbuf), r, &bytes) == 1);
        assert(r[0] == 0u && r[1] == 0u && r[2] > 0u && r[3] > 0u);
    }
}

static void test_fast_move_coalesce_and_guide_sprite_cache(void)
{
    memset(&mf_runtime_host_env, 0, sizeof(mf_runtime_host_env));
    mf_runtime_host_env.system_ready = 1u;
    mf_runtime_host_env.now_ms = 5000u;
    mf_runtime_host_env.mf_mode = 0u;
    mf_runtime_host_env.defocus_signed = Z8_MF_DEFOCUS_INVALID;
    mf_runtime_host_env.thresh = 100;

    uint8_t cfg[5] = { 1u, MF_GUIDE_STYLE_CANON, 1u, 0u, 0u };
    mf_confirm_apply(cfg);

    uint8_t recs[4 * 16];
    uint8_t af_frame[0x40];
    memset(af_frame, 0, sizeof(af_frame));
    *(uint32_t *)(af_frame + 0x00) = 1u;
    *(int16_t  *)(af_frame + 0x0C) = 1024;
    *(int16_t  *)(af_frame + 0x0E) = 682;
    uintptr_t arr_ptr = (uintptr_t)recs;
    memcpy(af_frame + 0x18, &arr_ptr, sizeof(arr_ptr));
    *(uint16_t *)(af_frame + 0x20) = 4u;

    /* Initial interior box at (400, 300, 36, 40) */
    put_p3_rec(recs + 0 * 16, 400, 300, 36, 2, 2u);
    put_p3_rec(recs + 1 * 16, 400, 300, 2, 40, 2u);
    put_p3_rec(recs + 2 * 16, 434, 300, 2, 40, 2u);
    put_p3_rec(recs + 3 * 16, 400, 338, 36, 2, 2u);
    mf_confirm_plane3_observe_c(1u, af_frame);

    uint32_t sharp_st = 0u;
    uint32_t tok0 = z8_mf_confirm_overlay_poll(720u, 480u, &sharp_st);
    assert(tok0 != 0u);

    static uint8_t sbuf[262144];
    memset(sbuf, 0, sizeof(FxSceneImage));
    uint16_t r0[4], r1[4];
    uint32_t bytes0 = 0u, bytes1 = 0u;
    assert(z8_mf_confirm_overlay_compose_guide(720u, 480u, sbuf, sizeof(sbuf), r0, &bytes0) == 1);

    /* Move box at +5 ms (< 8 ms coalesce cap): must stay coalesced */
    put_p3_rec(recs + 0 * 16, 540, 300, 36, 2, 2u);
    put_p3_rec(recs + 1 * 16, 540, 300, 2, 40, 2u);
    put_p3_rec(recs + 2 * 16, 574, 300, 2, 40, 2u);
    put_p3_rec(recs + 3 * 16, 540, 338, 36, 2, 2u);
    mf_confirm_plane3_observe_c(1u, af_frame);
    mf_runtime_host_env.now_ms = 5005u;
    uint32_t tok_coalesced = z8_mf_confirm_overlay_poll(720u, 480u, &sharp_st);
    assert(tok_coalesced == tok0);

    /* At +9 ms (>= 8 ms, still well below 33 ms): MUST update immediately! */
    mf_runtime_host_env.now_ms = 5009u;
    uint32_t tok_fast = z8_mf_confirm_overlay_poll(720u, 480u, &sharp_st);
    assert(tok_fast != 0u && tok_fast != tok0);

    /* Inject a harmless sentinel byte in a transparent corner pixel (0,0) of sbuf:
     * on interior cache hit, compose_guide skips re-rasterization and preserves sbuf,
     * while updating out_rect to the moved box center! */
    sbuf[sizeof(FxSceneImage) + 0u] = 0xA5u;
    assert(z8_mf_confirm_overlay_compose_guide(720u, 480u, sbuf, sizeof(sbuf), r1, &bytes1) == 1);
    assert(bytes1 == bytes0);
    assert(r1[0] > r0[0] + 80u); /* moved right ~98 px in 720x480 space */
    assert(sbuf[sizeof(FxSceneImage) + 0u] == 0xA5u); /* verified zero-copy cache hit */

    /* Switching style (Canon -> Turn Hint) MUST miss cache and overwrite sbuf cleanly */
    cfg[1] = MF_GUIDE_STYLE_TURN_HINT;
    mf_confirm_apply(cfg);
    mf_runtime_host_env.now_ms = 5050u;
    assert(z8_mf_confirm_overlay_poll(720u, 480u, &sharp_st) != 0u);
    assert(z8_mf_confirm_overlay_compose_guide(720u, 480u, sbuf, sizeof(sbuf), r1, &bytes1) == 1);
    assert(sbuf[sizeof(FxSceneImage) + 0u] == 0u); /* cache missed and re-rasterized */

    /* Freshly zeroed header (simulating reallocated L->buf) MUST miss cache and re-render */
    sbuf[sizeof(FxSceneImage) + 0u] = 0x5Au;
    memset(sbuf, 0, sizeof(FxSceneImage));
    assert(z8_mf_confirm_overlay_compose_guide(720u, 480u, sbuf, sizeof(sbuf), r1, &bytes1) == 1);
    assert(sbuf[sizeof(FxSceneImage) + 0u] == 0u);
}

int main(void)
{
    test_bottom_sharpness_placement_and_clear_top();
    test_canon_and_turn_hint_styles_and_ring_linkage();
    test_plane3_box_observer_and_runtime_lifecycle();
    test_plane3_thin_edges_and_wide_area();
    test_fast_move_coalesce_and_guide_sprite_cache();
    test_hud_stock_hif_font_raster();
    printf("PASS: test_mf_hud_host\n");
    return 0;
}
