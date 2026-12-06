/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * myx_character_store.h - Persistence of multiple saved characters (slots).
 *
 * Stores up to MYX_CHARACTER_SLOTS character files in a directory, tracks the
 * active slot, and supports rename / duplicate / delete / set-active. Each slot
 * file uses the versioned myx_character serialization (CRC-validated on load,
 * falling back to a default character on corruption).
 */
#ifndef MYX_CHARACTER_STORE_H
#define MYX_CHARACTER_STORE_H

#include "myx_character.h"
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct myx_character_store myx_character_store;

/* Open (or create) a store rooted at `dir`. The directory is created if absent. */
myx_character_store *myx_character_store_open(const char *dir);
void                 myx_character_store_close(myx_character_store *s);

/* Number of populated slots (0..MYX_CHARACTER_SLOTS). */
int  myx_character_store_count(const myx_character_store *s);
/* Index of the active slot (-1 if none). */
int  myx_character_store_active(const myx_character_store *s);
/* Set the active slot. Returns 0 on success, -1 if slot out of range. */
int  myx_character_store_set_active(myx_character_store *s, int slot);

/* Load a slot into a NEW myx_character (caller must myx_character_destroy it).
 * Returns NULL only on allocation failure; on corrupt/missing data it returns a
 * default character. */
myx_character *myx_character_store_get(myx_character_store *s, int slot);
/* Persist `c` to `slot`. Returns 0 on success. */
int  myx_character_store_save(myx_character_store *s, int slot, const myx_character *c);
/* Rename the character stored in `slot` (updates its display name). */
int  myx_character_store_rename(myx_character_store *s, int slot, const char *name);
/* Duplicate `from_slot` into `to_slot` (overwrites to_slot). */
int  myx_character_store_duplicate(myx_character_store *s, int from_slot, int to_slot);
/* Delete `slot` (clears the file). */
int  myx_character_store_delete(myx_character_store *s, int slot);

#ifdef __cplusplus
}
#endif

#endif /* MYX_CHARACTER_STORE_H */
