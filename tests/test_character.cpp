/* SPDX-License-Identifier: GPL-3.0-only */
/* test_character.cpp - character model, editing ops, undo/redo, persistence. */
#include "myx_character.h"

#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cmath>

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
    buf[4] = 3; buf[5] = 0;
    rc = myx_character_load(buf, out_len, &l);
    CHECK(rc != 0 && l != nullptr, "future version rejected with default");
    if (l) myx_character_destroy(l);
    free(buf);
    myx_character_destroy(s);

    /* --- body shape customization (Roblox-style avatar scaling) --- */
    {
        myx_character *b = myx_character_create("Body");
        myx_body_shape def;
        myx_character_default_body_shape(&def);
        CHECK(def.height == 1.0f && def.width == 1.0f && def.depth == 1.0f &&
              def.head == 1.0f && def.arms == 1.0f && def.legs == 1.0f, "body default all 1");
        myx_body_shape bs;
        myx_character_get_body_shape(b, &bs);
        CHECK(bs.height == 1.0f && bs.head == 1.0f, "new character has default body");

        myx_body_shape in = { 1.5f, 0.8f, 1.2f, 1.3f, 0.7f, 1.1f };
        myx_character_set_body_shape(b, &in);
        myx_character_get_body_shape(b, &bs);
        CHECK(bs.height == 1.5f && bs.width == 0.8f && bs.depth == 1.2f &&
              bs.head == 1.3f && bs.arms == 0.7f && bs.legs == 1.1f, "body shape set");

        /* Clamping: too tall/short/wide are limited to the documented range. */
        myx_body_shape wildbody = { 9.0f, -2.0f, 0.01f, 5.0f, 0.0f, 100.0f };
        myx_character_set_body_shape(b, &wildbody);
        myx_character_get_body_shape(b, &bs);
        CHECK(bs.height == 2.0f && bs.width == 0.5f && bs.depth == 0.5f &&
              bs.head == 2.0f && bs.arms == 0.5f && bs.legs == 2.0f, "body shape clamped");
        float nan_body[MYX_BODY_FIELDS] = { NAN, 1.2f, 1.0f, 1.0f, 1.0f, 1.0f };
        myx_character_set_body_fields(b, nan_body);
        myx_character_get_body_fields(b, nan_body);
        CHECK(nan_body[MYX_BODY_HEIGHT] == 1.0f && nan_body[MYX_BODY_WIDTH] == 1.2f,
              "NaN body field falls back to default");

        /* set_height convenience + undo/redo */
        myx_character_set_height(b, 0.6f);
        myx_character_get_body_shape(b, &bs);
        CHECK(bs.height == 0.6f && bs.width == 1.2f, "set_height changes only height");
        myx_character_undo(b);
        myx_character_get_body_shape(b, &bs);
        CHECK(bs.height == 1.0f, "undo restores body height");
        myx_character_redo(b);
        myx_character_get_body_shape(b, &bs);
        CHECK(bs.height == 0.6f, "redo re-applies body height");

        /* Reset returns the shape to default. */
        myx_character_reset_all(b);
        myx_character_get_body_shape(b, &bs);
        CHECK(bs.height == 1.0f && bs.width == 1.0f && bs.legs == 1.0f, "reset restores body shape");

        /* Round-trip body + new hats through serialization. */
        myx_body_shape save_body = { 1.8f, 0.9f, 1.1f, 1.4f, 0.8f, 1.2f };
        myx_character_set_body_shape(b, &save_body);
        myx_character_set_hat(b, MYX_HAT_CROWN);
        uint8_t *bb = (uint8_t *)malloc(myx_character_serialized_size());
        size_t blen = 0;
        CHECK(myx_character_save(b, bb, myx_character_serialized_size(), &blen) == 0, "save body");
        myx_character *bl = nullptr;
        CHECK(myx_character_load(bb, blen, &bl) == 0 && bl != nullptr, "load body");
        if (bl) {
            myx_character_get_body_shape(bl, &bs);
            CHECK(bs.height == 1.8f && bs.width == 0.9f && bs.depth == 1.1f &&
                  bs.head == 1.4f && bs.arms == 0.8f && bs.legs == 1.2f, "body round-trip");
            CHECK(myx_character_hat(bl) == MYX_HAT_CROWN, "new hat round-trip");
            myx_character_destroy(bl);
        }
        /* Every hat id is accepted by load (values 0..MYX_HAT_COUNT-1). */
        for (int h = 0; h < MYX_HAT_COUNT; h++) {
            myx_character_set_hat(b, (myx_hat)h);
            CHECK(myx_character_save(b, bb, myx_character_serialized_size(), &blen) == 0, "save hat");
            bl = nullptr;
            CHECK(myx_character_load(bb, blen, &bl) == 0 && bl && myx_character_hat(bl) == (myx_hat)h,
                  "hat id round-trip");
            if (bl) myx_character_destroy(bl);
        }
        free(bb);

        /* Version 1 payloads (no body shape) still load, with default body. */
        myx_character *v1c = myx_character_create("Old");
        myx_character_set_hat(v1c, MYX_HAT_COWBOY);
        uint8_t *v2buf = (uint8_t *)malloc(myx_character_serialized_size());
        size_t v2len = 0;
        CHECK(myx_character_save(v1c, v2buf, myx_character_serialized_size(), &v2len) == 0, "save v2 for v1 test");
        /* Build v1: header version=1, drop the 24-byte body, recompute CRC. */
        size_t v1len = v2len - MYX_BODY_FIELDS * sizeof(float);
        uint8_t *v1buf = (uint8_t *)malloc(v1len);
        memcpy(v1buf, v2buf, 8 + 4 + 1 + 12 + MYX_PART_COUNT * MYX_SKIN_BYTES); /* header+name+hat+tint+skins */
        v1buf[4] = 1; v1buf[5] = 0;
        uint32_t crc = 0xFFFFFFFFu;
        for (size_t i = 0; i < v1len - 4; i++) {
            crc ^= v1buf[i];
            for (int k = 0; k < 8; k++) crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
        crc = ~crc;
        v1buf[v1len - 4] = (uint8_t)(crc & 0xFF);
        v1buf[v1len - 3] = (uint8_t)((crc >> 8) & 0xFF);
        v1buf[v1len - 2] = (uint8_t)((crc >> 16) & 0xFF);
        v1buf[v1len - 1] = (uint8_t)((crc >> 24) & 0xFF);
        myx_character *old = nullptr;
        CHECK(myx_character_load(v1buf, v1len, &old) == 0 && old != nullptr, "v1 payload still loads");
        if (old) {
            CHECK(strcmp(myx_character_name(old), "Old") == 0, "v1 name");
            CHECK(myx_character_hat(old) == MYX_HAT_COWBOY, "v1 hat");
            myx_character_get_body_shape(old, &bs);
            CHECK(bs.height == 1.0f && bs.width == 1.0f && bs.head == 1.0f, "v1 gets default body");
            myx_character_destroy(old);
        }
        /* A v2 payload cut short by the body size is rejected (length mismatch). */
        old = nullptr;
        CHECK(myx_character_load(v2buf, v2len - MYX_BODY_FIELDS * sizeof(float), &old) != 0,
              "short v2 payload rejected");
        if (old) myx_character_destroy(old);
        free(v1buf);
        free(v2buf);
        myx_character_destroy(v1c);
        myx_character_destroy(b);
    }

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
