/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * myx_platform_clock.h - Monotonic time service.
 *
 * The engine core never reads a host clock (clock_gettime, GetTickCount,
 * CACurrentMediaTime, emscripten_get_now, ...). An adapter supplies an
 * implementation; the portable default uses C++17 <chrono>.
 *
 * Contract: monotonic_seconds() is non-decreasing for the life of the process
 * and is not affected by wall-clock adjustments. The epoch is arbitrary and
 * platform-defined; only differences are meaningful.
 */
#ifndef MYX_PLATFORM_CLOCK_H
#define MYX_PLATFORM_CLOCK_H

namespace myx {

class PlatformClock {
public:
    virtual ~PlatformClock() = default;

    /* Seconds since an arbitrary, steady epoch. Must never move backwards. */
    virtual double monotonic_seconds() const = 0;
};

} /* namespace myx */

#endif /* MYX_PLATFORM_CLOCK_H */
