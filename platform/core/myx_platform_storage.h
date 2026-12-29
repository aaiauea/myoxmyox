/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * myx_platform_storage.h - Persistent byte storage.
 *
 * This is the only filesystem-shaped service the portable core uses. Paths are
 * caller-supplied byte strings; the adapter decides how they map to a host
 * filesystem, an app sandbox, a browser storage backend, or a test double.
 *
 * Reads report a three-way outcome so callers can distinguish a genuinely
 * missing file from a file that exists but could not be read:
 *   - StorageStatus::Ok       the file was read (it may be empty)
 *   - StorageStatus::NotFound the file does not exist
 *   - StorageStatus::Error    the file exists (or the operation failed) but could
 *                             not be completed for another reason
 *
 * The core must not assume that a directory was created, that a write reached
 * durable storage, or that a directory listing is complete. In particular an
 * existing empty file yields StorageStatus::Ok with an empty `out`; a failed
 * read yields StorageStatus::Error and leaves `out` cleared.
 */
#ifndef MYX_PLATFORM_STORAGE_H
#define MYX_PLATFORM_STORAGE_H

#include <cstddef>
#include <string>
#include <vector>

namespace myx {

/* Outcome of a storage operation that can fail for more than one reason. */
enum class StorageStatus {
    Ok = 0,      /* succeeded */
    NotFound,    /* the target does not exist */
    Error,       /* failed for another reason (unreadable, denied, ...) */
};

class PlatformStorage {
public:
    virtual ~PlatformStorage() = default;

    /* Create a directory (and parents where the host requires it).
     * Returns true when the directory exists afterwards. Best-effort callers
     * may ignore a false result, but must not assume success. */
    virtual bool create_directory(const char *path) = 0;

    /* Read an entire file.
     *   Ok      - the file was read; `out` holds its bytes (possibly empty)
     *   NotFound - no such file; `out` is cleared
     *   Error   - the file could not be read (or does not exist as a readable
     *             file); `out` is cleared
     * Callers must treat anything other than Ok as "no usable data". */
    virtual StorageStatus read_file(const char *path,
                                    std::vector<unsigned char> &out) = 0;

    /* Create or replace a file with exactly `size` bytes.
     * Returns true only when the full contents were written. */
    virtual bool write_file(const char *path, const void *data,
                            std::size_t size) = 0;

    /* Remove a file. Deliberately idempotent: returns true when the file was
     * removed OR did not exist, and false only on a genuine removal error.
     * Callers that need to distinguish "was absent" from "was removed" must
     * check existence separately. */
    virtual bool delete_file(const char *path) = 0;

    /* List the immediate children (files and directories) of `path`.
     * Returns true only when the directory was fully enumerated; on failure
     * `names` is cleared so a partial listing is never presented as complete. */
    virtual bool list_directory(const char *path,
                                std::vector<std::string> &names) = 0;

    /* Report whether `path` exists as a REGULAR file, without following
     * symlinks and without opening or reading the path:
     *   - a regular file            -> true
     *   - a symlink (even to a file)-> false
     *   - a FIFO, socket, device,
     *     directory, or other       -> false
     *   - a missing or unverifiable -> false
     * entry
     * The path is never opened, so probing entries such as FIFOs (which
     * block on open) is always safe. Callers that need the file's contents
     * must still use read_file. */
    virtual bool is_regular_file(const char *path) = 0;

    /* Join a directory and one path component using the host separator. */
    virtual std::string join_path(const char *dir, const char *name) const = 0;
};

} /* namespace myx */

#endif /* MYX_PLATFORM_STORAGE_H */
