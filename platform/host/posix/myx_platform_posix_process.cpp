/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * myx_platform_posix_process.cpp - process supervision and isolation (POSIX).
 *
 * ADR 0003: the host runs untrusted game code in a fork()ed child so a crash
 * cannot take the launcher down. This adapter is the only place in the project
 * that calls fork/waitpid. Platforms without fork (Windows, iOS, WebAssembly)
 * provide a different implementation or none at all; the core never calls this.
 */
#include "myx_platform_posix.h"

#include <cstdio>
#include <cerrno>
#include <sys/wait.h>
#include <unistd.h>

namespace myx {
namespace posix {
namespace {

class PosixProcessHost final : public PlatformProcessHost {
public:
    PlatformProcessResult run_isolated(int (*child)(void *user), void *user) override {
        PlatformProcessResult result;
        if (!child) return result;

        fflush(nullptr);
        const pid_t pid = fork();
        if (pid < 0) return result;
        if (pid == 0) {
            /* Child: _exit so parent atexit handlers/destructors do not run
             * twice. */
            const int code = child(user);
            _exit(code);
        }

        int status = 0;
        for (;;) {
            if (waitpid(pid, &status, 0) >= 0) break;
            if (errno == EINTR) continue;
            return result;
        }
        result.launched = true;
        if (WIFEXITED(status)) {
            result.exited = true;
            result.exit_code = WEXITSTATUS(status);
        } else if (WIFSIGNALED(status)) {
            result.signaled = true;
            result.signal_number = WTERMSIG(status);
        }
        return result;
    }
};

} /* namespace */

const PlatformProcessHost &process_host() {
    static const PosixProcessHost host;
    return host;
}

} /* namespace posix */
} /* namespace myx */
