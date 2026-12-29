/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * myx_platform_posix_crash.cpp - fatal-signal crash reporter (POSIX).
 *
 * Behaviour is unchanged from the original in-process handler: write a minimal
 * report (game id + signal number) to the report path, then restore the default
 * disposition and re-raise so the supervising launcher observes
 * WIFSIGNALED() (ADR 0003).
 *
 * The handler is strictly async-signal-safe: it uses only open/write/close/
 * raise plus local arithmetic. No libc formatting or string functions
 * (snprintf/strlen/strncpy) run inside the handler; the game id length is
 * captured at install() time and the signal number is formatted by hand. The
 * signal disposition is reset via SA_RESETHAND at install() time (not via
 * signal(), which POSIX does not list as async-signal-safe).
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
size_t g_game_id_len = 0;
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

/* Format a non-negative integer into `buf` (no libc calls; async-signal-safe).
 * Returns the number of digits written. */
size_t format_uint(char *buf, size_t cap, unsigned int value) {
    if (cap == 0) return 0;
    size_t n = 0;
    char tmp[24];
    do {
        if (n < sizeof(tmp)) tmp[n++] = static_cast<char>('0' + (value % 10));
        value /= 10;
    } while (value > 0 && n < sizeof(tmp));
    size_t out = 0;
    while (n > 0 && out + 1 < cap) {
        buf[out++] = tmp[--n];
    }
    return out;
}

void on_fatal_signal(int sig) {
    const int fd = open(g_report_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        static const char header[] = "Myoxmyox crash report\n";
        write_all(fd, header, sizeof(header) - 1);
        static const char prefix[] = "game_id: ";
        write_all(fd, prefix, sizeof(prefix) - 1);
        write_all(fd, g_game_id, g_game_id_len);
        static const char nl[] = "\n";
        write_all(fd, nl, sizeof(nl) - 1);
        static const char sig_prefix[] = "signal: ";
        write_all(fd, sig_prefix, sizeof(sig_prefix) - 1);
        char digits[24];
        const size_t dn = format_uint(digits, sizeof(digits),
                                      static_cast<unsigned int>(sig));
        write_all(fd, digits, dn);
        write_all(fd, nl, sizeof(nl) - 1);
        close(fd);
    }
    /* The handler was installed with SA_RESETHAND, so the signal disposition
     * is already reset to SIG_DFL by the kernel on this invocation. Re-raising
     * the fatal signal therefore terminates the process with the default
     * disposition (observed by the supervising launcher as WIFSIGNALED).
     * Only async-signal-safe calls run here: raise() is listed as safe by
     * POSIX; signal() is not, so it is deliberately not used. */
    raise(sig);
}

class PosixCrashReporter final : public PlatformCrashReporter {
public:
    void install(const char *game_id, const char *report_path) override {
        if (game_id) {
            strncpy(g_game_id, game_id, sizeof(g_game_id) - 1);
            g_game_id[sizeof(g_game_id) - 1] = '\0';
        } else {
            g_game_id[0] = '\0';
        }
        g_game_id_len = std::strlen(g_game_id);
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
        /* SA_RESETHAND: the kernel resets the disposition to SIG_DFL after
         * the handler runs, so the handler never needs to call signal() (not
         * async-signal-safe). This preserves the same observable behavior:
         * default termination and re-raise for the launcher (ADR 0003). */
        sa.sa_flags = SA_RESETHAND;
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
