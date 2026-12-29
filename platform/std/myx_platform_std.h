/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef MYX_PLATFORM_STD_H
#define MYX_PLATFORM_STD_H
#include "myx_platform_storage.h"
#include <fstream>
#include <filesystem>
#include <vector>
#include <string>
namespace myx {
class StdPlatformStorage final : public PlatformStorage {
public:
    bool create_directory(const char *path) override {
        if (!path || !*path) return false;
        std::error_code ec; std::filesystem::create_directories(path, ec);
        return !ec && std::filesystem::is_directory(path, ec);
    }
    bool read_file(const char *path, std::vector<unsigned char> &out) override {
        out.clear(); std::ifstream f(path, std::ios::binary); if (!f) { return false; }
        out.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        return f.good() || f.eof();
    }
    bool write_file(const char *path, const void *data, std::size_t size) override {
        std::ofstream f(path, std::ios::binary); if (!f) return false;
        f.write((const char*)data, (std::streamsize)size); return f.good();
    }
    bool delete_file(const char *path) override { std::error_code ec; std::filesystem::remove(path, ec); return !ec; }
    bool list_directory(const char *path, std::vector<std::string> &names) override {
        names.clear(); std::error_code ec; auto it = std::filesystem::directory_iterator(path, ec); if (ec) return false; for (; it != std::filesystem::directory_iterator(); ++it) if (!ec) names.push_back(it->path().filename().string()); return true;
    }
    std::string join_path(const char *a, const char *b) const override { return (std::filesystem::path(a) / b).string(); }
};
} /* namespace myx */
#endif
