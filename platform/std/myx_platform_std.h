/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef MYX_PLATFORM_STD_H
#define MYX_PLATFORM_STD_H
#include "myx_platform_storage.h"
#include <fstream>
#include <filesystem>
#include <system_error>
#include <vector>
#include <string>
#include <limits>
namespace myx {
class StdPlatformStorage final : public PlatformStorage {
public:
    bool create_directory(const char *path) override {
        if (!path || !*path) return false;
        std::error_code ec;
        std::filesystem::create_directories(path, ec);
        return !ec && std::filesystem::is_directory(path, ec);
    }
    StorageStatus read_file(const char *path, std::vector<unsigned char> &out) override {
        out.clear();
        if (!path || !*path) return StorageStatus::Error;
        /* Distinguish a genuinely missing file from a file that exists but
         * cannot be read: existence is checked first, then the read. */
        std::error_code ec;
        const auto status = std::filesystem::symlink_status(path, ec);
        /* A missing file may set ec (ENOENT) while still reporting
         * file_type::not_found; check the type first so NotFound is not
         * misclassified as Error. */
        if (status.type() == std::filesystem::file_type::not_found &&
            (!ec || ec == std::errc::no_such_file_or_directory ||
             ec == std::errc::not_a_directory))
            return StorageStatus::NotFound;
        if (ec) return StorageStatus::Error;
        if (status.type() != std::filesystem::file_type::regular)
            return StorageStatus::Error;
        std::ifstream f(path, std::ios::binary);
        if (!f) return StorageStatus::Error;
        out.assign(std::istreambuf_iterator<char>(f),
                   std::istreambuf_iterator<char>());
        /* A short read (I/O error mid-file) must not be reported as success
         * with a truncated buffer. */
        if (!f.good() && !f.eof()) {
            out.clear();
            return StorageStatus::Error;
        }
        return StorageStatus::Ok;
    }
    bool write_file(const char *path, const void *data, std::size_t size) override {
        if (!path || !*path) return false;
        /* A nonzero write with a null data pointer is a caller bug: reject it
         * rather than dereferencing null (which would be undefined behavior or
         * a silent no-op depending on the stream implementation). */
        if (size > 0 && !data) return false;
        if (size >
            static_cast<std::size_t>((std::numeric_limits<std::streamsize>::max)()))
            return false;
        std::error_code ec;
        const auto existing = std::filesystem::symlink_status(path, ec);
        if (!ec && existing.type() != std::filesystem::file_type::not_found &&
            existing.type() != std::filesystem::file_type::regular)
            return false;
        if (ec && existing.type() != std::filesystem::file_type::not_found)
            return false;
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        if (size > 0) {
            f.write(static_cast<const char*>(data),
                    static_cast<std::streamsize>(size));
            if (!f) return false; /* write error */
        }
        /* Explicitly flush and close so buffered data reaches the filesystem
         * and so close-time errors (e.g. full disk, ENOSPC) are detected
         * before we report success. */
        f.flush();
        if (!f) return false;
        f.close();
        /* A failed close (e.g. write error surfacing at close) must not be
         * reported as success. */
        return f.good();
    }
    bool delete_file(const char *path) override {
        if (!path || !*path) return false;
        /* Deliberately idempotent: removing a nonexistent file is not an
         * error, so it reports success (see myx_platform_storage.h). */
        std::error_code ec;
        const auto status = std::filesystem::symlink_status(path, ec);
        if (!ec && status.type() != std::filesystem::file_type::not_found &&
            status.type() != std::filesystem::file_type::regular &&
            status.type() != std::filesystem::file_type::symlink)
            return false;
        std::filesystem::remove(path, ec);
        return !ec;
    }
    bool list_directory(const char *path, std::vector<std::string> &names) override {
        names.clear();
        if (!path || !*path) return false;
        std::error_code ec;
        /* Enumerate with the error-code iterator: any failure (missing dir,
         * permission, or a mid-iteration error) clears the output so a partial
         * listing is never presented as a complete result. */
        for (std::filesystem::directory_iterator it(path, ec);
             it != std::filesystem::directory_iterator(); it.increment(ec)) {
            if (ec) break;
            names.push_back(it->path().filename().string());
        }
        if (ec) { names.clear(); return false; }
        return true;
    }
    bool is_regular_file(const char *path) override {
        if (!path || !*path) return false;
        std::error_code ec;
        /* symlink_status (not status): a symlink must be reported as a
         * symlink, never as the regular file it points to. The type check
         * alone already rejects missing paths (file_type::not_found), so the
         * result is false for anything that is not a regular file - and the
         * path is never opened, so a FIFO can never block this probe. */
        return std::filesystem::symlink_status(path, ec).type() ==
               std::filesystem::file_type::regular && !ec;
    }
    std::string join_path(const char *a, const char *b) const override {
        return (std::filesystem::path(a) / b).string();
    }
};
} /* namespace myx */
#endif
