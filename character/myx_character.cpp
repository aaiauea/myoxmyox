/* SPDX-License-Identifier: GPL-3.0-only */
#include "myx_character.h"

#include <cstring>
#include <cstdlib>
#include <cstdio>
#include <cmath>
#include <new>

namespace {

constexpr uint16_t MYX_CHAR_MAGIC = 0x4D59; /* 'MY' */
constexpr uint16_t MYX_CHAR_MAGIC2 = 0x5843; /* 'XC' -> "MYXC" */
constexpr uint16_t MYX_CHAR_VERSION = 2; /* v2 adds body shape (6 floats) */
constexpr int UNDO_DEPTH = 32;
constexpr size_t MAX_NAME = 63;

/* Per-part default colors (R,G,B). A0 head, torso/arms/legs form a little
 * blocky character. Alpha defaults to 255. */
const uint8_t DEFAULT_RGB[MYX_PART_COUNT][3] = {
    {0xF2, 0xC9, 0xA0}, /* head  - skin */
    {0x4C, 0x8B, 0xD6}, /* torso - shirt */
    {0x3A, 0x6E, 0xA8}, /* left arm */
    {0x3A, 0x6E, 0xA8}, /* right arm */
    {0x2F, 0x4F, 0x7A}, /* left leg */
    {0x2F, 0x4F, 0x7A}, /* right leg */
};

/* Mirror pairing for left/right arm and leg. */
myx_part mirror_part(myx_part p) {
    switch (p) {
        case MYX_PART_LEFT_ARM:  return MYX_PART_RIGHT_ARM;
        case MYX_PART_RIGHT_ARM: return MYX_PART_LEFT_ARM;
        case MYX_PART_LEFT_LEG:  return MYX_PART_RIGHT_LEG;
        case MYX_PART_RIGHT_LEG: return MYX_PART_LEFT_LEG;
        default:                 return p;
    }
}

/* Full-state snapshot for undo/redo. */
struct Snapshot {
    uint8_t skins[MYX_PART_COUNT][MYX_SKIN_BYTES];
    myx_hat hat;
    float tint[3];
    myx_body_shape body;
    char name[MAX_NAME + 1];
};

float clampf(float v, float lo, float hi) {
    if (!(v == v)) return 1.0f; /* NaN -> default */
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

const float BODY_MIN[MYX_BODY_FIELDS] = { 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f };
const float BODY_MAX[MYX_BODY_FIELDS] = { 2.0f, 1.8f, 1.8f, 2.0f, 2.0f, 2.0f };

myx_body_shape clamp_body(const myx_body_shape &in) {
    myx_body_shape out;
    out.height = clampf(in.height, BODY_MIN[0], BODY_MAX[0]);
    out.width  = clampf(in.width,  BODY_MIN[1], BODY_MAX[1]);
    out.depth  = clampf(in.depth,  BODY_MIN[2], BODY_MAX[2]);
    out.head   = clampf(in.head,   BODY_MIN[3], BODY_MAX[3]);
    out.arms   = clampf(in.arms,   BODY_MIN[4], BODY_MAX[4]);
    out.legs   = clampf(in.legs,   BODY_MIN[5], BODY_MAX[5]);
    return out;
}

myx_body_shape default_body() {
    return { MYX_BODY_DEFAULT, MYX_BODY_DEFAULT, MYX_BODY_DEFAULT,
             MYX_BODY_DEFAULT, MYX_BODY_DEFAULT, MYX_BODY_DEFAULT };
}

void body_to_fields(const myx_body_shape &b, float out[MYX_BODY_FIELDS]) {
    out[MYX_BODY_HEIGHT] = b.height; out[MYX_BODY_WIDTH] = b.width;
    out[MYX_BODY_DEPTH] = b.depth; out[MYX_BODY_HEAD] = b.head;
    out[MYX_BODY_ARMS] = b.arms; out[MYX_BODY_LEGS] = b.legs;
}

myx_body_shape body_from_fields(const float in[MYX_BODY_FIELDS]) {
    return clamp_body({ in[MYX_BODY_HEIGHT], in[MYX_BODY_WIDTH], in[MYX_BODY_DEPTH],
                        in[MYX_BODY_HEAD], in[MYX_BODY_ARMS], in[MYX_BODY_LEGS] });
}

/* CRC32 (IEEE 802.3, poly 0xEDB88320). */
uint32_t crc32(const uint8_t *data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int k = 0; k < 8; k++) {
            uint32_t mask = (crc & 1u) ? 0xEDB88320u : 0u;
            crc = (crc >> 1) ^ mask;
        }
    }
    return ~crc;
}

void fill_default_skins(uint8_t skins[MYX_PART_COUNT][MYX_SKIN_BYTES]) {
    for (int p = 0; p < MYX_PART_COUNT; p++) {
        for (int i = 0; i < MYX_SKIN_W * MYX_SKIN_H; i++) {
            skins[p][i * 4 + 0] = DEFAULT_RGB[p][0];
            skins[p][i * 4 + 1] = DEFAULT_RGB[p][1];
            skins[p][i * 4 + 2] = DEFAULT_RGB[p][2];
            skins[p][i * 4 + 3] = 255;
        }
    }
}

void clone_skins(const uint8_t src[MYX_PART_COUNT][MYX_SKIN_BYTES],
                 uint8_t dst[MYX_PART_COUNT][MYX_SKIN_BYTES]) {
    std::memcpy(dst, src, MYX_PART_COUNT * MYX_SKIN_BYTES);
}

} /* namespace */

struct myx_character {
    char display_name[MAX_NAME + 1];
    uint8_t skins[MYX_PART_COUNT][MYX_SKIN_BYTES];
    myx_hat hat;
    float hat_tint[3];
    myx_body_shape body;

    /* undo/redo stacks of full skin snapshots + hat/tint/name */
    Snapshot undo[UNDO_DEPTH];
    int undo_head;   /* number of valid entries in undo */
    Snapshot redo[UNDO_DEPTH];
    int redo_head;
};

static void push_undo(myx_character *c) {
    /* drop oldest if full */
    if (c->undo_head >= UNDO_DEPTH) {
        for (int i = 0; i < UNDO_DEPTH - 1; i++) c->undo[i] = c->undo[i + 1];
        c->undo_head = UNDO_DEPTH - 1;
    }
    Snapshot &s = c->undo[c->undo_head++];
    clone_skins(c->skins, s.skins);
    s.hat = c->hat;
    s.tint[0] = c->hat_tint[0]; s.tint[1] = c->hat_tint[1]; s.tint[2] = c->hat_tint[2];
    s.body = c->body;
    std::memcpy(s.name, c->display_name, sizeof(s.name));
    c->redo_head = 0; /* any new edit invalidates redo */
}

static void apply_snapshot(myx_character *c, const Snapshot &s) {
    clone_skins(s.skins, c->skins);
    c->hat = s.hat;
    c->hat_tint[0] = s.tint[0]; c->hat_tint[1] = s.tint[1]; c->hat_tint[2] = s.tint[2];
    c->body = s.body;
    std::memcpy(c->display_name, s.name, sizeof(c->display_name));
}

/* ---------------- public C API ---------------- */

extern "C" {

myx_character *myx_character_create(const char *display_name) {
    myx_character *c = new (std::nothrow) myx_character();
    if (!c) return nullptr;
    std::memset(c, 0, sizeof(*c));
    fill_default_skins(c->skins);
    c->hat = MYX_HAT_NONE;
    c->hat_tint[0] = c->hat_tint[1] = c->hat_tint[2] = 1.0f;
    c->body = default_body();
    c->undo_head = 0; c->redo_head = 0;
    myx_character_set_name(c, display_name ? display_name : "Player");
    return c;
}

myx_character *myx_character_create_default(void) {
    return myx_character_create("Player");
}

void myx_character_destroy(myx_character *c) { delete c; }

const char *myx_character_name(const myx_character *c) { return c->display_name; }

void myx_character_set_name(myx_character *c, const char *name) {
    if (!name) name = "Player";
    size_t n = std::strlen(name);
    if (n > MAX_NAME) n = MAX_NAME;
    std::memcpy(c->display_name, name, n);
    c->display_name[n] = '\0';
}

myx_hat myx_character_hat(const myx_character *c) { return c->hat; }
void myx_character_set_hat(myx_character *c, myx_hat hat) { c->hat = hat; }

void myx_character_default_body_shape(myx_body_shape *out) {
    if (out) *out = default_body();
}

void myx_character_get_body_shape(const myx_character *c, myx_body_shape *out) {
    if (!out) return;
    *out = c ? c->body : default_body();
}

void myx_character_set_body_shape(myx_character *c, const myx_body_shape *in) {
    if (!c || !in) return;
    myx_body_shape b = clamp_body(*in);
    if (std::memcmp(&b, &c->body, sizeof(b)) == 0) return;
    push_undo(c);
    c->body = b;
}

void myx_character_get_body_fields(const myx_character *c, float out[MYX_BODY_FIELDS]) {
    if (!out) return;
    body_to_fields(c ? c->body : default_body(), out);
}

void myx_character_set_body_fields(myx_character *c, const float in[MYX_BODY_FIELDS]) {
    if (!c || !in) return;
    myx_body_shape b = body_from_fields(in);
    if (std::memcmp(&b, &c->body, sizeof(b)) == 0) return;
    push_undo(c);
    c->body = b;
}

void myx_character_set_height(myx_character *c, float height) {
    if (!c) return;
    myx_body_shape b = c->body;
    b.height = clampf(height, BODY_MIN[0], BODY_MAX[0]);
    if (b.height == c->body.height) return;
    push_undo(c);
    c->body = b;
}

void myx_character_hat_tint(const myx_character *c, float tint[3]) {
    tint[0] = c->hat_tint[0]; tint[1] = c->hat_tint[1]; tint[2] = c->hat_tint[2];
}
void myx_character_set_hat_tint(myx_character *c, const float tint[3]) {
    for (int i = 0; i < 3; i++) {
        float v = tint[i];
        if (v < 0.0f) v = 0.0f;
        if (v > 1.0f) v = 1.0f;
        c->hat_tint[i] = v;
    }
}

const uint8_t *myx_character_skin(const myx_character *c, myx_part part) {
    if (part < 0 || part >= MYX_PART_COUNT) return nullptr;
    return c->skins[part];
}
uint8_t *myx_character_skin_mut(myx_character *c, myx_part part) {
    if (part < 0 || part >= MYX_PART_COUNT) return nullptr;
    return c->skins[part];
}

static void paint(myx_character *c, myx_part part, int x, int y, const uint8_t rgba[4]) {
    if (part < 0 || part >= MYX_PART_COUNT) return;
    int half = 0; /* brush handled by caller */
    int px = x, py = y;
    if (px < 0 || px >= MYX_SKIN_W || py < 0 || py >= MYX_SKIN_H) return;
    int idx = (py * MYX_SKIN_W + px) * MYX_SKIN_BPP;
    c->skins[part][idx + 0] = rgba[0];
    c->skins[part][idx + 1] = rgba[1];
    c->skins[part][idx + 2] = rgba[2];
    c->skins[part][idx + 3] = rgba[3];
    (void)half;
}

void myx_character_draw_pixel(myx_character *c, myx_part part, int x, int y,
                              const uint8_t rgba[4], int brush, int mirror) {
    if (!c || !rgba) return;
    if (brush < 1) brush = 1;
    if (brush > 8) brush = 8;
    push_undo(c);
    int r = brush / 2;
    for (int dy = -r; dy <= r; dy++)
        for (int dx = -r; dx <= r; dx++)
            paint(c, part, x + dx, y + dy, rgba);
    if (mirror) {
        myx_part mp = mirror_part(part);
        int mx = MYX_SKIN_W - 1 - x;
        for (int dy = -r; dy <= r; dy++)
            for (int dx = -r; dx <= r; dx++)
                paint(c, mp, mx + dx, y + dy, rgba);
    }
}

void myx_character_erase_pixel(myx_character *c, myx_part part, int x, int y, int brush, int mirror) {
    static const uint8_t transparent[4] = {0, 0, 0, 0};
    myx_character_draw_pixel(c, part, x, y, transparent, brush, mirror);
}

void myx_character_get_pixel(const myx_character *c, myx_part part, int x, int y, uint8_t rgba[4]) {
    if (!c || !rgba || part < 0 || part >= MYX_PART_COUNT) return;
    if (x < 0 || x >= MYX_SKIN_W || y < 0 || y >= MYX_SKIN_H) return;
    int idx = (y * MYX_SKIN_W + x) * MYX_SKIN_BPP;
    rgba[0] = c->skins[part][idx + 0];
    rgba[1] = c->skins[part][idx + 1];
    rgba[2] = c->skins[part][idx + 2];
    rgba[3] = c->skins[part][idx + 3];
}

void myx_character_fill(myx_character *c, myx_part part, int x, int y, const uint8_t rgba[4]) {
    if (!c || !rgba || part < 0 || part >= MYX_PART_COUNT) return;
    if (x < 0 || x >= MYX_SKIN_W || y < 0 || y >= MYX_SKIN_H) return;
    push_undo(c);
    int start = (y * MYX_SKIN_W + x) * MYX_SKIN_BPP;
    uint8_t target[4] = {
        c->skins[part][start + 0], c->skins[part][start + 1],
        c->skins[part][start + 2], c->skins[part][start + 3] };
    /* 4-connected flood fill (iterative stack). Worst case pushes 4 neighbours
     * per filled pixel, so the stack holds up to 8*W*H ints. */
    int *stack = (int *)std::malloc((size_t)MYX_SKIN_W * MYX_SKIN_H * 8 * sizeof(int));
    if (!stack) return;
    int sp = 0;
    stack[sp++] = x; stack[sp++] = y;
    while (sp > 0) {
        int cy = stack[--sp]; int cx = stack[--sp];
        if (cx < 0 || cx >= MYX_SKIN_W || cy < 0 || cy >= MYX_SKIN_H) continue;
        int idx = (cy * MYX_SKIN_W + cx) * MYX_SKIN_BPP;
        if (c->skins[part][idx + 0] != target[0] || c->skins[part][idx + 1] != target[1] ||
            c->skins[part][idx + 2] != target[2] || c->skins[part][idx + 3] != target[3])
            continue;
        c->skins[part][idx + 0] = rgba[0]; c->skins[part][idx + 1] = rgba[1];
        c->skins[part][idx + 2] = rgba[2]; c->skins[part][idx + 3] = rgba[3];
        stack[sp++] = cx + 1; stack[sp++] = cy;
        stack[sp++] = cx - 1; stack[sp++] = cy;
        stack[sp++] = cx; stack[sp++] = cy + 1;
        stack[sp++] = cx; stack[sp++] = cy - 1;
    }
    std::free(stack);
}

void myx_character_clear_part(myx_character *c, myx_part part) {
    if (!c || part < 0 || part >= MYX_PART_COUNT) return;
    push_undo(c);
    for (int i = 0; i < MYX_SKIN_W * MYX_SKIN_H; i++) {
        c->skins[part][i * 4 + 0] = DEFAULT_RGB[part][0];
        c->skins[part][i * 4 + 1] = DEFAULT_RGB[part][1];
        c->skins[part][i * 4 + 2] = DEFAULT_RGB[part][2];
        c->skins[part][i * 4 + 3] = 255;
    }
}

void myx_character_reset_all(myx_character *c) {
    if (!c) return;
    push_undo(c);
    fill_default_skins(c->skins);
    c->hat = MYX_HAT_NONE;
    c->hat_tint[0] = c->hat_tint[1] = c->hat_tint[2] = 1.0f;
    c->body = default_body();
}

int myx_character_can_undo(const myx_character *c) { return c && c->undo_head > 0; }
int myx_character_can_redo(const myx_character *c) { return c && c->redo_head > 0; }

void myx_character_undo(myx_character *c) {
    if (!c || c->undo_head == 0) return;
    Snapshot cur;
    clone_skins(c->skins, cur.skins);
    cur.hat = c->hat;
    cur.tint[0] = c->hat_tint[0]; cur.tint[1] = c->hat_tint[1]; cur.tint[2] = c->hat_tint[2];
    cur.body = c->body;
    std::memcpy(cur.name, c->display_name, sizeof(cur.name));
    apply_snapshot(c, c->undo[--c->undo_head]);
    c->redo[c->redo_head++] = cur;
    if (c->redo_head > UNDO_DEPTH) c->redo_head = UNDO_DEPTH;
}

void myx_character_redo(myx_character *c) {
    if (!c || c->redo_head == 0) return;
    Snapshot cur;
    clone_skins(c->skins, cur.skins);
    cur.hat = c->hat;
    cur.tint[0] = c->hat_tint[0]; cur.tint[1] = c->hat_tint[1]; cur.tint[2] = c->hat_tint[2];
    cur.body = c->body;
    std::memcpy(cur.name, c->display_name, sizeof(cur.name));
    apply_snapshot(c, c->redo[--c->redo_head]);
    c->undo[c->undo_head++] = cur;
    if (c->undo_head > UNDO_DEPTH) c->undo_head = UNDO_DEPTH;
}

/* ---------------- serialization ---------------- */

size_t myx_character_serialized_size(void) {
    /* magic(4) + version(2) + name_len(2) + name(MAX_NAME) + hat(1) +
     * tint(12) + skins(6*MYX_SKIN_BYTES) + body(6 floats) + crc(4) */
    return 4 + 2 + 2 + MAX_NAME + 1 + 12 + (size_t)MYX_PART_COUNT * MYX_SKIN_BYTES +
           (size_t)MYX_BODY_FIELDS * sizeof(float) + 4;
}

int myx_character_save(const myx_character *c, uint8_t *buf, size_t buf_cap, size_t *out_len) {
    size_t need = myx_character_serialized_size();
    if (!buf || buf_cap < need) return -1;
    size_t name_len = std::strlen(c->display_name);
    if (name_len > MAX_NAME) name_len = MAX_NAME;
    size_t off = 0;
    buf[off++] = (uint8_t)(MYX_CHAR_MAGIC & 0xFF);
    buf[off++] = (uint8_t)(MYX_CHAR_MAGIC >> 8);
    buf[off++] = (uint8_t)(MYX_CHAR_MAGIC2 & 0xFF);
    buf[off++] = (uint8_t)(MYX_CHAR_MAGIC2 >> 8);
    buf[off++] = (uint8_t)(MYX_CHAR_VERSION & 0xFF);
    buf[off++] = (uint8_t)(MYX_CHAR_VERSION >> 8);
    buf[off++] = (uint8_t)(name_len & 0xFF);
    buf[off++] = (uint8_t)(name_len >> 8);
    std::memcpy(buf + off, c->display_name, name_len); off += name_len;
    buf[off++] = (uint8_t)c->hat;
    std::memcpy(buf + off, c->hat_tint, 3 * sizeof(float)); off += 3 * sizeof(float);
    std::memcpy(buf + off, c->skins, (size_t)MYX_PART_COUNT * MYX_SKIN_BYTES); off += (size_t)MYX_PART_COUNT * MYX_SKIN_BYTES;
    float fields[MYX_BODY_FIELDS];
    body_to_fields(c->body, fields);
    std::memcpy(buf + off, fields, sizeof(fields)); off += sizeof(fields);
    uint32_t crc = crc32(buf, off);
    buf[off++] = (uint8_t)(crc & 0xFF);
    buf[off++] = (uint8_t)(crc >> 8);
    buf[off++] = (uint8_t)(crc >> 16);
    buf[off++] = (uint8_t)(crc >> 24);
    *out_len = off;
    return 0;
}

int myx_character_load(const uint8_t *buf, size_t len, myx_character **out) {
    *out = nullptr;
    /* Minimum (version 1) size: header(8) + hat(1) + tint(12) + skins(6*SKIN_BYTES) + crc(4). */
    const size_t v1_tail = 1 + 12 + (size_t)MYX_PART_COUNT * MYX_SKIN_BYTES + 4;
    const size_t v2_extra = (size_t)MYX_BODY_FIELDS * sizeof(float);
    size_t min_size = 8 + v1_tail;
    if (!buf || len < min_size) { *out = myx_character_create_default(); return -1; }
    if (buf[0] != (uint8_t)(MYX_CHAR_MAGIC & 0xFF) || buf[1] != (uint8_t)(MYX_CHAR_MAGIC >> 8) ||
        buf[2] != (uint8_t)(MYX_CHAR_MAGIC2 & 0xFF) || buf[3] != (uint8_t)(MYX_CHAR_MAGIC2 >> 8)) {
        *out = myx_character_create_default(); return -2;
    }
    uint16_t version = (uint16_t)(buf[4] | (buf[5] << 8));
    if (version == 0) { *out = myx_character_create_default(); return -3; }
    if (version > MYX_CHAR_VERSION) { *out = myx_character_create_default(); return -3; }
    uint16_t name_len = (uint16_t)(buf[6] | (buf[7] << 8));
    if (name_len > MAX_NAME) { *out = myx_character_create_default(); return -4; }
    /* Full expected length: v1 has no body shape; v2 appends 6 floats. */
    size_t expected = 8 + (size_t)name_len + v1_tail + (version >= 2 ? v2_extra : 0);
    if (len != expected) { *out = myx_character_create_default(); return -4; }
    size_t body_end = len - 4; /* before crc */
    uint32_t crc = crc32(buf, body_end);
    uint32_t stored = (uint32_t)buf[body_end] | ((uint32_t)buf[body_end + 1] << 8) |
                      ((uint32_t)buf[body_end + 2] << 16) | ((uint32_t)buf[body_end + 3] << 24);
    if (crc != stored) { *out = myx_character_create_default(); return -5; }

    myx_character *c = myx_character_create_default();
    if (!c) return -6;
    size_t off = 8;
    std::memcpy(c->display_name, buf + off, name_len); off += name_len;
    c->display_name[name_len] = '\0';
    c->hat = (myx_hat)buf[off++];
    if (c->hat < MYX_HAT_NONE || c->hat >= MYX_HAT_COUNT) c->hat = MYX_HAT_NONE;
    std::memcpy(c->hat_tint, buf + off, 3 * sizeof(float)); off += 3 * sizeof(float);
    for (int i = 0; i < 3; i++) c->hat_tint[i] = clampf(c->hat_tint[i], 0.0f, 1.0f);
    std::memcpy(c->skins, buf + off, (size_t)MYX_PART_COUNT * MYX_SKIN_BYTES); off += (size_t)MYX_PART_COUNT * MYX_SKIN_BYTES;
    if (version >= 2) {
        float fields[MYX_BODY_FIELDS];
        std::memcpy(fields, buf + off, sizeof(fields));
        c->body = body_from_fields(fields);
    } else {
        c->body = default_body();
    }
    *out = c;
    return 0;
}

} /* extern "C" */
