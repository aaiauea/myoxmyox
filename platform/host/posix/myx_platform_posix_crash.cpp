/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * myx_platform_posix_crash.cpp - fatal-signal crash reporter (POSIX).
 *
 * Behaviour is unchanged from the original in-process handler: write a minimal
 * report (game id + signal number) to the report path, then restore the default
 * disposition and re-raise so the supervising launcher observes
 * WIFSIGNALED() (ADR 0003). Only async-signal-safe calls are used in the handler.
 */
#include "myx_platform_posix.h"

#include <cerrno>
#include <csignal>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

namespace myx {
namespace posix {
namespace {

char g_game_id[256] = {0};
char g_report_path[1024] = "/tmp/myox_crash.log";

void write_all(int fd, const char *buf, size_t len) {
    while (len > 0) {
        const ssize_t n = write(fd, buf, len);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (n == 0) break;
        buf += n;
        len -= static_cast<size_t>(n);
    }
}

void on_fatal_signal(int sig) {
    const int fd = open(g_report_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        const char *header = "Myoxmyox crash report\n";
        write_all(fd, header, strlen(header));
        const char *prefix = "game_id: ";
        write_all(fd, prefix, strlen(prefix));
        write_all(fd, g_game_id, strlen(g_game_id));
        write_all(fd, "\n", 1);
        char sigbuf[32];
        const int n = snprintf(sigbuf, sizeof(sigbuf), "signal: %d\n", sig);
        if (n > 0 && static_cast<size_t>(n) < sizeof(sigbuf))
            write_all(fd, sigbuf, static_cast<size_t>(n));
        close(fd);
    }
    signal(sig, SIG_DFL);
    raise(sig);
}

class PosixCrashReporter final : public PlatformCrashReporter {
public:
    void install(const char *game_id, const char *report_path) override {
        if (game_id) {
            strncpy(g_game_id, game_id, sizeof(g_game_id) - 1);
            g_game_id[sizeof(g_game_id) - 1] = '\0';
        }
        if (report_path) {
            strncpy(g_report_path, report_path, sizeof(g_report_path) - 1);
            g_report_path[sizeof(g_report_path) - 1] = '\0';
        } else {
            strncpy(g_report_path, "/tmp/myox_crash.log", sizeof(g_report_path) - 1);
            g_report_path[sizeof(g_report_path) - 1] = '\0';
        }

        struct sigaction sa;
        memset(&sa, 0, sizeof(sa));
        sa.sa_handler = &on_fatal_signal;
        sigaction(SIGSEGV, &sa, nullptr);
        sigaction(SIGABRT, &sa, nullptr);
        sigaction(SIGBUS, &sa, nullptr);
        sigaction(SIGILL, &sa, nullptr);
        sigaction(SIGFPE, &sa, nullptr);
    }
};

} /* namespace */

const PlatformCrashReporter &crash_reporter() {
    static const PosixCrashReporter reporter;
    return reporter;
}

void install_platform_services() {
    PlatformServices services = default_platform_services();
    services.crash = &crash_reporter();
    set_platform_services(services);
}

} /* namespace posix */
} /* namespace myx */

/* C-linkable accessor */
extern "C" myx::PlatformCrashReporter *myx_posix_crash_reporter(void) {
    return const_cast<myx::PlatformCrashReporter*>(&myx::posix::crash_reporter());
}
