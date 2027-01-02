/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "fd_format.h"

static void test_fd_q8_formatting_and_boundaries(void)
{
    fd_reading_t r;
    fd_format_distance_q8(0u, 0u, &r);
    assert(r.valid == 0u);

    /* 0.44 m: 113 / 256 = 0.4414 m -> "0.44 m" */
    fd_format_distance_q8(113u, 0u, &r);
    assert(r.valid == 1u && r.is_infinity == 0u && strcmp(r.text, "0.44 m") == 0);

    /* 2.85 m: 730 / 256 = 2.8515 m -> "2.85 m" */
    fd_format_distance_q8(730u, 0u, &r);
    assert(r.valid == 1u && strcmp(r.text, "2.85 m") == 0);

    /* 12.40 m: 3174 / 256 = 12.3984 m -> "12.40 m" */
    fd_format_distance_q8(3174u, 0u, &r);
    assert(r.valid == 1u && strcmp(r.text, "12.40 m") == 0);

    /* Tiny non-zero Q8 = 1 -> "0.00 m", and infinity 0x7FFFFFFF */
    fd_format_distance_q8(1u, 0u, &r);
    assert(r.valid == 1u && r.is_infinity == 0u && strcmp(r.text, "0.00 m") == 0);

    fd_format_distance_q8(0x7FFFFFFFu, 0u, &r);
    assert(r.valid == 1u && r.is_infinity == 1u);

    /* Large non-infinity 0x658C00 does not overflow 32-bit math */
    fd_format_distance_q8(0x658C00u, 0u, &r);
    assert(r.valid == 1u && r.is_infinity == 0u && r.cm == 2599600u);
    assert(strcmp(r.text, "25996.00 m") == 0);
}

static void test_fd_scale_visibility_power_zoom_exclusion_and_anchor(void)
{
    fd_scale_state_t st = {
        .focus_bar_active = 1u, .power_zoom_active = 0u,
        .is_evf = 0u, .is_video = 0u, .portrait_rot = 0u,
        .screen_w = 720u, .screen_h = 480u
    };
    fd_anchor_t a;
    fd_compute_anchor(&st, 0u, &a);
    assert(a.visible == 1u);
    /* Centered above LCD bar (246, 366, 474, 388) with 5..8 px gap */
    assert(a.x + a.w / 2u == (246u + 474u) / 2u);
    assert(a.y + a.h <= 366u - 5u && a.y + a.h >= 366u - 8u);

    /* Power Zoom active hides focus distance immediately */
    st.power_zoom_active = 1u;
    fd_compute_anchor(&st, 0u, &a);
    assert(a.visible == 0u);

    /* Scale bar timeout hides focus distance immediately */
    st.power_zoom_active = 0u;
    st.focus_bar_active = 0u;
    fd_compute_anchor(&st, 0u, &a);
    assert(a.visible == 0u);

    /* EVF photo & video portrait stays strictly in bounds */
    st.focus_bar_active = 1u;
    st.is_evf = 1u;
    st.portrait_rot = 1u;
    st.screen_w = 1280u;
    st.screen_h = 960u;
    fd_compute_anchor(&st, 1u, &a);
    assert(a.visible == 1u && a.x + a.w <= 1280u && a.y + a.h <= 960u);

    st.is_video = 1u;
    st.portrait_rot = 0u;
    fd_compute_anchor(&st, 0u, &a);
    assert(a.visible == 1u && a.y + a.h == 664u - 8u);
}

#include "fd_hud.h"

static void test_fd_hud_scene_digits_and_infinity(void)
{
    fd_reading_t r;
    fd_format_distance_q8(730u, 0u, &r);
    fd_anchor_t a = { .visible = 1u, .x = 300u, .y = 334u, .w = 120u, .h = 26u };
    FxScene scene;
    FxSceneCommand cmds[24];
    static uint8_t img_buf[32768];
    assert(fd_hud_build_scene(&r, &a, 720u, 480u, 0u, &scene, cmds, 24u,
                              img_buf, (uint32_t)sizeof(img_buf)) == 1);
    assert(cmds[0].kind == FX_SCENE_CLEAR && cmds[0].x == FX_SCENE_KEEP);
    assert(fx_scene_validate(&scene) == FX_OK);
    assert(scene.data_bytes > sizeof(FxSceneImage));

    /* Verify white foreground pixels exist for digits */
    int white_digits = 0;
    for (uint32_t off = sizeof(FxSceneImage); off + 4u <= scene.data_bytes; off += 4u) {
        if (img_buf[off] == 0xFFu && img_buf[off + 1u] == 0xFFu &&
            img_buf[off + 2u] == 0xFFu && img_buf[off + 3u] == 0xFFu) {
            white_digits++;
        }
    }
    assert(white_digits > 20);

    /* Infinity glyph sprite */
    fd_format_distance_q8(0x7FFFFFFFu, 0u, &r);
    fd_anchor_t a_inf = { .visible = 1u, .x = 340u, .y = 334u, .w = 40u, .h = 26u };
    assert(fd_hud_build_scene(&r, &a_inf, 720u, 480u, 0u, &scene, cmds, 24u,
                              img_buf, (uint32_t)sizeof(img_buf)) == 1);
    assert(fx_scene_validate(&scene) == FX_OK);
    int white_inf = 0;
    for (uint32_t off = sizeof(FxSceneImage); off + 4u <= scene.data_bytes; off += 4u) {
        if (img_buf[off] == 0xFFu && img_buf[off + 1u] == 0xFFu &&
            img_buf[off + 2u] == 0xFFu && img_buf[off + 3u] == 0xFFu) {
            white_inf++;
        }
    }
    assert(white_inf > 20);
}

int main(void)
{
    test_fd_q8_formatting_and_boundaries();
    test_fd_scale_visibility_power_zoom_exclusion_and_anchor();
    test_fd_hud_scene_digits_and_infinity();
    printf("PASS: test_focus_distance_host\n");
    return 0;
}
