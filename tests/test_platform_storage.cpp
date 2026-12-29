/* SPDX-License-Identifier: GPL-3.0-only */
/* test_platform_storage.cpp - StdPlatformStorage semantics:
 *   - read_file distinguishes NotFound from other failures
 *   - an existing empty file reads as Ok with empty data
 *   - write_file / delete_file semantics (delete is idempotent)
 *   - list_directory fails safely and never returns a partial listing
 *   - is_regular_file is true only for regular files and never opens the path
 *   - errors are propagated consistently
 */
#include "myx_platform_std.h"
#include "myx_platform_storage.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <set>
#include <string>
#include <system_error>
#include <vector>
#include <unistd.h>
#include <sys/stat.h>

static int failures = 0;

#define CHECK(cond, name) do { \
    if (cond) { printf("ok   %s\n", name); } \
    else { printf("FAIL %s (%s:%d)\n", name, __FILE__, __LINE__); failures++; } \
} while (0)

static void write_raw(const char *path, const char *data, size_t len) {
    FILE *f = fopen(path, "wb");
    if (!f) { perror("fopen"); exit(2); }
    if (len && fwrite(data, 1, len, f) != len) { perror("fwrite"); exit(2); }
    fclose(f);
}

int main(void) {
    char dir[] = "/tmp/myx_storage_test_XXXXXX";
    if (!mkdtemp(dir)) { perror("mkdtemp"); return 2; }
    printf("storage dir: %s\n", dir);

    myx::StdPlatformStorage st;

    /* ---------------- read_file ---------------- */

    /* Missing file: NotFound, output cleared. */
    {
        char p[1200];
        snprintf(p, sizeof(p), "%s/missing.bin", dir);
        std::vector<unsigned char> out;
        out.push_back(0xAA); /* must be cleared on failure */
        const myx::StorageStatus r = st.read_file(p, out);
        CHECK(r == myx::StorageStatus::NotFound, "read missing -> NotFound");
        CHECK(out.empty(), "read missing clears output");
    }

    /* Existing empty file: Ok with empty data (not NotFound). */
    {
        char p[1200];
        snprintf(p, sizeof(p), "%s/empty.bin", dir);
        write_raw(p, "", 0);
        std::vector<unsigned char> out;
        const myx::StorageStatus r = st.read_file(p, out);
        CHECK(r == myx::StorageStatus::Ok, "read empty file -> Ok");
        CHECK(out.empty(), "read empty file -> empty data");
    }

    /* Existing file with content: Ok, full contents. */
    {
        char p[1200];
        snprintf(p, sizeof(p), "%s/data.bin", dir);
        const char payload[] = "hello storage";
        write_raw(p, payload, sizeof(payload) - 1);
        std::vector<unsigned char> out;
        const myx::StorageStatus r = st.read_file(p, out);
        CHECK(r == myx::StorageStatus::Ok, "read existing -> Ok");
        CHECK(out.size() == sizeof(payload) - 1 &&
              memcmp(out.data(), payload, out.size()) == 0,
              "read existing -> exact contents");
    }

    /* Unreadable file: Error (distinguishable from NotFound). */
    if (geteuid() != 0) {
        char p[1200];
        snprintf(p, sizeof(p), "%s/noperm.bin", dir);
        write_raw(p, "secret", 6);
        if (chmod(p, 0000) != 0) { perror("chmod"); }
        else {
            std::vector<unsigned char> out;
            const myx::StorageStatus r = st.read_file(p, out);
            CHECK(r == myx::StorageStatus::Error, "read unreadable -> Error");
            CHECK(out.empty(), "read unreadable clears output");
            chmod(p, 0644);
        }
    } else {
        printf("skip read unreadable -> Error (running as root)\n");
    }

    /* ---------------- write_file ---------------- */

    {
        char p[1200];
        snprintf(p, sizeof(p), "%s/written.bin", dir);
        const char payload[] = "written data";
        CHECK(st.write_file(p, payload, sizeof(payload) - 1), "write creates file");
        std::vector<unsigned char> out;
        CHECK(st.read_file(p, out) == myx::StorageStatus::Ok &&
              out.size() == sizeof(payload) - 1 &&
              memcmp(out.data(), payload, out.size()) == 0,
              "write then read round-trip");
        /* Overwrite replaces exactly. */
        const char alt[] = "alt";
        CHECK(st.write_file(p, alt, sizeof(alt) - 1), "write overwrites");
        out.clear();
        CHECK(st.read_file(p, out) == myx::StorageStatus::Ok &&
              out.size() == sizeof(alt) - 1,
              "overwrite replaces contents exactly");
    }

    /* write_file: invalid arguments are rejected before any file is touched. */
    {
        char p[1200];
        snprintf(p, sizeof(p), "%s/invalid.bin", dir);
        /* Nonzero size with null data pointer: must be rejected, not a crash. */
        const char payload[] = "data";
        CHECK(!st.write_file(p, nullptr, sizeof(payload) - 1),
              "write null data + nonzero size -> false");
        /* A rejected write must not create the file. */
        std::vector<unsigned char> out;
        CHECK(st.read_file(p, out) == myx::StorageStatus::NotFound,
              "write rejected -> file not created");
        /* Null path: rejected. */
        CHECK(!st.write_file(nullptr, payload, sizeof(payload) - 1),
              "write null path -> false");
        /* Empty path: rejected. */
        CHECK(!st.write_file("", payload, sizeof(payload) - 1),
              "write empty path -> false");
    }

    /* write_file: zero-length write creates/truncates an empty file. */
    {
        char p[1200];
        snprintf(p, sizeof(p), "%s/zero.bin", dir);
        /* A zero-length write is legal (even with a null data pointer): it
         * creates or truncates the file to empty. */
        CHECK(st.write_file(p, nullptr, 0), "write zero-length -> true");
        std::vector<unsigned char> out;
        CHECK(st.read_file(p, out) == myx::StorageStatus::Ok,
              "zero-length write -> Ok on read");
        CHECK(out.empty(), "zero-length write -> empty file");
        /* Overwriting an existing file with zero length truncates it. */
        const char payload[] = "original";
        CHECK(st.write_file(p, payload, sizeof(payload) - 1),
              "write content before truncate");
        CHECK(st.write_file(p, nullptr, 0), "write zero-length truncates");
        out.clear();
        CHECK(st.read_file(p, out) == myx::StorageStatus::Ok && out.empty(),
              "zero-length write truncates existing to empty");
    }

    /* ---------------- delete_file ---------------- */

    {
        char p[1200];
        snprintf(p, sizeof(p), "%s/del.bin", dir);
        write_raw(p, "x", 1);
        CHECK(st.delete_file(p), "delete existing -> true");
        std::vector<unsigned char> out;
        CHECK(st.read_file(p, out) == myx::StorageStatus::NotFound,
              "deleted file reads as NotFound");
        /* Deliberate, documented idempotent semantics: deleting a
         * nonexistent file is not an error. */
        CHECK(st.delete_file(p), "delete nonexistent -> true (idempotent)");
    }

    /* ---------------- list_directory ---------------- */

    {
        char p[1200];
        snprintf(p, sizeof(p), "%s/sub", dir);
        if (mkdir(p, 0755) != 0 && errno != EEXIST) { perror("mkdir"); }
        write_raw((std::string(p) + "/a.bin").c_str(), "a", 1);
        write_raw((std::string(p) + "/b.bin").c_str(), "b", 1);
        std::vector<std::string> names;
        CHECK(st.list_directory(p, names), "list existing dir -> true");
        CHECK(names.size() == 2, "list existing dir -> 2 entries");
        std::set<std::string> got(names.begin(), names.end());
        CHECK(got.count("a.bin") == 1 && got.count("b.bin") == 1,
              "list existing dir -> expected names");
    }

    /* Missing directory: false, output cleared (not a partial listing). */
    {
        char p[1200];
        snprintf(p, sizeof(p), "%s/no_such_dir", dir);
        std::vector<std::string> names;
        names.push_back("stale"); /* must be cleared on failure */
        CHECK(!st.list_directory(p, names), "list missing dir -> false");
        CHECK(names.empty(), "list missing dir clears output");
    }

    /* A path that is a file, not a directory: false, output cleared. */
    {
        char p[1200];
        snprintf(p, sizeof(p), "%s/data.bin", dir);
        std::vector<std::string> names;
        CHECK(!st.list_directory(p, names), "list a file -> false");
        CHECK(names.empty(), "list a file clears output");
    }

    /* ---------------- is_regular_file ---------------- */

    /* Probing must not open the path: a FIFO probed here must neither
     * block nor be reported as regular. */
    {
        char p[1200];
        snprintf(p, sizeof(p), "%s/reg.bin", dir);
        write_raw(p, "x", 1);
        CHECK(st.is_regular_file(p), "is_regular_file regular file -> true");

        snprintf(p, sizeof(p), "%s/regdir", dir);
        if (mkdir(p, 0755) != 0 && errno != EEXIST) { perror("mkdir"); }
        CHECK(!st.is_regular_file(p), "is_regular_file directory -> false");

        snprintf(p, sizeof(p), "%s/nope.bin", dir);
        CHECK(!st.is_regular_file(p), "is_regular_file missing -> false");

        snprintf(p, sizeof(p), "%s/empty.bin", dir);
        CHECK(st.is_regular_file(p), "is_regular_file empty regular -> true");

        /* A symlink to a regular file is not itself a regular file. */
        char src[1200];
        char link[1200];
        snprintf(src, sizeof(src), "%s/reg.bin", dir);
        snprintf(link, sizeof(link), "%s/link.bin", dir);
        if (symlink(src, link) != 0) { perror("symlink"); }
        else {
            CHECK(!st.is_regular_file(link),
                  "is_regular_file symlink -> false (never follows)");
            unlink(link);
        }

        /* A FIFO must be reported as not-regular without blocking. */
        char fifo[1200];
        snprintf(fifo, sizeof(fifo), "%s/fifo.bin", dir);
        if (mkfifo(fifo, 0644) != 0) { perror("mkfifo"); }
        else {
            CHECK(!st.is_regular_file(fifo), "is_regular_file FIFO -> false");
            unlink(fifo);
        }
    }

    /* Special files and symlinks must be rejected rather than opened. */
    {
        char fifo[1200];
        snprintf(fifo, sizeof(fifo), "%s/read_fifo", dir);
        if (mkfifo(fifo, 0644) == 0) {
            std::vector<unsigned char> out;
            out.push_back(0xAA);
            CHECK(st.read_file(fifo, out) == myx::StorageStatus::Error,
                  "read FIFO -> Error without opening");
            CHECK(out.empty(), "read FIFO clears output");
            CHECK(!st.write_file(fifo, "x", 1),
                  "write FIFO -> false without opening");
            CHECK(!st.delete_file(fifo),
                  "delete FIFO -> false rather than removing special entry");
            unlink(fifo);
        }

        char src[1200];
        char link[1200];
        snprintf(src, sizeof(src), "%s/reg.bin", dir);
        snprintf(link, sizeof(link), "%s/read_link", dir);
        if (symlink(src, link) == 0) {
            std::vector<unsigned char> out;
            CHECK(st.read_file(link, out) == myx::StorageStatus::Error,
                  "read symlink -> Error");
            CHECK(out.empty(), "read symlink clears output");
            CHECK(!st.write_file(link, "x", 1),
                  "write symlink -> false");
            CHECK(st.delete_file(link),
                  "delete symlink removes link itself");
            unlink(link);
        }

        char dirpath[1200];
        snprintf(dirpath, sizeof(dirpath), "%s/regdir", dir);
        CHECK(!st.delete_file(dirpath),
              "delete directory -> false");
    }

    /* ---------------- create_directory ---------------- */

    {
        char p[1200];
        snprintf(p, sizeof(p), "%s/newdir/nested", dir);
        CHECK(st.create_directory(p), "create_directory makes nested dirs");
        std::vector<std::string> names;
        CHECK(st.list_directory(p, names), "created dir is listable");
        /* Creating an existing directory is not an error. */
        CHECK(st.create_directory(p), "create_directory existing -> true");
    }

    std::error_code cleanup_ec;
    std::filesystem::remove_all(dir, cleanup_ec);

    if (failures) { printf("%d FAILURES\n", failures); return 1; }
    printf("platform_storage: all tests passed\n");
    return 0;
}
