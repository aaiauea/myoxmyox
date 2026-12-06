/* SPDX-License-Identifier: GPL-3.0-only */
/* test_character.cpp - character model, editing ops, undo/redo, persistence. */
#include "myx_character.h"

#include <cstdio>
#include <cstring>
#include <cstdlib>

static int failures = 0;

#define CHECK(cond, name) do { \
    if (cond) { printf("ok   %s\n", name); } \
    else { printf("FAIL %s (%s:%d)\n", name, __FILE__, __LINE__); failures++; } \
} while (0)

static bool skin_equals(const myx_character *a, const myx_character *b) {
    for (int p = 0; p < MYX_PART_COUNT; p++) {
        const uint8_t *sa = myx_character_skin(a, (myx_part)p);
        const uint8_t *sb = myx_character_skin(b, (myx_part)p);
        if (!sa || !sb || memcmp(sa, sb, MYX_SKIN_BYTES) != 0) return false;
    }
    return true;
}

int main(void) {
    /* --- construction --- */
    myx_character *c = myx_character_create("Alice");
    CHECK(c != nullptr, "create");
    CHECK(strcmp(myx_character_name(c), "Alice") == 0, "name");
    CHECK(myx_character_hat(c) == MYX_HAT_NONE, "default hat none");
    float tint[3];
    myx_character_hat_tint(c, tint);
    CHECK(tint[0] == 1.0f && tint[1] == 1.0f && tint[2] == 1.0f, "default tint white");
    CHECK(myx_character_skin(c, MYX_PART_HEAD) != nullptr, "head skin readable");
    CHECK(myx_character_skin(c, MYX_PART_COUNT) == nullptr, "invalid part rejected");
    CHECK(myx_character_skin_mut(c, (myx_part)-1) == nullptr, "negative part rejected");

    /* default skins opaque */
    {
        uint8_t px[4];
        myx_character_get_pixel(c, MYX_PART_TORSO, 5, 5, px);
        CHECK(px[3] == 255, "default pixel opaque");
    }

    /* --- name --- */
    char longname[200];
    memset(longname, 'L', sizeof(longname) - 1);
    longname[sizeof(longname) - 1] = '\0';
    myx_character_set_name(c, longname);
    CHECK(strlen(myx_character_name(c)) == 63, "name truncated to 63");
    myx_character_set_name(c, "Bob");
    CHECK(strcmp(myx_character_name(c), "Bob") == 0, "name set");

    /* --- hat + tint clamp --- */
    myx_character_set_hat(c, MYX_HAT_COWBOY);
    CHECK(myx_character_hat(c) == MYX_HAT_COWBOY, "hat set");
    float wild[3] = { 2.0f, -1.0f, 0.5f };
    myx_character_set_hat_tint(c, wild);
    myx_character_hat_tint(c, tint);
    CHECK(tint[0] == 1.0f && tint[1] == 0.0f && tint[2] == 0.5f, "tint clamped to [0,1]");

    /* --- draw / erase / mirror --- */
    uint8_t red[4] = { 255, 0, 0, 255 };
    myx_character_draw_pixel(c, MYX_PART_TORSO, 10, 10, red, 1, 0);
    uint8_t got[4];
    myx_character_get_pixel(c, MYX_PART_TORSO, 10, 10, got);
    CHECK(got[0] == 255 && got[1] == 0 && got[2] == 0 && got[3] == 255, "draw+get pixel");

    /* mirror: draw on left arm, right arm gets mirrored x */
    myx_character_draw_pixel(c, MYX_PART_LEFT_ARM, 0, 3, red, 1, 1);
    myx_character_get_pixel(c, MYX_PART_RIGHT_ARM, MYX_SKIN_W - 1, 3, got);
    CHECK(got[0] == 255, "mirror draws on paired part at mirrored x");
    myx_character_get_pixel(c, MYX_PART_RIGHT_ARM, 0, 3, got);
    CHECK(got[0] != 255, "mirror does not paint same x on pair");

    /* brush covers a square */
    myx_character_draw_pixel(c, MYX_PART_HEAD, 16, 16, red, 3, 0);
    myx_character_get_pixel(c, MYX_PART_HEAD, 17, 17, got);
    CHECK(got[0] == 255, "brush radius covers neighbors");
    myx_character_get_pixel(c, MYX_PART_HEAD, 19, 19, got);
    CHECK(got[0] != 255, "brush limited to radius");

    /* out-of-range draw is a no-op (no crash) */
    myx_character_draw_pixel(c, MYX_PART_HEAD, -50, 500, red, 4, 1);
    CHECK(true, "out-of-range draw is safe");

    /* erase = transparent */
    myx_character_erase_pixel(c, MYX_PART_TORSO, 10, 10, 1, 0);
    myx_character_get_pixel(c, MYX_PART_TORSO, 10, 10, got);
    CHECK(got[3] == 0, "erase sets alpha 0");

    /* --- flood fill --- */
    myx_character *f = myx_character_create("Fill");
    uint8_t blue[4] = { 0, 0, 255, 255 };
    myx_character_fill(f, MYX_PART_TORSO, 0, 0, blue);
    myx_character_get_pixel(f, MYX_PART_TORSO, 31, 31, got);
    CHECK(got[2] == 255, "flood fill covers whole canvas (uniform target)");
    myx_character_get_pixel(f, MYX_PART_HEAD, 0, 0, got);
    CHECK(got[2] != 255, "fill limited to one part");

    /* fill a bounded region: draw a red wall, fill one side */
    myx_character *f2 = myx_character_create("Fill2");
    for (int y = 0; y < 32; y++) myx_character_draw_pixel(f2, MYX_PART_TORSO, 5, y, red, 1, 0);
    myx_character_fill(f2, MYX_PART_TORSO, 0, 15, blue);
    myx_character_get_pixel(f2, MYX_PART_TORSO, 0, 0, got);
    CHECK(got[2] == 255, "fill fills region left of wall");
    myx_character_get_pixel(f2, MYX_PART_TORSO, 6, 0, got);
    CHECK(got[2] != 255, "fill stops at wall");
    myx_character_destroy(f);
    myx_character_destroy(f2);

    /* --- undo / redo --- */
    myx_character *u = myx_character_create("Undo");
    myx_character_draw_pixel(u, MYX_PART_HEAD, 1, 1, red, 1, 0);
    CHECK(myx_character_can_undo(u), "can undo after edit");
    myx_character_undo(u);
    myx_character_get_pixel(u, MYX_PART_HEAD, 1, 1, got);
    CHECK(got[0] != 255, "undo restores pixel");
    CHECK(!myx_character_can_undo(u), "undo stack empty");
    CHECK(myx_character_can_redo(u), "can redo after undo");
    myx_character_redo(u);
    myx_character_get_pixel(u, MYX_PART_HEAD, 1, 1, got);
    CHECK(got[0] == 255, "redo re-applies edit");
    /* new edit clears redo */
    myx_character_undo(u);
    uint8_t green[4] = { 0, 255, 0, 255 };
    myx_character_draw_pixel(u, MYX_PART_HEAD, 2, 2, green, 1, 0);
    CHECK(!myx_character_can_redo(u), "new edit invalidates redo");
    /* undo depth cap: 40 edits -> only 32 undos possible; drop-oldest keeps
     * the LAST 32 states. Undoing 32 times must reach the state after edit #8
     * (edits 9..40 undone), i.e. pixel from edit 8 still painted, edit 1 gone. */
    myx_character *d = myx_character_create("Depth");
    uint8_t col[4] = { 0, 0, 0, 255 };
    for (int i = 0; i < 40; i++) {
        col[0] = (uint8_t)i;
        myx_character_draw_pixel(d, MYX_PART_TORSO, i % 32, 0, col, 1, 0);
    }
    for (int i = 0; i < 32; i++) myx_character_undo(d);
    CHECK(!myx_character_can_undo(d), "undo depth capped at 32");
    /* 40 0-based edits; the undo stack keeps the 32 most recent pre-edit
     * snapshots: before-edits 8..39 (= states after edits 7..38). The 32nd
     * undo therefore restores the state AFTER 0-based edit 7. Painted pixels
     * carry the edit index in the red channel; the default torso color is
     * 0x4C red, which cleanly separates painted from default. */
    myx_character_get_pixel(d, MYX_PART_TORSO, 7, 0, got);
    CHECK(got[0] == 7, "state after edit 7 kept (drop-oldest)");
    myx_character_get_pixel(d, MYX_PART_TORSO, 8, 0, got);
    CHECK(got[0] == 0x4C, "edit 8 undone (default torso color restored)");
    myx_character_destroy(d);
    myx_character_destroy(u);

    /* --- reset --- */
    myx_character_reset_all(c);
    CHECK(myx_character_hat(c) == MYX_HAT_NONE, "reset clears hat");
    myx_character_get_pixel(c, MYX_PART_HEAD, 10, 10, got);
    CHECK(got[0] != 255, "reset restores default head color");

    /* --- serialization round-trip --- */
    myx_character *s = myx_character_create("Séraphin");
    myx_character_set_hat(s, MYX_HAT_HEAD_CUBE);
    float t2[3] = { 0.25f, 0.5f, 0.75f };
    myx_character_set_hat_tint(s, t2);
    myx_character_draw_pixel(s, MYX_PART_LEFT_LEG, 3, 4, red, 2, 0);
    uint8_t *buf = (uint8_t *)malloc(myx_character_serialized_size());
    size_t out_len = 0;
    CHECK(myx_character_save(s, buf, myx_character_serialized_size(), &out_len) == 0,
          "save");
    CHECK(out_len <= myx_character_serialized_size(), "serialized length within bound");
    myx_character *l = nullptr;
    CHECK(myx_character_load(buf, out_len, &l) == 0 && l != nullptr, "load");
    CHECK(l && strcmp(myx_character_name(l), "Séraphin") == 0, "name round-trip");
    CHECK(l && myx_character_hat(l) == MYX_HAT_HEAD_CUBE, "hat round-trip");
    if (l) {
        myx_character_hat_tint(l, tint);
        CHECK(tint[0] == 0.25f && tint[1] == 0.5f && tint[2] == 0.75f, "tint round-trip");
        CHECK(skin_equals(s, l), "skins round-trip");
    }
    /* buffer too small */
    CHECK(myx_character_save(s, buf, 10, &out_len) != 0, "save rejects small buffer");
    /* corrupt CRC */
    if (l) myx_character_destroy(l);
    buf[out_len - 1] ^= 0xFF;
    int rc = myx_character_load(buf, out_len, &l);
    CHECK(rc != 0, "corrupt payload rejected");
    CHECK(l != nullptr, "corrupt load still yields usable default character");
    if (l) { CHECK(strcmp(myx_character_name(l), "Player") == 0, "corrupt load default name"); }
    if (l) myx_character_destroy(l);
    /* truncated */
    l = nullptr;
    rc = myx_character_load(buf, 20, &l);
    CHECK(rc != 0 && l != nullptr, "truncated buffer rejected with default");
    if (l) myx_character_destroy(l);
    /* bad magic */
    l = nullptr;
    buf[0] = 'X';
    rc = myx_character_load(buf, out_len, &l);
    CHECK(rc != 0 && l != nullptr, "bad magic rejected with default");
    if (l) myx_character_destroy(l);
    /* future version */
    l = nullptr;
    buf[0] = 'M'; buf[1] = 'Y'; buf[2] = 'X'; buf[3] = 'C';
    buf[4] = 2; buf[5] = 0;
    rc = myx_character_load(buf, out_len, &l);
    CHECK(rc != 0 && l != nullptr, "future version rejected with default");
    if (l) myx_character_destroy(l);
    free(buf);
    myx_character_destroy(s);

    /* --- clear_part --- */
    myx_character *cp = myx_character_create("CP");
    myx_character_draw_pixel(cp, MYX_PART_TORSO, 0, 0, red, 8, 0);
    myx_character_clear_part(cp, MYX_PART_TORSO);
    myx_character_get_pixel(cp, MYX_PART_TORSO, 0, 0, got);
    CHECK(got[0] != 255, "clear_part resets to default color");
    myx_character_undo(cp);
    myx_character_get_pixel(cp, MYX_PART_TORSO, 0, 0, got);
    CHECK(got[0] == 255, "clear_part is undoable");
    myx_character_destroy(cp);

    myx_character_destroy(c);
    if (failures) { printf("%d FAILURES\n", failures); return 1; }
    printf("character: all tests passed\n");
    return 0;
}
