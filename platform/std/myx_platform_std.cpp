/* SPDX-License-Identifier: GPL-3.0-only */
#include "myx_platform_services.h"
#include "myx_platform_std.h"
#include <chrono>
#include <fstream>
#include <filesystem>
#include <limits>
#include <string>
#include <system_error>
#include <vector>
namespace myx {
namespace {
class StdPlatformClock final : public PlatformClock {
public:
    double monotonic_seconds() const override {
        const auto now = std::chrono::steady_clock::now().time_since_epoch();
        return std::chrono::duration<double>(now).count();
    }
};
class NoopPlatformCrashReporter final : public PlatformCrashReporter {
public:
    void install(const char *, const char *) override {}
};
const PlatformServices &static_services() {
    static const StdPlatformClock clock;
    static const StdPlatformStorage storage;
    static const NoopPlatformCrashReporter crash;
    static const PlatformServices defaults = { &clock, &storage, &crash };
    return defaults;
}
PlatformServices &mutable_services() {
    static PlatformServices current = static_services();
    return current;
}
} /* namespace */
const PlatformServices &default_platform_services() { return static_services(); }
const PlatformServices &platform_services() { return mutable_services(); }
void set_platform_services(const PlatformServices &svcs) { mutable_services() = svcs; }
} /* namespace myx */
