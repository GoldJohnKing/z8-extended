/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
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
    assert(lay.sharp_w == 136u && lay.sharp_h == 12u);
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

int main(void)
{
    test_hud_top_edge_flip_and_clearance();
    test_hud_scene_validation_colors_and_portrait();
    printf("PASS: test_mf_hud_host\n");
    return 0;
}
