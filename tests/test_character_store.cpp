/* SPDX-License-Identifier: GPL-3.0-only */
/* test_character_store.cpp - slot persistence, active slot, corruption
 * recovery (a corrupt slot must still load as a usable default character),
 * and storage-backend semantics (active-slot preservation, empty existing
 * files, missing-file initialization, read/write failures, absent backend,
 * persistence through an injected PlatformStorage). */
#include "myx_character.h"
#include "myx_character_store.h"

#include "myx_platform_services.h"
#include "myx_platform_storage.h"

#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <csignal>
#include <cerrno>
#include <map>
#include <set>
#include <string>
#include <vector>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>

static int failures = 0;

#define CHECK(cond, name) do { \
    if (cond) { printf("ok   %s\n", name); } \
    else { printf("FAIL %s (%s:%d)\n", name, __FILE__, __LINE__); failures++; } \
} while (0)

/* ------------------------------------------------------------------ mock storage */
/* In-memory PlatformStorage double with per-operation failure injection.
 * Records every call so tests can assert that persistence went through the
 * injected backend and never touched the host filesystem directly. */
class MockStorage final : public myx::PlatformStorage {
public:
    bool fail_read = false;   /* read_file reports Error instead of Ok */
    bool fail_write = false;  /* write_file reports failure */
    bool fail_delete = false; /* delete_file reports failure */
    bool fail_list = false;   /* list_directory reports failure */
    bool fail_create = false; /* create_directory reports failure */

    std::map<std::string, std::vector<unsigned char>> files;
    /* Directory entries (basenames) that list_directory reports but that are
     * not readable regular files. Used to test that count() excludes
     * directories masquerading as slot files. */
    std::set<std::string> dirs;
    int reads = 0, writes = 0, deletes = 0, lists = 0, creates = 0;
    std::vector<std::string> read_paths;

    bool create_directory(const char *path) override {
        (void)path;
        creates++;
        return !fail_create;
    }
    myx::StorageStatus read_file(const char *path,
                                 std::vector<unsigned char> &out) override {
        reads++;
        read_paths.push_back(path ? path : "");
        out.clear();
        if (fail_read) return myx::StorageStatus::Error;
        /* A directory entry is not a readable regular file: report Error so
         * callers that require Ok exclude it. */
        {
            const std::string p = path ? path : "";
            const size_t slash = p.find_last_of('/');
            const std::string base = (slash == std::string::npos)
                                         ? p : p.substr(slash + 1);
            if (dirs.count(base)) return myx::StorageStatus::Error;
        }
        auto it = files.find(path ? path : "");
        if (it == files.end()) return myx::StorageStatus::NotFound;
        out = it->second;
        return myx::StorageStatus::Ok;
    }
    bool write_file(const char *path, const void *data, std::size_t size) override {
        writes++;
        if (fail_write) return false;
        std::vector<unsigned char> v(size);
        if (size) std::memcpy(v.data(), data, size);
        files[path ? path : ""] = std::move(v);
        return true;
    }
    bool delete_file(const char *path) override {
        deletes++;
        if (fail_delete) return false;
        return files.erase(path ? path : "") > 0;
    }
    bool list_directory(const char *path,
                        std::vector<std::string> &names) override {
        lists++;
        names.clear();
        if (fail_list) return false;
        /* Emulate a directory: collect the basenames of stored files and
         * directory entries. */
        const std::string prefix = std::string(path ? path : "") + "/";
        for (const auto &kv : files) {
            if (kv.first.compare(0, prefix.size(), prefix) == 0) {
                names.push_back(kv.first.substr(prefix.size()));
            }
        }
        names.insert(names.end(), dirs.begin(), dirs.end());
        return true;
    }
    std::string join_path(const char *dir, const char *name) const override {
        return std::string(dir ? dir : "") + "/" + (name ? name : "");
    }
    bool is_regular_file(const char *path) override {
        /* A stored file counts as a regular file; directory entries and
         * anything else do not. */
        if (!path || !*path) return false;
        return files.count(path) > 0;
    }
};

/* Install `storage` as the process-wide storage backend. Returns the previous
 * aggregate so the caller can restore it. */
static myx::PlatformServices install_storage(myx::PlatformStorage *storage) {
    const myx::PlatformServices prev = myx::platform_services();
    myx::PlatformServices next = prev;
    next.storage = storage;
    myx::set_platform_services(next);
    return prev;
}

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

    /* ------------------------------------------------------------------
     * Regression: storage-backend semantics (injected PlatformStorage).
     * ------------------------------------------------------------------ */

    /* 1. Existing active-slot preservation through the injected backend. */
    {
        MockStorage mock;
        mock.files[std::string(dir) + "/active.txt"] = {'3', '\n'};
        const myx::PlatformServices prev = install_storage(&mock);
        myx_character_store *st = myx_character_store_open(dir);
        CHECK(st != nullptr, "preserve: open with existing active slot");
        CHECK(myx_character_store_active(st) == 3, "preserve: active slot 3 read back");
        /* Open must NOT rewrite the existing active file. */
        CHECK(mock.writes == 0, "preserve: open did not rewrite active.txt");
        myx_character_store_close(st);
        myx::set_platform_services(prev);
    }

    /* 2. Empty existing active-slot file is preserved, not overwritten. */
    {
        MockStorage mock;
        mock.files[std::string(dir) + "/active.txt"] = {}; /* exists, empty */
        const myx::PlatformServices prev = install_storage(&mock);
        myx_character_store *st = myx_character_store_open(dir);
        CHECK(st != nullptr, "empty-file: open with empty active.txt");
        /* An empty active file has no usable slot number. */
        CHECK(myx_character_store_active(st) == -1, "empty-file: active is -1");
        CHECK(mock.writes == 0, "empty-file: open did not overwrite empty active.txt");
        /* The file still exists and is still empty afterwards. */
        CHECK(mock.files.count(std::string(dir) + "/active.txt") == 1 &&
              mock.files[std::string(dir) + "/active.txt"].empty(),
              "empty-file: active.txt remains empty");
        myx_character_store_close(st);
        myx::set_platform_services(prev);
    }

    /* 3. Missing active-slot file is initialized exactly once. */
    {
        MockStorage mock;
        const myx::PlatformServices prev = install_storage(&mock);
        myx_character_store *st = myx_character_store_open(dir);
        CHECK(st != nullptr, "missing-init: open with absent active.txt");
        CHECK(mock.writes == 1, "missing-init: active.txt initialized once");
        auto it = mock.files.find(std::string(dir) + "/active.txt");
        CHECK(it != mock.files.end() && it->second == std::vector<unsigned char>({'0', '\n'}),
              "missing-init: active.txt default content is \"0\\n\"");
        CHECK(myx_character_store_active(st) == 0, "missing-init: active defaults to 0");
        /* Reopening must not re-initialize (file now exists). */
        myx_character_store_close(st);
        mock.writes = 0;
        st = myx_character_store_open(dir);
        CHECK(mock.writes == 0, "missing-init: reopen does not re-initialize");
        CHECK(myx_character_store_active(st) == 0, "missing-init: active still 0 after reopen");
        myx_character_store_close(st);
        myx::set_platform_services(prev);
    }

    /* 4. Read failures are reported and never trigger an overwrite. */
    {
        MockStorage mock;
        mock.files[std::string(dir) + "/active.txt"] = {'2', '\n'};
        mock.fail_read = true;
        const myx::PlatformServices prev = install_storage(&mock);
        myx_character_store *st = myx_character_store_open(dir);
        CHECK(st != nullptr, "read-fail: open with failing reads");
        /* A read error must not be treated as "missing": no overwrite. */
        CHECK(mock.writes == 0, "read-fail: open did not overwrite on read error");
        CHECK(myx_character_store_active(st) == -1, "read-fail: active reports -1");
        myx_character_store_close(st);
        myx::set_platform_services(prev);
    }

    /* 5. Write failures are reported and no slot data is claimed. */
    {
        MockStorage mock;
        mock.fail_write = true;
        const myx::PlatformServices prev = install_storage(&mock);
        myx_character_store *st = myx_character_store_open(dir);
        CHECK(st != nullptr, "write-fail: open with failing writes");
        /* Initialization write fails: active falls back to "none", not a
         * fabricated value. */
        CHECK(myx_character_store_active(st) == -1, "write-fail: active is -1");
        myx_character *c = myx_character_create("W");
        CHECK(myx_character_store_save(st, 0, c) == -1, "write-fail: save reports failure");
        CHECK(myx_character_store_set_active(st, 1) == -1, "write-fail: set_active reports failure");
        myx_character_destroy(c);
        myx_character_store_close(st);
        myx::set_platform_services(prev);
    }

    /* 6. Missing storage backend: all operations fail explicitly. */
    {
        const myx::PlatformServices prev = install_storage(nullptr);
        myx_character_store *st = myx_character_store_open(dir);
        CHECK(st != nullptr, "no-backend: open still returns a store");
        CHECK(myx_character_store_count(st) == 0, "no-backend: count is 0");
        CHECK(myx_character_store_active(st) == -1, "no-backend: active is -1");
        myx_character *c = myx_character_create("N");
        CHECK(myx_character_store_save(st, 0, c) == -1, "no-backend: save fails");
        CHECK(myx_character_store_set_active(st, 0) == -1, "no-backend: set_active fails");
        CHECK(myx_character_store_delete(st, 0) == -1, "no-backend: delete fails");
        /* get() still returns a usable default (no storage needed). */
        myx_character *g = myx_character_store_get(st, 0);
        CHECK(g != nullptr, "no-backend: get returns default character");
        if (g) myx_character_destroy(g);
        myx_character_destroy(c);
        myx_character_store_close(st);
        myx::set_platform_services(prev);
    }

    /* 7. Active-slot changes persist through the injected backend. */
    {
        MockStorage mock;
        const myx::PlatformServices prev = install_storage(&mock);
        myx_character_store *st = myx_character_store_open(dir);
        CHECK(st != nullptr, "persist: open");
        CHECK(myx_character_store_set_active(st, 4) == 0, "persist: set active 4");
        auto it = mock.files.find(std::string(dir) + "/active.txt");
        CHECK(it != mock.files.end() && it->second == std::vector<unsigned char>({'4', '\n'}),
              "persist: active.txt holds \"4\\n\"");
        CHECK(myx_character_store_active(st) == 4, "persist: active reads back 4");
        /* Slot saves also route through the backend. */
        myx_character *c = myx_character_create("P");
        CHECK(myx_character_store_save(st, 2, c) == 0, "persist: save slot 2");
        CHECK(mock.files.count(std::string(dir) + "/slot_2.myxc") == 1,
              "persist: slot_2.myxc written via backend");
        myx_character_destroy(c);
        /* A fresh store over the same backend sees the persisted state. */
        myx_character_store_close(st);
        st = myx_character_store_open(dir);
        CHECK(myx_character_store_active(st) == 4, "persist: active survives reopen");
        CHECK(myx_character_store_count(st) == 1, "persist: count sees slot 2");
        myx_character_store_close(st);
        myx::set_platform_services(prev);
    }

    /* ------------------------------------------------------------------
     * Regression: myx_character_store_count() filename validation.
     * Only exact slot_<valid integer>.myxc entries in [0, SLOTS) that are
     * actual regular files are counted.
     * ------------------------------------------------------------------ */

    /* 8. Malformed names are rejected. */
    {
        MockStorage mock;
        const std::string d = dir;
        mock.files[d + "/slot_0.myxc"] = {'x'};          /* valid */
        mock.files[d + "/slot_backup.myxc"] = {'x'};     /* bad: 'backup' */
        mock.files[d + "/slot_0.myxc.bak"] = {'x'};      /* bad: suffix */
        mock.files[d + "/slot_999.myxc"] = {'x'};        /* bad: out of range */
        mock.files[d + "/slot_-1.myxc"] = {'x'};         /* bad: negative */
        mock.files[d + "/slot_00.myxc"] = {'x'};         /* bad: leading zero */
        mock.files[d + "/nota slot.myxc"] = {'x'};       /* bad: prefix */
        mock.files[d + "/active.txt"] = {'0', '\n'};     /* not a slot */
        const myx::PlatformServices prev = install_storage(&mock);
        myx_character_store *st = myx_character_store_open(dir);
        CHECK(st != nullptr, "count-format: open");
        CHECK(myx_character_store_count(st) == 1,
              "count-format: only slot_0.myxc counted (1)");
        myx_character_store_close(st);
        myx::set_platform_services(prev);
    }

    /* 9. Out-of-range indices are rejected, in-range accepted. */
    {
        MockStorage mock;
        const std::string d = dir;
        for (int i = 0; i < MYX_CHARACTER_SLOTS; i++) {
            char p[1200]; snprintf(p, sizeof(p), "%s/slot_%d.myxc", d.c_str(), i);
            mock.files[p] = {'x'};
        }
        mock.files[d + "/slot_8.myxc"] = {'x'};   /* == SLOTS, out of range */
        mock.files[d + "/slot_100.myxc"] = {'x'}; /* out of range */
        const myx::PlatformServices prev = install_storage(&mock);
        myx_character_store *st = myx_character_store_open(dir);
        CHECK(st != nullptr, "count-range: open");
        CHECK(myx_character_store_count(st) == MYX_CHARACTER_SLOTS,
              "count-range: all in-range slots counted");
        myx_character_store_close(st);
        myx::set_platform_services(prev);
    }

    /* 10. Directories masquerading as slot files are excluded. */
    {
        MockStorage mock;
        const std::string d = dir;
        mock.files[d + "/slot_0.myxc"] = {'x'};   /* valid regular file */
        mock.dirs.insert("slot_1.myxc");          /* directory, not a file */
        mock.dirs.insert("slot_backup.myxc");    /* directory, bad name */
        const myx::PlatformServices prev = install_storage(&mock);
        myx_character_store *st = myx_character_store_open(dir);
        CHECK(st != nullptr, "count-dirs: open");
        CHECK(myx_character_store_count(st) == 1,
              "count-dirs: only the regular slot_0.myxc counted (1)");
        myx_character_store_close(st);
        myx::set_platform_services(prev);
    }

    /* ------------------------------------------------------------------
     * Regression: count() accepts ONLY regular files. A symlink (even to a
     * regular file), FIFO, socket, device or directory must not count, and
     * probing must never open the entry (a FIFO would block on open).
     * These checks run against the real filesystem through the default
     * StdPlatformStorage backend.
     * ------------------------------------------------------------------ */

    /* Runs count() in a forked child with a hard timeout: a regression that
     * opens a FIFO and blocks fails the test instead of hanging the suite.
     * Returns the count, -1 on timeout, -2 on other failure. */
    auto count_with_timeout = [](myx_character_store *st, int seconds) -> int {
        const pid_t pid = fork();
        if (pid < 0) return -2;
        if (pid == 0) {
            alarm(seconds);
            const int n = myx_character_store_count(st);
            _exit(n);
        }
        int status = 0;
        if (waitpid(pid, &status, 0) < 0) return -2;
        if (WIFSIGNALED(status) && WTERMSIG(status) == SIGALRM) return -1;
        if (WIFEXITED(status)) return WEXITSTATUS(status);
        return -2;
    };

    {
        const std::string sd = std::string(dir) + "/regfiles";
        if (mkdir(sd.c_str(), 0755) != 0 && errno != EEXIST) { perror("mkdir"); }

        /* Valid regular slot files. */
        {
            const std::string p = sd + "/slot_0.myxc";
            FILE *f = fopen(p.c_str(), "wb");
            CHECK(f != nullptr, "regfiles: create slot_0.myxc");
            if (f) { fputs("x", f); fclose(f); }
            const std::string q = sd + "/slot_1.myxc";
            f = fopen(q.c_str(), "wb");
            CHECK(f != nullptr, "regfiles: create slot_1.myxc");
            if (f) { fputs("x", f); fclose(f); }
        }
        /* Empty regular slot file: still a regular file, so it counts. */
        {
            const std::string p = sd + "/slot_4.myxc";
            FILE *f = fopen(p.c_str(), "wb");
            CHECK(f != nullptr, "regfiles: create empty slot_4.myxc");
            if (f) fclose(f);
        }
        /* Symlink to a regular file: must NOT count. */
        {
            const std::string p = sd + "/slot_2.myxc";
            if (symlink("slot_1.myxc", p.c_str()) != 0) { perror("symlink"); }
            else { CHECK(true, "regfiles: created slot_2.myxc symlink"); }
        }
        /* Directory named like a slot: must NOT count. */
        {
            const std::string p = sd + "/slot_3.myxc";
            if (mkdir(p.c_str(), 0755) != 0 && errno != EEXIST) { perror("mkdir slot dir"); }
            else { CHECK(true, "regfiles: created slot_3.myxc directory"); }
        }
        /* FIFO named like a slot: must NOT count and must NOT block. */
        bool fifo_ok = false;
        {
            const std::string p = sd + "/slot_5.myxc";
            if (mkfifo(p.c_str(), 0644) == 0) fifo_ok = true;
            else printf("skip FIFO entry (mkfifo unsupported on this filesystem)\n");
        }
        /* Malformed / out-of-range names as regular files: must NOT count. */
        {
            const char *bad[] = {"slot_00.myxc", "slot_backup.myxc",
                                 "slot_9.myxc", "slot_0.myxc.bak",
                                 "slot_-1.myxc", "nota slot.myxc"};
            for (const char *b : bad) {
                const std::string p = sd + "/" + b;
                FILE *f = fopen(p.c_str(), "wb");
                if (f) { fputs("x", f); fclose(f); }
            }
        }

        myx_character_store *st = myx_character_store_open(sd.c_str());
        CHECK(st != nullptr, "regfiles: open store");
        if (st) {
            /* slot_0, slot_1 and the empty slot_4 are regular files; the
             * symlink (slot_2), directory (slot_3), FIFO (slot_5) and the
             * malformed/out-of-range names are excluded. */
            const int expected = 3;
            const int n = count_with_timeout(st, 15);
            CHECK(n == expected,
                  "regfiles: only regular slot files counted (3)");
            if (n == -1) printf("regfiles: COUNT HUNG (FIFO open blocked)\n");
            if (fifo_ok) {
                /* With the FIFO present the count must still complete and
                 * exclude it: a regression that reads the FIFO would block
                 * and be caught by the timeout above. */
                CHECK(n == expected,
                      "regfiles: FIFO slot excluded, count did not block");
            }
            myx_character_store_close(st);
        }
    }

    /* 11. The fallback probing path (listing failure) uses the same
     * regular-file evidence instead of reading each candidate. */
    {
        MockStorage mock;
        mock.fail_list = true;   /* force the per-slot probing fallback */
        mock.fail_read = true;   /* reads must not be the evidence */
        const std::string d = dir;
        mock.files[d + "/slot_0.myxc"] = {'x'};
        mock.files[d + "/slot_1.myxc"] = {'x'};
        const myx::PlatformServices prev = install_storage(&mock);
        myx_character_store *st = myx_character_store_open(dir);
        CHECK(st != nullptr, "count-fallback: open");
        CHECK(myx_character_store_count(st) == 2,
              "count-fallback: probes count regular files without reading");
        myx_character_store_close(st);
        myx::set_platform_services(prev);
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
