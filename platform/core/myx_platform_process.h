/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * myx_platform_process.h - Process supervision and isolation.
 *
 * Running untrusted game code in an isolated process is a host responsibility
 * (ADR 0003). Some targets cannot offer it: Windows/iOS use a different
 * session model, WebAssembly cannot fork at all. Such adapters simply do not
 * provide an implementation. The engine core never calls this interface; the
 * host launcher uses it to supervise the game.
 */
#ifndef MYX_PLATFORM_PROCESS_H
#define MYX_PLATFORM_PROCESS_H

namespace myx {

struct PlatformProcessResult {
    bool launched = false;   /* false = the host could not start/wait for the child */
    bool exited = false;     /* true = the child exited normally */
    bool signaled = false;   /* true = the child died from a signal */
    int exit_code = 0;       /* valid when exited */
    int signal_number = 0;   /* valid when signaled */
};

class PlatformProcessHost {
public:
    virtual ~PlatformProcessHost() = default;

    /* Run `child(user)` in an isolated host process and wait for it.
     * `launched` is false when the process could not be created or reaped. */
    virtual PlatformProcessResult run_isolated(int (*child)(void *user), void *user) = 0;
};

} /* namespace myx */

#endif /* MYX_PLATFORM_PROCESS_H */
