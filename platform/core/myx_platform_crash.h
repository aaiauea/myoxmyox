/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * myx_platform_crash.h - Crash reporting.
 *
 * Fatal-signal handling is host-specific (POSIX sigaction, a Windows vectored
 * exception handler, Android/iOS process supervision, ...). The core only asks
 * the installed reporter to install itself; the adapter owns the mechanism and
 * the report format. The portable default does nothing, which is the correct
 * behaviour for a platform that supervises the process from outside.
 */
#ifndef MYX_PLATFORM_CRASH_H
#define MYX_PLATFORM_CRASH_H

namespace myx {

class PlatformCrashReporter {
public:
    virtual ~PlatformCrashReporter() = default;

    /* Install the reporter. `game_id` and `report_path` may be NULL; the
     * adapter chooses a default report location in that case. Safe to call
     * once at process start. */
    virtual void install(const char *game_id, const char *report_path) = 0;
};

} /* namespace myx */

#endif /* MYX_PLATFORM_CRASH_H */
