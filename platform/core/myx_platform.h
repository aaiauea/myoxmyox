/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * myx_platform.h - The Myoxmyox platform boundary (overview).
 *
 * The engine core (runtime, character model, package parser, physics, renderer
 * scene logic) is written against the narrow interfaces below. It never
 * includes a host operating-system header and never calls a host API directly.
 * A platform adapter supplies concrete implementations; the portable default
 * is built on C++17 standard-library facilities only.
 *
 * The boundary is deliberately split into small interfaces instead of one
 * service-locator god object:
 *
 *   myx_platform_clock.h    - monotonic time
 *   myx_platform_storage.h  - filesystem / persistent byte storage
 *   myx_platform_crash.h    - crash reporting
 *   myx_platform_module.h   - native game-module loading (host adapter only)
 *   myx_platform_process.h  - process supervision and isolation (host adapter only)
 *   myx_platform_surface.h  - presentation / surface lifecycle (adapter only)
 *   myx_platform_input.h    - native input / event integration (adapter only)
 *   myx_platform_services.h - the aggregate the engine core actually consumes
 *
 * Rules:
 *   - The core depends only on these interfaces and on myx_platform_std.
 *   - Host-specific implementations live in platform/host/<os>/ or in a
 *     platform app adapter (for example platform/android/).
 *   - Loading, process supervision, presentation and native input are NOT part
 *     of the core service aggregate: they are host/adapter responsibilities.
 *     The core receives an already-resolved game entry point.
 *   - The Game API (game_api/myx_game_api.h) and the .myxm format are
 *     unchanged by this boundary.
 *
 * See docs/platform-architecture.md for the architecture and the procedure for
 * adding a new platform.
 */
#ifndef MYX_PLATFORM_H
#define MYX_PLATFORM_H

#include "myx_platform_clock.h"
#include "myx_platform_storage.h"
#include "myx_platform_crash.h"
#include "myx_platform_module.h"
#include "myx_platform_process.h"
#include "myx_platform_surface.h"
#include "myx_platform_input.h"
#include "myx_platform_services.h"

#endif /* MYX_PLATFORM_H */
