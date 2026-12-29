/* SPDX-License-Identifier: GPL-3.0-only */
/* test_character_store.cpp - slot persistence, active slot, corruption
 * recovery (a corrupt slot must still load as a usable default character). */
#include "myx_character.h"
#include "myx_character_store.h"

#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <unistd.h>

static int failures = 0;

#define CHECK(cond, name) do { \
    if (cond) { printf("ok   %s\n", name); } \
    else { printf("FAIL %s (%s:%d)\n", name, __FILE__, __LINE__); failures++; } \
} while (0)

int main(void) {
    char dir[] = "/tmp/myx_store_test_XXXXXX";
    if (!mkdtemp(dir)) { perror("mkdtemp"); return 2; }
    printf("store dir: %s\n", dir);

    myx_character_store *st = myx_character_store_open(dir);
    CHECK(st != nullptr, "open creates store");
    CHECK(myx_character_store_count(st) == 0, "starts empty");
    CHECK(myx_character_store_active(st) == 0, "active defaults to slot 0");

    /* save a character */
    myx_character *a = myx_character_create("Slot0");
    myx_character_set_hat(a, MYX_HAT_COWBOY);
    CHECK(myx_character_store_save(st, 0, a) == 0, "save slot 0");
    CHECK(myx_character_store_count(st) == 1, "count 1");

    /* get round-trip */
    myx_character *g = myx_character_store_get(st, 0);
    CHECK(g && strcmp(myx_character_name(g), "Slot0") == 0, "get slot 0");
    CHECK(g && myx_character_hat(g) == MYX_HAT_COWBOY, "hat persisted");
    if (g) myx_character_destroy(g);

    /* empty slot returns default */
    g = myx_character_store_get(st, 5);
    CHECK(g != nullptr, "empty slot returns default (non-NULL)");
    if (g) { CHECK(strcmp(myx_character_name(g), "Player") == 0, "empty slot default name"); }
    if (g) myx_character_destroy(g);

    /* out-of-range slot */
    CHECK(myx_character_store_get(st, -1) == nullptr, "negative slot rejected");
    CHECK(myx_character_store_get(st, MYX_CHARACTER_SLOTS) == nullptr, "slot >= 8 rejected");
    CHECK(myx_character_store_save(st, 99, a) == -1, "save out-of-range rejected");

    /* duplicate */
    CHECK(myx_character_store_duplicate(st, 0, 1) == 0, "duplicate 0 -> 1");
    g = myx_character_store_get(st, 1);
    CHECK(g && strcmp(myx_character_name(g), "Slot0") == 0, "duplicate round-trip");
    if (g) myx_character_destroy(g);
    CHECK(myx_character_store_count(st) == 2, "count 2");

    /* rename */
    CHECK(myx_character_store_rename(st, 1, "Renamed") == 0, "rename");
    g = myx_character_store_get(st, 1);
    CHECK(g && strcmp(myx_character_name(g), "Renamed") == 0, "rename persisted");
    if (g) myx_character_destroy(g);

    /* active slot */
    CHECK(myx_character_store_set_active(st, 1) == 0, "set active 1");
    CHECK(myx_character_store_active(st) == 1, "active is 1");
    CHECK(myx_character_store_set_active(st, 42) == -1, "set active out of range rejected");

    /* corrupt slot 0: must still return a usable default, not NULL/crash */
    {
        char path[1200];
        snprintf(path, sizeof(path), "%s/slot_0.myxc", dir);
        FILE *f = fopen(path, "r+b");
        CHECK(f != nullptr, "open slot file for corruption");
        if (f) {
            fseek(f, 0, SEEK_END);
            long sz = ftell(f);
            fseek(f, sz / 2, SEEK_SET); /* flip a byte inside the skin data */
            int ch = fgetc(f);
            fseek(f, sz / 2, SEEK_SET);
            fputc(ch ^ 0xFF, f);
            fclose(f);
        }
        g = myx_character_store_get(st, 0);
        CHECK(g != nullptr, "corrupt slot still loads (default character)");
        if (g) {
            CHECK(strcmp(myx_character_name(g), "Player") == 0, "corrupt slot -> default");
            myx_character_destroy(g);
        }
    }

    /* delete */
    CHECK(myx_character_store_delete(st, 1) == 0, "delete slot 1");
    CHECK(myx_character_store_count(st) == 1, "count after delete");
    CHECK(myx_character_store_delete(st, 1) == 0, "delete idempotent");


    /* regression: active slot preserved across reopen */
    {
        myx_character_store *st2 = myx_character_store_open(dir);
        CHECK(st2 != nullptr, "reopen store");
        CHECK(myx_character_store_active(st2) == 1, "active preserved after reopen");
        myx_character_store_set_active(st2, 3);
        CHECK(myx_character_store_active(st2) == 3, "set active to 3");
        myx_character_store_close(st2);
        myx_character_store *st3 = myx_character_store_open(dir);
        CHECK(st3 != nullptr, "reopen again");
        CHECK(myx_character_store_active(st3) == 3, "active preserved at 3");
        myx_character_store_set_active(st3, 0);
        CHECK(myx_character_store_active(st3) == 0, "reset to 0");
        myx_character_store_close(st3);
    }
    /* first-time init: new dir should default to 0 */
    {
        char newdir[1200]; snprintf(newdir, sizeof(newdir), "%s_init", dir);
        myx_character_store *st0 = myx_character_store_open(newdir);
        CHECK(st0 != nullptr, "first-time store open");
        CHECK(myx_character_store_active(st0) == 0, "first-time active is 0");
        myx_character_store_close(st0);
        char cmd2[1300]; snprintf(cmd2, sizeof(cmd2), "rm -rf '%s'", newdir); system(cmd2);
    }

    myx_character_destroy(a);
    myx_character_store_close(st);
    char cmd[1300];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", dir);
    if (system(cmd) != 0) printf("warning: temp dir cleanup failed\n");

    if (failures) { printf("%d FAILURES\n", failures); return 1; }
    printf("character_store: all tests passed\n");
    return 0;
}
