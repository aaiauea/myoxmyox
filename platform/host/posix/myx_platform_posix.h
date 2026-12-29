/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * myx_platform_posix.h - Linux/POSIX host adapter.
 *
 * This adapter owns the POSIX-specific pieces the engine core must not touch:
 *   - fatal-signal crash reporting (sigaction),
 *   - native game-module loading (dlopen/dlsym/dlclose),
 *   - process supervision and isolation (fork/waitpid).
 *
 * The launcher installs it at startup with install_platform_services(). The
 * portable clock/storage defaults from platform/std are retained. The Android
 * adapter does NOT use this header: its JNI/EGL/Bitmap, loader and process model
 * live in platform/android/ and it keeps the portable defaults.
 */
#ifndef MYX_PLATFORM_POSIX_H
#define MYX_PLATFORM_POSIX_H

#include "myx_platform_crash.h"
#include "myx_platform_module.h"
#include "myx_platform_process.h"
#include "myx_platform_services.h"

namespace myx {
namespace posix {

/* Install the POSIX crash reporter, keeping the portable clock/storage
 * defaults. Call once at process start, before creating a runtime. */
void install_platform_services();

const PlatformCrashReporter &crash_reporter();
const PlatformGameModuleLoader &game_module_loader();
const PlatformProcessHost &process_host();

} /* namespace posix */
} /* namespace myx */

#endif /* MYX_PLATFORM_POSIX_H */
