/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

extern void live_ui_menu_text(int32_t, int32_t, const uint16_t **, uint32_t *);
extern int z8_media_live_shutter_is_wanted(void);

static int stock, extension;
#ifndef Z8_NO_LIVE_PHOTO
static int want;
int live_shutter_is_wanted(void) { return want; }
#endif

void live_old_menu_text(int32_t lang, int32_t id, const uint16_t **text, uint32_t *bytes) {
    ++stock;
}
int v71r7_photo_menu_lookup_text(int32_t lang, uint32_t id, const uint16_t **text, uint32_t *bytes) {
    return 0;
}
int v71nf_ext_menu_lookup_text(int32_t lang, uint32_t id, const uint16_t **text, uint32_t *bytes) {
    ++extension;
    return id >= 0x1F70u;
}

int main(void) {
    const uint16_t *text = NULL;
    uint32_t bytes = 0;
    for (int id = 0x1F70; id <= 0x1F85; ++id)
        live_ui_menu_text(0, id, &text, &bytes);
    assert(extension == 22 && stock == 0);
    live_ui_menu_text(0, 0x1F86, &text, &bytes);
    assert(extension == 22 && stock == 1);
    live_ui_menu_text(0, 0x1F6F, &text, &bytes);
    assert(extension == 23 && stock == 2);
    assert(!z8_media_live_shutter_is_wanted());
#ifndef Z8_NO_LIVE_PHOTO
    want = 1;
    assert(z8_media_live_shutter_is_wanted());
#endif
    puts("Bird f2 text range, stock fallback and shutter query OK");
    return 0;
}
