/* SPDX-License-Identifier: GPL-3.0-only */
/* crash_game.c - deliberately broken example game for the isolation e2e test.
 *
 * Exports the standard entry ABI and then dereferences a null pointer in
 * on_update, so the host launcher test can prove that (a) the crash happens
 * in the supervised child process, and (b) the harness itself survives and
 * reports "GAME CRASHED" with a non-zero exit code (ADR 0003).
 */
#include "myx_game_api.h"

#include <string.h>
#include <stdio.h>

static void crash_on_init(void *user, const myx_game_api *api) {
    (void)user; (void)api;
}

static void crash_on_update(void *user, const myx_game_api *api, double dt) {
    (void)user; (void)api; (void)dt;
    printf("crash_game: about to dereference an invalid address\n");
    fflush(stdout);
    /* indirect through a volatile address so the compiler cannot fold the
     * invalid access away */
    volatile unsigned long bad = 0;
    *(volatile int *)bad = 42; /* SIGSEGV */
}

static void crash_on_shutdown(void *user, const myx_game_api *api) { (void)user; (void)api; }

static myx_game_entry_info g_entry;

static myx_game_entry_info *crash_entry(void) {
    memset(&g_entry, 0, sizeof(g_entry));
    g_entry.struct_size = sizeof(myx_game_entry_info);
    g_entry.entry_abi_version = MYX_ENTRY_ABI_VERSION;
    g_entry.game_id = "org.test.crashgame";
    g_entry.display_name = "Crash Test";
    g_entry.version_major = 1;
    g_entry.on_init = crash_on_init;
    g_entry.on_update = crash_on_update;
    g_entry.on_shutdown = crash_on_shutdown;
    return &g_entry;
}

/* The launcher looks for exactly this symbol name. */
myx_game_entry_info *myx_game_entry(void) { return crash_entry(); }
