/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * myx_platform_posix_module.cpp - native game-module loading (dlopen/dlsym).
 *
 * ADR 0001: the host loads .so game modules from an extracted path. This adapter
 * is the only place in the project that calls dlopen/dlsym/dlclose.
 */
#include "myx_platform_posix.h"

#include <dlfcn.h>
#include <cstddef>
#include <memory>
#include <new>
#include <string>

namespace myx {
namespace posix {
namespace {

class PosixGameModule final : public PlatformGameModule {
public:
    PosixGameModule() = default;
    ~PosixGameModule() override {
        if (handle_) dlclose(handle_);
    }

    bool is_loaded() const override { return handle_ != nullptr; }
    void *symbol(const char *name) override {
        if (!handle_ || !name) return nullptr;
        return dlsym(handle_, name);
    }
    const char *last_error() const override { return error_.c_str(); }

private:
    friend class PosixGameModuleLoader;
    void *handle_ = nullptr;
    std::string error_;
};

class PosixGameModuleLoader final : public PlatformGameModuleLoader {
public:
    std::unique_ptr<PlatformGameModule> open(const char *path) override {
        auto module = std::unique_ptr<PosixGameModule>(new (std::nothrow) PosixGameModule());
        if (!module) return nullptr;
        if (!path || !*path) {
            module->error_ = "invalid module path";
            return module;
        }

        dlerror(); /* clear any stale error */
        void *handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
        if (!handle) {
            const char *err = dlerror();
            module->error_ = err ? err : "dlopen failed";
            return module;
        }
        module->handle_ = handle;
        return module;
    }
};

} /* namespace */

const PlatformGameModuleLoader &game_module_loader() {
    static const PosixGameModuleLoader loader;
    return loader;
}

} /* namespace posix */
} /* namespace myx */
