/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * myx_platform_storage.h - Persistent byte storage.
 *
 * This is the only filesystem-shaped service the portable core uses. Paths are
 * caller-supplied byte strings; the adapter decides how they map to a host
 * filesystem, an app sandbox, a browser storage backend, or a test double.
 *
 * Every operation reports failure through its return value. The core must not
 * assume that a directory was created or that a write reached durable storage.
 * In particular read_file() returns false only when the file cannot be opened
 * or read; an existing empty file yields true with an empty `out`.
 */
#ifndef MYX_PLATFORM_STORAGE_H
#define MYX_PLATFORM_STORAGE_H

#include <cstddef>
#include <string>
#include <vector>

namespace myx {

class PlatformStorage {
public:
    virtual ~PlatformStorage() = default;

    /* Create a directory (and parents where the host requires it).
     * Returns true when the directory exists afterwards. Best-effort callers
     * may ignore a false result, but must not assume success. */
    virtual bool create_directory(const char *path) = 0;

    /* Read an entire file. false = missing, unreadable or a read error. */
    virtual bool read_file(const char *path, std::vector<unsigned char> &out) = 0;

    /* Create or replace a file with exactly `size` bytes. */
    virtual bool write_file(const char *path, const void *data, std::size_t size) = 0;

    /* Remove an existing file. Returns true only when a file was removed. */
    virtual bool delete_file(const char *path) = 0;

    /* List the immediate children (files and directories) of `path`.
     * false = the directory cannot be enumerated. Names are unqualified. */
    virtual bool list_directory(const char *path, std::vector<std::string> &names) = 0;

    /* Join a directory and one path component using the host separator. */
    virtual std::string join_path(const char *dir, const char *name) const = 0;
};

} /* namespace myx */

#endif /* MYX_PLATFORM_STORAGE_H */
