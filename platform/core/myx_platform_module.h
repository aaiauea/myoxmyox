/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * myx_platform_module.h - Native game-module loading.
 *
 * Loading untrusted native game code is a host responsibility, not engine-core
 * logic. The core receives an already-resolved myx_game_entry_info from the
 * host. This interface lets a host adapter own the loading model (POSIX
 * dlopen/dlsym, Windows LoadLibrary, NDK dlopen, a statically linked module
 * table, or an explicitly designed Wasm loader).
 *
 * The engine core must never include this interface's implementation or call
 * it; only host adapters and their launchers do.
 */
#ifndef MYX_PLATFORM_MODULE_H
#define MYX_PLATFORM_MODULE_H

#include <memory>

namespace myx {

/* A loaded native module. The adapter owns the host handle and closes it when
 * the module is destroyed. */
class PlatformGameModule {
public:
    virtual ~PlatformGameModule() = default;

    /* true when the host accepted and loaded the module. */
    virtual bool is_loaded() const = 0;

    /* Resolve a symbol, or NULL when absent/unloaded. */
    virtual void *symbol(const char *name) = 0;

    /* Human-readable failure reason from the most recent open(). */
    virtual const char *last_error() const = 0;
};

/* Opens a native game module from `path`.
 *
 * Implementations return a non-NULL module object even when loading fails, so
 * the caller can always read last_error(); is_loaded() reports success. NULL
 * is returned only when the module object itself cannot be created.
 */
class PlatformGameModuleLoader {
public:
    virtual ~PlatformGameModuleLoader() = default;
    virtual std::unique_ptr<PlatformGameModule> open(const char *path) = 0;
};

} /* namespace myx */

#endif /* MYX_PLATFORM_MODULE_H */
