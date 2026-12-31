/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * myx_character.h - Character data model, skin editor logic, hats, persistence.
 *
 * A character is a blocky humanoid with six body parts (Head, Torso, Left Arm,
 * Right Arm, Left Leg, Right Leg). Each part has its own independent skin
 * texture (RGBA8, fixed SKIN_W x SKIN_H). Plus a selected hat and hat tint.
 *
 * This module is pure logic (no rendering, no UI). It is unit-tested in
 * tests/test_character_*.cpp. The Game API / runtime build on top of it.
 */
#ifndef MYX_CHARACTER_H
#define MYX_CHARACTER_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Six body parts (order matters: it is the on-disk order). */
typedef enum {
    MYX_PART_HEAD = 0,
    MYX_PART_TORSO,
    MYX_PART_LEFT_ARM,
    MYX_PART_RIGHT_ARM,
    MYX_PART_LEFT_LEG,
    MYX_PART_RIGHT_LEG,
    MYX_PART_COUNT
} myx_part;

/* Hat identifiers. None + the two original V0.1 hats, then avatar-style
 * extras (top hat, cap, crown). Order is the on-disk value. */
typedef enum {
    MYX_HAT_NONE = 0,
    MYX_HAT_COWBOY,
    MYX_HAT_HEAD_CUBE,
    MYX_HAT_TOP_HAT,
    MYX_HAT_CAP,
    MYX_HAT_CROWN,
    MYX_HAT_COUNT
} myx_hat;

/* Avatar body shape, inspired by Roblox body scaling. Every field is a
 * multiplier around 1.0 (the default blocky humanoid).
 *   height : overall body height (0.5 .. 2.0)
 *   width  : torso, arm and leg width (0.5 .. 1.8)
 *   depth  : torso, arm and leg depth (0.5 .. 1.8)
 *   head   : head size, all axes (0.5 .. 2.0)
 *   arms   : arm length only (0.5 .. 2.0)
 *   legs   : leg length only (0.5 .. 2.0)
 * Values outside the range are clamped. The shape is applied by
 * build_character_model(); the skins and hat follow the new part sizes. */
typedef struct myx_body_shape {
    float height;
    float width;
    float depth;
    float head;
    float arms;
    float legs;
} myx_body_shape;

/* Body shape field indexes, for the flat float[6] API. */
#define MYX_BODY_HEIGHT 0
#define MYX_BODY_WIDTH  1
#define MYX_BODY_DEPTH  2
#define MYX_BODY_HEAD   3
#define MYX_BODY_ARMS   4
#define MYX_BODY_LEGS   5
#define MYX_BODY_FIELDS 6
#define MYX_BODY_DEFAULT 1.0f

/* Fixed skin resolution (documented in docs/myxm-format.md / skin editor). */
#define MYX_SKIN_W 32
#define MYX_SKIN_H 32
#define MYX_SKIN_BPP 4
#define MYX_SKIN_BYTES (MYX_SKIN_W * MYX_SKIN_H * MYX_SKIN_BPP)

/* Maximum number of character slots. */
#define MYX_CHARACTER_SLOTS 8

/* C-compatible opaque handle used by the runtime/Game API. */
typedef struct myx_character myx_character;

/* ---- construction / teardown ---- */
myx_character *myx_character_create(const char *display_name);
myx_character *myx_character_create_default(void);   /* "Player" with default skins */
void           myx_character_destroy(myx_character *c);

/* ---- accessors ---- */
const char    *myx_character_name(const myx_character *c);
void           myx_character_set_name(myx_character *c, const char *name);
myx_hat        myx_character_hat(const myx_character *c);
void           myx_character_set_hat(myx_character *c, myx_hat hat);
void           myx_character_hat_tint(const myx_character *c, float tint[3]);
void           myx_character_set_hat_tint(myx_character *c, const float tint[3]);

/* ---- body shape customization ---- */
void myx_character_default_body_shape(myx_body_shape *out);              /* all 1.0 */
void myx_character_get_body_shape(const myx_character *c, myx_body_shape *out);
void myx_character_set_body_shape(myx_character *c, const myx_body_shape *in); /* clamps, undoable */
void myx_character_get_body_fields(const myx_character *c, float out[MYX_BODY_FIELDS]);
void myx_character_set_body_fields(myx_character *c, const float in[MYX_BODY_FIELDS]); /* clamps, undoable */
void myx_character_set_height(myx_character *c, float height);           /* clamped, undoable */

/* Part skin pixels: RGBA8, MYX_SKIN_BYTES, row-major, top-left origin. */
const uint8_t *myx_character_skin(const myx_character *c, myx_part part);
uint8_t       *myx_character_skin_mut(myx_character *c, myx_part part);

/* ---- skin editor operations (record undo) ----
 * Coordinates are in [0, MYX_SKIN_W) x [0, MYX_SKIN_H). brush is a square
 * side length (clamped to [1, 8]). `mirror` mirrors the edit onto the paired
 * left/right part (arms <-> arms, legs <-> legs); it is applied regardless of
 * the editor's mirror setting (the editor passes its current toggle). */
void myx_character_draw_pixel(myx_character *c, myx_part part, int x, int y,
                              const uint8_t rgba[4], int brush, int mirror);
void myx_character_erase_pixel(myx_character *c, myx_part part, int x, int y, int brush, int mirror);
void myx_character_fill(myx_character *c, myx_part part, int x, int y, const uint8_t rgba[4]);
void myx_character_get_pixel(const myx_character *c, myx_part part, int x, int y, uint8_t rgba[4]);
void myx_character_clear_part(myx_character *c, myx_part part);   /* reset to default color */
void myx_character_reset_all(myx_character *c);                   /* default skins, no hat, default body */

/* ---- undo / redo (fixed depth) ---- */
int  myx_character_can_undo(const myx_character *c);
int  myx_character_can_redo(const myx_character *c);
void myx_character_undo(myx_character *c);
void myx_character_redo(myx_character *c);

/* ---- serialization ----
 * Explicit, versioned, length-checked binary with a CRC32 integrity field.
 * On any parse failure, `out` is set to a default character and the function
 * returns a negative error code (the caller still owns the default). */
int  myx_character_save(const myx_character *c, uint8_t *buf, size_t buf_cap, size_t *out_len);
int  myx_character_load(const uint8_t *buf, size_t len, myx_character **out);  /* *out may be default on error */
/* Size needed to serialize any character. */
size_t myx_character_serialized_size(void);

#ifdef __cplusplus
}
#endif

#endif /* MYX_CHARACTER_H */
