/* SPDX-License-Identifier: GPL-3.0-only */
#include "myx_character_store.h"
#include "myx_character.h"

#include <cstring>
#include <cstdio>
#include <cstdlib>

#include <string>
#include <vector>
#include "myx_platform_storage.h"
#include "myx_platform_services.h"

namespace {

void slot_path(char *out, size_t cap, const char *dir, int slot) {
    std::snprintf(out, cap, "%s/slot_%d.myxc", dir, slot);
}

void active_path(char *out, size_t cap, const char *dir) {
    std::snprintf(out, cap, "%s/active.txt", dir);
}

/* Parse the active-slot file contents. Returns the slot index, or -1 when the
 * data is absent, empty, unparsable or out of range. */
int parse_active(const std::vector<uint8_t> &data) {
    if (data.empty()) return -1;
    char b[64];
    std::snprintf(b, sizeof(b), "%.*s",
                  (int)std::min(data.size(), (size_t)63), (const char *)data.data());
    int a = -1;
    std::sscanf(b, "%d", &a);
    if (a < 0 || a >= MYX_CHARACTER_SLOTS) return -1;
    return a;
}

} /* namespace */

struct myx_character_store {
    char dir[1024];
    myx::PlatformStorage *storage = nullptr;
};

extern "C" {

myx_character_store *myx_character_store_open(const char *dir) {
    if (!dir) return nullptr;
    myx_character_store *s = new (std::nothrow) myx_character_store();
    if (!s) return nullptr;
    std::snprintf(s->dir, sizeof(s->dir), "%s", dir);
    s->storage = const_cast<myx::PlatformStorage*>(myx::platform_services().storage);
    if (s->storage) s->storage->create_directory(s->dir);

    /* Initialize the active-slot file ONLY when it is genuinely absent.
     * An existing file - even an empty one, or one that cannot be read - is
     * preserved as-is; a failed read never triggers an overwrite. All
     * persistence goes through the injected PlatformStorage; there is no
     * direct filesystem fallback. */
    if (s->storage) {
        char ap[1100];
        active_path(ap, sizeof(ap), s->dir);
        std::vector<uint8_t> d;
        const myx::StorageStatus st = s->storage->read_file(ap, d);
        if (st == myx::StorageStatus::NotFound) {
            (void)s->storage->write_file(ap, "0\n", 2); /* default active slot */
        }
        /* Ok (existing file, possibly empty) or Error (unreadable): leave the
         * file exactly as it is. */
    }

    return s;
}

void myx_character_store_close(myx_character_store *s) { delete s; }

int myx_character_store_count(const myx_character_store *s) {
    if (!s) return 0;
    if (!s->storage) return 0; /* no backend: nothing can be persisted */
    std::vector<std::string> names;
    if (s->storage->list_directory(s->dir, names)) {
        int n = 0;
        for (const std::string &name : names) {
            if (name.empty() || name[0] == '.') continue;
            if (name.rfind("slot_", 0) == 0 &&
                name.find(".myxc") != std::string::npos) {
                n++;
            }
        }
        return n;
    }
    /* Directory enumeration failed: fall back to probing each slot through the
     * storage backend (never the host filesystem directly). */
    int n = 0;
    for (int i = 0; i < MYX_CHARACTER_SLOTS; i++) {
        char p[1100];
        slot_path(p, sizeof(p), s->dir, i);
        std::vector<uint8_t> d;
        if (s->storage->read_file(p, d) == myx::StorageStatus::Ok && !d.empty()) {
            n++;
        }
    }
    return n;
}

int myx_character_store_active(const myx_character_store *s) {
    if (!s) return -1;
    if (!s->storage) return -1; /* no backend: no persisted active slot */
    char ap[1100];
    active_path(ap, sizeof(ap), s->dir);
    std::vector<uint8_t> d;
    if (s->storage->read_file(ap, d) != myx::StorageStatus::Ok) return -1;
    return parse_active(d);
}

int myx_character_store_set_active(myx_character_store *s, int slot) {
    if (slot < 0 || slot >= MYX_CHARACTER_SLOTS || !s) return -1;
    if (!s->storage) return -1; /* no backend: cannot persist */
    char ap[1100];
    active_path(ap, sizeof(ap), s->dir);
    const std::string c = std::to_string(slot) + "\n";
    return s->storage->write_file(ap, c.c_str(), c.size()) ? 0 : -1;
}

myx_character *myx_character_store_get(myx_character_store *s, int slot) {
    if (slot < 0 || slot >= MYX_CHARACTER_SLOTS || !s) return nullptr;
    if (!s->storage) return myx_character_create_default();
    char p[1100];
    slot_path(p, sizeof(p), s->dir, slot);
    std::vector<uint8_t> data;
    if (s->storage->read_file(p, data) == myx::StorageStatus::Ok && !data.empty()) {
        myx_character *c = nullptr;
        int r = myx_character_load(data.data(), data.size(), &c);
        if (!c) return myx_character_create_default();
        if (r != 0) std::fprintf(stderr, "store: slot %d corrupt (code %d)\n", slot, r);
        return c;
    }
    return myx_character_create_default();
}

int myx_character_store_save(myx_character_store *s, int slot, const myx_character *c) {
    if (slot < 0 || slot >= MYX_CHARACTER_SLOTS || !c) return -1;
    if (!s || !s->storage) return -1; /* no backend: cannot persist */
    size_t need = myx_character_serialized_size();
    uint8_t *buf = (uint8_t *)std::malloc(need);
    if (!buf) return -1;
    size_t len = 0;
    int r = myx_character_save(c, buf, need, &len);
    if (r != 0) { std::free(buf); return -1; }
    char p[1100];
    slot_path(p, sizeof(p), s->dir, slot);
    const int ok = s->storage->write_file(p, (const char *)buf, len);
    std::free(buf);
    return ok ? 0 : -1;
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
    if (!s || slot < 0 || slot >= MYX_CHARACTER_SLOTS) return -1;
    if (!s->storage) return -1; /* no backend: cannot persist */
    char p[1100];
    slot_path(p, sizeof(p), s->dir, slot);
    /* delete_file is deliberately idempotent: removing an absent slot reports
     * success (see myx_platform_storage.h). */
    return s->storage->delete_file(p) ? 0 : -1;
}

} /* extern "C" */
