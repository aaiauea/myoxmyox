/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * myx_platform_services.h - The services the portable engine core consumes.
 *
 * Only three services are needed inside the core: monotonic time, persistent
 * storage and crash reporting. Loading, process supervision, presentation and
 * native input remain host/adapter responsibilities and are intentionally not
 * part of this aggregate (see myx_platform.h).
 *
 * A host adapter installs its implementations at startup (before any runtime
 * or character store is created). The built-in defaults are the portable C++17
 * implementations in platform/std plus a no-op crash reporter, so core code and
 * tests run on a host with no adapter at all.
 */
#ifndef MYX_PLATFORM_SERVICES_H
#define MYX_PLATFORM_SERVICES_H

#include "myx_platform_clock.h"
#include "myx_platform_crash.h"
#include "myx_platform_storage.h"

namespace myx {

struct PlatformServices {
    const PlatformClock *clock = nullptr;
    const PlatformStorage *storage = nullptr;
    const PlatformCrashReporter *crash = nullptr;
};

/* The built-in portable defaults (C++17 <chrono>/<filesystem>, no-op crash
 * reporter). Pointers remain valid for the life of the process. */
const PlatformServices &default_platform_services();

/* The currently installed aggregate (initially the defaults). */
const PlatformServices &platform_services();

/* Install a replacement aggregate. The struct is copied; the objects it points
 * to must remain alive for as long as they can be used. Pass
 * default_platform_services() to restore the defaults. */
void set_platform_services(const PlatformServices &services);

} /* namespace myx */

#endif /* MYX_PLATFORM_SERVICES_H */
