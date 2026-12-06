/* SPDX-License-Identifier: GPL-3.0-only */
#include "myx_character_store.h"
#include "myx_character.h"

#include <cstring>
#include <cstdio>
#include <cstdlib>

#ifdef _WIN32
#include <direct.h>
#define MYX_MKDIR(p) _mkdir(p)
#else
#include <sys/stat.h>
#include <sys/types.h>
#define MYX_MKDIR(p) mkdir(p, 0755)
#endif

namespace {

void slot_path(char *out, size_t cap, const char *dir, int slot) {
    std::snprintf(out, cap, "%s/slot_%d.myxc", dir, slot);
}

void active_path(char *out, size_t cap, const char *dir) {
    std::snprintf(out, cap, "%s/active.txt", dir);
}

} /* namespace */

struct myx_character_store {
    char dir[1024];
};

extern "C" {

myx_character_store *myx_character_store_open(const char *dir) {
    if (!dir) return nullptr;
    myx_character_store *s = (myx_character_store *)std::malloc(sizeof(*s));
    if (!s) return nullptr;
    std::snprintf(s->dir, sizeof(s->dir), "%s", dir);
    MYX_MKDIR(s->dir); /* best-effort; ignore failure if it exists */
    /* ensure an active file exists; default to slot 0 */
    char ap[1100];
    active_path(ap, sizeof(ap), s->dir);
    FILE *f = std::fopen(ap, "rb");
    if (!f) {
        f = std::fopen(ap, "wb");
        if (f) { std::fprintf(f, "0\n"); std::fclose(f); }
    } else {
        std::fclose(f);
    }
    return s;
}

void myx_character_store_close(myx_character_store *s) { std::free(s); }

int myx_character_store_count(const myx_character_store *s) {
    int n = 0;
    for (int i = 0; i < MYX_CHARACTER_SLOTS; i++) {
        char p[1100];
        slot_path(p, sizeof(p), s->dir, i);
        FILE *f = std::fopen(p, "rb");
        if (f) { std::fclose(f); n++; }
    }
    return n;
}

int myx_character_store_active(const myx_character_store *s) {
    char ap[1100];
    active_path(ap, sizeof(ap), s->dir);
    FILE *f = std::fopen(ap, "rb");
    if (!f) return -1;
    int a = -1;
    if (std::fscanf(f, "%d", &a) != 1) a = -1;
    std::fclose(f);
    if (a < 0 || a >= MYX_CHARACTER_SLOTS) return -1;
    return a;
}

int myx_character_store_set_active(myx_character_store *s, int slot) {
    if (slot < 0 || slot >= MYX_CHARACTER_SLOTS) return -1;
    char ap[1100];
    active_path(ap, sizeof(ap), s->dir);
    FILE *f = std::fopen(ap, "wb");
    if (!f) return -1;
    std::fprintf(f, "%d\n", slot);
    std::fclose(f);
    return 0;
}

myx_character *myx_character_store_get(myx_character_store *s, int slot) {
    if (slot < 0 || slot >= MYX_CHARACTER_SLOTS) return nullptr;
    char p[1100];
    slot_path(p, sizeof(p), s->dir, slot);
    FILE *f = std::fopen(p, "rb");
    if (!f) return myx_character_create_default();
    std::fseek(f, 0, SEEK_END);
    long sz = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (sz <= 0) { std::fclose(f); return myx_character_create_default(); }
    uint8_t *buf = (uint8_t *)std::malloc((size_t)sz);
    if (!buf) { std::fclose(f); return nullptr; }
    size_t rd = std::fread(buf, 1, (size_t)sz, f);
    std::fclose(f);
    myx_character *c = nullptr;
    int r = myx_character_load(buf, rd, &c);
    std::free(buf);
    /* On corruption myx_character_load already yields a usable default
     * character in `c` (negative return); only allocation failure gives NULL.
     * Either way the caller receives a valid character and owns it. */
    if (!c) return myx_character_create_default();
    if (r != 0) {
        /* Corrupt slot: keep the default but report via stderr for diagnostics. */
        std::fprintf(stderr, "myx_character_store: slot %d corrupt (code %d); using default\n",
                     slot, r);
    }
    return c;
}

int myx_character_store_save(myx_character_store *s, int slot, const myx_character *c) {
    if (slot < 0 || slot >= MYX_CHARACTER_SLOTS || !c) return -1;
    size_t need = myx_character_serialized_size();
    uint8_t *buf = (uint8_t *)std::malloc(need);
    if (!buf) return -1;
    size_t len = 0;
    int r = myx_character_save(c, buf, need, &len);
    if (r != 0) { std::free(buf); return -1; }
    char p[1100];
    slot_path(p, sizeof(p), s->dir, slot);
    FILE *f = std::fopen(p, "wb");
    if (!f) { std::free(buf); return -1; }
    size_t w = std::fwrite(buf, 1, len, f);
    std::fclose(f);
    std::free(buf);
    return (w == len) ? 0 : -1;
}

int myx_character_store_rename(myx_character_store *s, int slot, const char *name) {
    myx_character *c = myx_character_store_get(s, slot);
    if (!c) return -1;
    myx_character_set_name(c, name);
    int r = myx_character_store_save(s, slot, c);
    myx_character_destroy(c);
    return r;
}

int myx_character_store_duplicate(myx_character_store *s, int from_slot, int to_slot) {
    if (from_slot < 0 || from_slot >= MYX_CHARACTER_SLOTS ||
        to_slot < 0 || to_slot >= MYX_CHARACTER_SLOTS) return -1;
    myx_character *c = myx_character_store_get(s, from_slot);
    if (!c) return -1;
    int r = myx_character_store_save(s, to_slot, c);
    myx_character_destroy(c);
    return r;
}

int myx_character_store_delete(myx_character_store *s, int slot) {
    if (slot < 0 || slot >= MYX_CHARACTER_SLOTS) return -1;
    char p[1100];
    slot_path(p, sizeof(p), s->dir, slot);
    std::remove(p);
    return 0;
}

} /* extern "C" */
