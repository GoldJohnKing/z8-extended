/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mf_hud.h"

static void test_hud_top_edge_flip_and_clearance(void)
{
    mf_hud_input_t in = {
        .screen_w = 1024u, .screen_h = 682u, .is_evf = 0u, .portrait_rot = 0u,
        .box_x = 460u, .box_y = 200u, .box_w = 100u, .box_h = 100u,
        .guide_on = 1u, .sharp_on = 1u, .ring_dir = 0u, .nr_always = 1u
    };
    mf_hud_layout_t lay;
    mf_hud_compute_layout(&in, &lay);
    assert(lay.guide_flipped == 0u);
    assert(lay.guide_y + lay.guide_h + 6u == in.box_y);
    assert(lay.sharp_w == 180u && lay.sharp_h == 20u);
    /* >= 24 px horizontal clearance from top-right badge zone (x >= screen_w - 220) */
    assert(lay.sharp_x + lay.sharp_w + 24u <= in.screen_w - 220u);

    /* Top edge < 36 px forces flip below active AF box */
    in.box_y = 24u;
    mf_hud_compute_layout(&in, &lay);
    assert(lay.guide_flipped == 1u);
    assert(lay.guide_y >= in.box_y + in.box_h + 6u);

    /* Overlap with sharpness bar also forces flip below active AF box */
    in.box_y = 44u;
    in.box_x = lay.sharp_x;
    mf_hud_compute_layout(&in, &lay);
    assert(lay.guide_flipped == 1u);
}

static void test_hud_scene_validation_colors_and_portrait(void)
{
    mf_hud_input_t in = {
        .screen_w = 1280u, .screen_h = 960u, .is_evf = 1u, .portrait_rot = 1u,
        .box_x = 500u, .box_y = 400u, .box_w = 120u, .box_h = 120u,
        .guide_on = 1u, .sharp_on = 1u, .ring_dir = 1u, .nr_always = 0u
    };
    mf_guide_snapshot_t snap = {
        .dir = MF_GUIDE_DIR_IN_FOCUS, .spread_q8 = 0u,
        .source_mode = 1u, .valid = 1u, .timestamp_ms = 500u
    };
    mf_meter_state_t meter;
    memset(&meter, 0, sizeof(meter));
    meter.valid = 1u;
    meter.fill_q8 = 180u;

    FxScene scene;
    FxSceneCommand cmds[32];
    static uint8_t img_buf[65536];
    int ok = mf_hud_build_scene(&in, &snap, &meter, &scene, cmds, 32u,
                                img_buf, (uint32_t)sizeof(img_buf));
    assert(ok == 1);
    assert(cmds[0].kind == FX_SCENE_CLEAR && cmds[0].x == FX_SCENE_KEEP);
    assert(fx_scene_validate(&scene) == FX_OK);
    assert(scene.data_bytes > sizeof(FxSceneImage));

    /* Verify Nikon green (#22C55E -> R=0x22, G=0xC5, B=0x5E) exists in RGBA8 sprite */
    int found_green = 0;
    for (uint32_t off = sizeof(FxSceneImage); off + 4u <= scene.data_bytes; off += 4u) {
        if (img_buf[off + 0u] == 0x22u && img_buf[off + 1u] == 0xC5u &&
            img_buf[off + 2u] == 0x5Eu && img_buf[off + 3u] == 0xFFu) {
            found_green = 1;
            break;
        }
    }
    assert(found_green == 1);

    /* Dirty hash changes when spread or ring_dir changes */
    uint32_t h1 = mf_hud_dirty_hash(&in, &snap, &meter);
    snap.dir = MF_GUIDE_DIR_NEAR;
    snap.spread_q8 = 140u;
    uint32_t h2 = mf_hud_dirty_hash(&in, &snap, &meter);
    assert(h1 != h2);
    assert(mf_hud_build_scene(&in, &snap, &meter, &scene, cmds, 32u,
                              img_buf, (uint32_t)sizeof(img_buf)) == 1);
    assert(fx_scene_validate(&scene) == FX_OK);
}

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
    uint8_t  cam_pose;
    int      y_plane_ok;
    Z8Layer0YPlane y_plane;
    int      y_plane_still_valid;
} mf_runtime_host_env_t;

mf_runtime_host_env_t mf_runtime_host_env;

static void test_hud_transposed_portrait_edges_and_standalone_nr(void)
{
    /* Zero screen rejected */
    mf_hud_input_t in;
    memset(&in, 0, sizeof(in));
    mf_guide_snapshot_t snap = { .dir = MF_GUIDE_DIR_IN_FOCUS, .spread_q8 = 0u, .source_mode = 1u, .valid = 1u };
    mf_meter_state_t meter;
    memset(&meter, 0, sizeof(meter));
    FxScene scene;
    FxSceneCommand cmds[8];
    static uint8_t buf[65536];
    uint16_t rect[4];
    uint32_t bytes = 0u;
    assert(mf_hud_build_scene(&in, &snap, &meter, &scene, cmds, 8u, buf, sizeof(buf)) == 0);
    assert(mf_hud_compose_guide_sprite(&in, &snap, buf, sizeof(buf), rect, &bytes) == 0);

    /* Transposed EVF portrait 960x1280: must classify as EVF (sharp_w == 184) and project AF box */
    uint16_t bx = 0u, by = 0u, bw = 0u, bh = 0u;
    mf_hud_project_af_box(1024, 2048, 400, 400, 960u, 1280u, 1u, &bx, &by, &bw, &bh);
    assert(bx + bw <= 960u && by + bh <= 1280u);
    assert(by + bh / 2u >= 940u && by + bh / 2u <= 980u);

    in.screen_w = 960u;
    in.screen_h = 1280u;
    in.is_evf = 0u; /* Must still detect EVF via vh >= 1200 */
    in.box_x = bx; in.box_y = by; in.box_w = bw; in.box_h = bh;
    in.guide_on = 1u; in.sharp_on = 1u;
    mf_hud_layout_t lay;
    mf_hud_compute_layout(&in, &lay);
    assert(lay.sharp_w == 240u);
    assert(lay.guide_flipped == 0u);
    assert(lay.guide_y + lay.guide_h == by - 8u);

    /* Standalone N/R badge (sharp_on=0, nr_always=1) produces sprite and repels overlapping Focus Guide */
    in.screen_w = 720u; in.screen_h = 480u; in.is_evf = 0u;
    in.sharp_on = 0u; in.nr_always = 1u; in.ring_dir = 1u;
    in.box_x = 340u; in.box_y = 40u; in.box_w = 40u; in.box_h = 40u;
    mf_hud_compute_layout(&in, &lay);
    assert(lay.sharp_total_w > 0u && lay.guide_flipped == 1u);
    assert(mf_hud_compose_sharp_sprite(&in, &meter, buf, sizeof(buf), rect, &bytes) == 1);
    assert(rect[0] + rect[2] <= 720u && rect[1] + rect[3] <= 480u && bytes > sizeof(FxSceneImage));
}

static void test_mf_runtime_lifecycle_safebypass_and_pool0_torn_stale(void)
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
    mf_runtime_host_env.lens_type = 0u;
    mf_runtime_host_env.dir_raw = Z8_MF_RAW_POS;
    mf_runtime_host_env.defocus_signed = 400;
    mf_runtime_host_env.thresh = 100;
    mf_runtime_host_env.af_q12[0] = 2048; mf_runtime_host_env.af_q12[1] = 2048;
    mf_runtime_host_env.af_q12[2] = 400;  mf_runtime_host_env.af_q12[3] = 400;
    mf_runtime_host_env.y_plane_ok = 1;
    mf_runtime_host_env.y_plane.seq = 5u;
    mf_runtime_host_env.y_plane.y_va = (uint64_t)(uintptr_t)ybuf;
    mf_runtime_host_env.y_plane.width = 256u;
    mf_runtime_host_env.y_plane.height = 256u;
    mf_runtime_host_env.y_plane.y_stride = 256u;
    mf_runtime_host_env.y_plane_still_valid = 1;

    uint8_t cfg[5] = { 1u, 1u, 1u, 0u, 0u };
    mf_confirm_apply(cfg);

    uint32_t sharp_st = 0u;
    uint32_t guide_st = z8_mf_confirm_overlay_poll(960u, 1280u, &sharp_st);
    assert(guide_st != 0u && sharp_st != 0u);

    static uint8_t sbuf[65536];
    uint16_t r[4];
    uint32_t bytes = 0u;
    assert(z8_mf_confirm_overlay_compose_guide(960u, 1280u, sbuf, sizeof(sbuf), r, &bytes) == 1);
    assert(r[0] + r[2] <= 960u && r[1] + r[3] <= 1280u);
    assert(z8_mf_confirm_overlay_compose_sharp(960u, 1280u, sbuf, sizeof(sbuf), r, &bytes) == 1);
    assert(r[2] >= 240u && r[0] + r[2] <= 960u);

    /* Torn Pool 0 read (still_valid=0) must NOT corrupt peak/smooth */
    mf_runtime_host_env.now_ms = 1100u;
    mf_runtime_host_env.y_plane_still_valid = 0;
    uint32_t sharp_before = sharp_st;
    (void)z8_mf_confirm_overlay_poll(960u, 1280u, &sharp_st);
    assert(sharp_st == sharp_before);

    /* Pool 0 silence > 300 ms resets mf_meter.valid so sharpness bar clears */
    mf_runtime_host_env.y_plane_ok = 0;
    mf_runtime_host_env.now_ms = 1450u;
    (void)z8_mf_confirm_overlay_poll(960u, 1280u, &sharp_st);
    assert(sharp_st == 0u);

    /* Shutdown -> 0, resume -> restores active */
    extern void mf_confirm_shutdown(void);
    extern void mf_confirm_resume(void);
    mf_confirm_shutdown();
    mf_runtime_host_env.now_ms = 1500u;
    assert(z8_mf_confirm_overlay_poll(960u, 1280u, &sharp_st) == 0u && sharp_st == 0u);
    mf_confirm_resume();
    mf_runtime_host_env.y_plane_ok = 1;
    mf_runtime_host_env.y_plane_still_valid = 1;
    mf_runtime_host_env.now_ms = 1550u;
    assert(z8_mf_confirm_overlay_poll(960u, 1280u, &sharp_st) != 0u && sharp_st != 0u);

    /* CPU lens (lens_type=2) in MF mode with master_enable=0 MUST still show Focus Guide & Sharpness Indicator */
    uint8_t cpu_mf_cfg[5] = { 0u, 1u, 1u, 0u, 0u };
    mf_confirm_apply(cpu_mf_cfg);
    assert(mf_confirm_enabled_flag == 0u); /* 4 non-CPU unlock hooks stay OFF */
    mf_runtime_host_env.lens_type = 2u;    /* Electronic Z lens */
    mf_runtime_host_env.mf_mode = 0u;      /* MF mode */
    mf_runtime_host_env.now_ms = 1600u;
    guide_st = z8_mf_confirm_overlay_poll(960u, 1280u, &sharp_st);
    assert(guide_st != 0u && sharp_st != 0u);

    /* Verify stock Focus-Distance-style sharpness bar: transparent background,
     * 2 px pure-black outer stroke (#000000FF), pure-white U-bracket & fill (#FFFFFFFF),
     * zero cyan (#54DEDC), and smooth antialiased N/R pixels (0 < alpha < 255). */
    assert(z8_mf_confirm_overlay_compose_sharp(960u, 1280u, sbuf, sizeof(sbuf), r, &bytes) == 1);
    int found_white = 0, found_black = 0, found_trans = 0, found_aa = 0, found_cyan = 0;
    for (uint32_t off = sizeof(FxSceneImage); off + 4u <= bytes; off += 4u) {
        uint8_t pr = sbuf[off], pg = sbuf[off + 1u], pb = sbuf[off + 2u], pa = sbuf[off + 3u];
        if (pr == 0xFFu && pg == 0xFFu && pb == 0xFFu && pa == 0xFFu) found_white = 1;
        if (pr == 0x00u && pg == 0x00u && pb == 0x00u && pa == 0xFFu) found_black = 1;
        if (pa == 0x00u) found_trans = 1;
        if (pa > 0u && pa < 0xFFu) found_aa = 1;
        if (pr == 0x54u && pg == 0xDEu && pb == 0xDCu) found_cyan = 1;
    }
    assert(found_white == 1 && found_black == 1 && found_trans == 1 && found_aa == 1 && found_cyan == 0);

    /* Switching CPU lens to AF-C (mf_mode=2) immediately hides both HUD layers */
    mf_runtime_host_env.mf_mode = 2u;
    mf_runtime_host_env.now_ms = 1650u;
    assert(z8_mf_confirm_overlay_poll(960u, 1280u, &sharp_st) == 0u && sharp_st == 0u);

    /* Safe Bypass (system_ready=0) immediately returns 0 */
    mf_runtime_host_env.mf_mode = 0u;
    mf_runtime_host_env.system_ready = 0u;
    mf_runtime_host_env.now_ms = 1700u;
    assert(z8_mf_confirm_overlay_poll(960u, 1280u, &sharp_st) == 0u && sharp_st == 0u);

    uint8_t off[5] = { 0u, 0u, 0u, 0u, 0u };
    mf_confirm_apply(off);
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
        .box_x = 460u, .box_y = 300u, .box_w = 100u, .box_h = 100u,
        .guide_on = 1u, .sharp_on = 1u, .ring_dir = 0u, .nr_always = 1u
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

int main(void)
{
    test_hud_top_edge_flip_and_clearance();
    test_hud_scene_validation_colors_and_portrait();
    test_hud_transposed_portrait_edges_and_standalone_nr();
    test_mf_runtime_lifecycle_safebypass_and_pool0_torn_stale();
    test_hud_stock_hif_font_raster();
    printf("PASS: test_mf_hud_host\n");
    return 0;
}
