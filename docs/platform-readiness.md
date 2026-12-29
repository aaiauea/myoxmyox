# Platform readiness assessment

This is an architecture and source audit, not a support claim. Only platforms
with an actual successful build and test run should be called supported. The
current automated host coverage is Linux; Android has a configured NDK/Gradle
path and CI job, but this workspace has no Android SDK/NDK/device toolchain.

## Code classification

| Area | Current code | Portability notes |
|---|---|---|
| Shared data/core | `package/`, `character/`, `game_api/` | C11/C++17 data and ABI code. Character persistence routes exclusively through the injected `PlatformStorage` interface (no direct C stdio or POSIX filesystem calls in `character/`); package persistence still uses C stdio file APIs in places. Separate the remaining package file IO from storage to make a fully platform-neutral core. |
| Runtime | `runtime/myx_runtime.*`, `runtime/myx_input.*` | Game API, event pipeline, simulation lifecycle and input methods are reusable C++ code. The runtime obtains clock, storage and crash-reporting services through the injected `PlatformServices` aggregate (`myx_platform_services.h`) and does not call POSIX file/time/signal APIs directly; `InputSystem` is intentionally single-thread-affine, not internally synchronized. Module loading, process supervision and presentation remain host-adapter concerns outside the core. |
| Renderer/graphics | `renderer/`, `third_party/mini3` | The software rasterizer and framebuffer-oriented Mini3 API do not require a GPU and are the most readily reusable graphics path. Presentation is host-specific: Android copies pixels to a `Bitmap`/`SurfaceView`; the current CLI host writes screenshots. No shared window/surface adapter or hardware graphics backend exists. |
| Input | `runtime/myx_input.*`; Android controls in `GameActivity.kt` | The typed input pipeline, virtual joystick and D-pad are device-independent sources. Android supplies touch UI. Desktop keyboard/gamepad, browser DOM/Gamepad and Apple touch/controller adapters are not implemented. Input state must be mutated from one serialized owner thread (Android now queues UI commands to its render thread). |
| Host integration | `launcher/host_launcher.cpp`; `platform/android/app/src/main/jni/myxandroid.cpp` and Kotlin | The host launcher uses POSIX `fork`, `waitpid`, `dlopen`, `unistd` and `sys/*`. Android has JNI, Android logging/bitmap APIs, NDK `dlopen`, and a separate app process instead of `fork`. Apple would need a UIKit/SwiftUI shell and Objective-C++ bridge; Windows needs a Win32 host; web needs a browser/JS shell. |
| Filesystem/network/audio/windowing | `package/`, `character/`, `runtime/`, Android host | Package (`.myxm`) files still use path-based C stdio operations directly; save and character persistence go through the injected `PlatformStorage` abstraction (portable `std::filesystem` implementation by default, host-supplied elsewhere). Android supplies app-private directories. There is no networking implementation. Audio API is currently a no-op. Windowing is absent on the host and Android-specific in the app. Each target needs small storage, lifecycle, presentation and input adapters; do not add a general framework until a target requires it. |
| Build and packaging | root `CMakeLists.txt`, `tests/`; Android Gradle/NDK; `.myxm` package | Root CMake is C/C++-centric. The POSIX host adapter sources are gated to the explicitly supported targets (Linux, Android) rather than all UNIX, and the linker `--start-group`/`--end-group` wrappers were removed. Global compiler flags (`-Wall/-Wextra`) and the `m`/`dl` links remain POSIX-oriented and would need target-specific properties for other platforms. Android has a separate NDK source build and Gradle APK packaging. `.myxm` currently carries native libraries keyed to supported host ABIs; it is not an architecture-neutral game format. Windows toolchain selection, Apple app signing/bundling, and Emscripten output/package rules are absent. |

## Target assessment

| Target | Reuse potential | Main blockers / honest status |
|---|---|---|
| Linux | High; already the host development target | Host CMake build and tests are exercised in CI. The launcher is Linux/POSIX-oriented. |
| Android | High for C/C++ core and software renderer | An Android JNI/NDK/Gradle adapter already exists and is built by CI; local device/menu/touch testing is separate. The app process boundary replaces host `fork`. Do not infer device-level readiness from a desktop build. |
| macOS | High for the current native core; likely lowest-delta next target | POSIX time/filesystem/signals and `dlopen` have close equivalents, and the software renderer is reusable. Build the CLI host first, then provide a Cocoa/AppKit or SwiftUI shell and native input/window adapters for an app. Validate Apple compiler, CMake, packaging, signing and lifecycle on an actual Mac before claiming support. |
| Windows | Medium | The C/C++ logic and software renderer should be reusable, but runtime and character storage include POSIX headers/APIs; host launch uses `fork`/`dlopen`/`waitpid`; CMake currently assumes Unix-style compiler/link options. Add a narrow Win32 service/launcher adapter (clock, paths/files, crash reporting, `LoadLibrary`, process creation) and test MSVC or MinGW. |
| iOS / iPadOS | Medium for the core, low for the existing host model | Compile shared C/C++ sources through Xcode/CMake and wrap them with a UIKit/SwiftUI application using Objective-C++ at the boundary. Reuse the software framebuffer and present it through a native view. Do not assume Android JNI, `SurfaceView`, or filesystem paths transfer. Arbitrary downloaded native game libraries and runtime `dlopen` are not a sound App Store architecture: ship signed game code with the app or separately design an allowed, constrained content/bytecode model. Add touch/controller input, app lifecycle, sandboxed persistence and signing. |
| Web / WebAssembly | Medium for selected core/render code; low for the current package/launcher execution model | Emscripten can compile much of the C/C++ core, package parser, input pipeline and software renderer, subject to isolating POSIX calls and configuring a CMake toolchain. `fork` and native `.so` loading do not map to browser execution. Emscripten dynamic Wasm side modules are a distinct, loader/build-time model—not a drop-in for arbitrary native `.so`; initially statically link game code or use an explicitly designed Wasm module format. Browser file persistence is asynchronous/origin-scoped (for example, IDBFS-backed), input comes from DOM pointer/touch/keyboard/Gamepad events, and presentation needs a canvas bridge (potentially framebuffer-to-ImageData). WebAudio requires browser gesture/autoplay handling. Avoid pthreads initially; they require browser isolation and SharedArrayBuffer support. No Emscripten compiler or browser build is configured or tested here. |

## Recommended adapter boundary

Keep the existing `myx_game_api` ABI and game-facing runtime behavior. Incrementally
extract only the OS-sensitive pieces behind narrow C/C++ interfaces:

1. **Clock and persistence** — monotonic time, save/character path handling and
   crash-report writing. Keep package validation/data transforms independent of
   where bytes are stored.
2. **Game loading and isolation** — keep native module loading and process
   supervision in host adapters. The core should receive an already-resolved
   game entry point; platform hosts decide whether it came from `dlopen`, a
   statically linked module, or an explicitly supported Wasm loader.
3. **Presentation** — retain the CPU framebuffer and add a small present/copy
   adapter for Android, Apple views, desktop windows, or browser canvas.
4. **Input and lifecycle** — map platform events to typed input commands, then
   serialize them through the runtime owner thread. Do not make `InputSystem`
   internally locked merely to compensate for an adapter's thread crossings.
5. **Build targets** — keep the existing CMake host build and Android NDK build;
   add a target only alongside its adapter and a build/test job on that target's
   real toolchain.

The suggested first target is **macOS command-line host parity**, followed by a
small native Apple app shell only if iOS/iPadOS is a product goal. macOS exercises
the shared C/C++ core with less OS-service churn than Windows and avoids the
separate executable-code and browser sandbox constraints. This is a plan, not a
claim that macOS currently builds.

---

## PR #12 — Portable platform foundation (current state)

A deliberate platform boundary has been added under `platform/` (and
`platform/core/`). The boundary is split into narrow interfaces rather
than one large interface:

- Monotonic time: `myx_platform_clock.h` (`PlatformClock`)
- Filesystem / storage: `myx_platform_storage.h` (`PlatformStorage`)
- Crash reporting: `myx_platform_crash.h` (`PlatformCrashReporter`)
- Native module loading: `myx_platform_module.h` (`PlatformGameModuleLoader`)
- Process supervision: `myx_platform_process.h` (`PlatformProcessHost`)
- Presentation / surface: `myx_platform_surface.h` (`PlatformSurface`)
- Native input: `myx_platform_input.h` (`PlatformInputAdapter`)
- Aggregate (clock + storage + crash only): `myx_platform_services.h`

Module loading, process isolation, presentation, and input remain
host/adapter-only and are deliberately excluded from the core service
aggregate. The Linux POSIX adapter (`platform/host/posix/`) owns
`dlopen`/`dlsym`, `fork`/`waitpid`, and the fatal-signal crash
reporter. The portable default (`platform/std/`) uses C++17
`std::chrono`, `std::filesystem`, and streams; it has no POSIX,
Win32, Android, or Emscripten headers.

### What was isolated from core

- `runtime/myx_runtime.cpp`: `clock_gettime` removed; `mkdir/dirent`
  replaced by `PlatformStorage`; crash handler delegates to adapter;
  save IO uses `PlatformStorage`.
- `character/myx_character_store.cpp`: filesystem behavior moved behind
  `PlatformStorage`; file format preserved; no silent format change. Slot
  counting uses the storage-level `is_regular_file()` probe (which never
  opens the entry) rather than reading each candidate, so symlinks, FIFOs,
  sockets, devices and directories are excluded and a FIFO can never block
  the count.
- `launcher/host_launcher.cpp`: keeps `fork`/`waitpid`/`dlopen` as
  host responsibility; uses new `PlatformGameModule` / `PlatformProcessHost`
  interfaces.

### Build and test status (Linux host)

- Baseline verified before the corrective pass: 26/27 (the `runtime`
  crash-report assertion failed).
- Corrective pass results: full suite **28/28 passing** (Release and
  `-DMYX_WARNINGS_AS_ERRORS=ON`), including the new
  `platform_storage` unit test for `StdPlatformStorage` semantics.
- The crash-report test now installs the POSIX adapter
  (`myx::posix::install_platform_services()`) in the forked child before
  installing the handler, so the real sigaction-based reporter is exercised
  (the portable std default is a deliberate no-op for supervised hosts).
  The report format is unchanged.
- Character-store persistence routes exclusively through the injected
  `PlatformStorage`; the active-slot file is initialized only when genuinely
  absent, empty existing files are preserved, and read/write failures never
  trigger an overwrite. Regression tests cover preservation, empty files,
  missing initialization, read/write failures, absent backend, persistence
  through an injected backend, and slot counting that accepts only exact
  `slot_<int>.myxc` REGULAR files (symlinks, FIFOs, directories and
  malformed/out-of-range names excluded; the FIFO case is verified without
  blocking).
- The static-archive link order is acyclic
  (`myx_platform` <- `myx_character` <- `myx_runtime`), so the previous
  `-Wl,--start-group`/`-Wl,--end-group` wrappers were unnecessary and have
  been removed from the host launcher, `test_runtime`, and the physics test
  targets.
- Android NDK/Gradle build and device execution remain unverified in
  this workspace (no `ANDROID_HOME` / `ANDROID_NDK_HOME` / device). The
  Android JNI CMakeLists compiles the portable platform boundary
  (`platform/std/myx_platform_std.cpp` plus `platform/core` include paths)
  so the shared core sources build there unchanged.

### What remains platform-specific

- Process supervision (`fork`/`waitpid`) is host-only; no
  Windows/iOS/WASM emulation is attempted.
- Android JNI, EGL/GLES, `SurfaceView`, `Bitmap` lifecycle stay in
  `platform/android/`; no Android code moved to shared sources.
- Presentation/surface lifecycle (`PlatformSurface`) has a portable
  interface but only Android and CLI implementations exist.
- Native input integration (`PlatformInputAdapter`) is interface-only;
  Android and desktop adapters are partial.

### How to add a future platform

1. Create `platform/host/<target>/` with adapter headers implementing
   the narrow interfaces needed by that target (at minimum clock,
   storage, crash; module/process/presentation/input only if the host
   needs them).
2. Provide a `platform/std/`-compatible default if the target can use
   C++17 facilities (most can for clock/storage).
3. Add the adapter sources to a new `myx_platform`-equivalent target
   or extend the existing `myx_platform` with conditional sources.
4. Update CMake: target properties (not global flags), conditional
   source/config, correct `target_link_libraries` visibility.
5. Build and test on the real target toolchain; do not claim support
   from CMake configuration alone.

### Honest limitations / unverified targets

- Windows: no Win32 adapter, no `LoadLibrary`/`WaitForSingleObject`
  adapter, CMake still assumes Unix-style flags. Not supported.
- macOS / Apple: no Cocoa/AppKit/SwiftUI shell, no Apple signing/
  app bundle rules, no device build tested. Not claimed.
- WebAssembly: no Emscripten toolchain configured; `fork` and native
  `.so` loading have no browser equivalent; file persistence is
  async/origin-scoped; no build/test performed. Not claimed.
- Android: CI job exists (`host` + `android`); local device/menu/
  touch testing separate; this workspace does not have SDK/NDK.
- GLES3 GPU particles (transform feedback) are verified against a recording
  fake GL driver in `tests/test_gles_backend.cpp`, not on physical Android
  hardware; where transform feedback is unavailable the renderer reports
  CPU simulation instead of claiming GPU support.


## Corrective pass note (PR #12 follow-up)
The host launcher (launcher/host_launcher.cpp) remains a POSIX-specific harness; module loading and process supervision are not yet abstracted into the core interface from the launcher (option B documented in docs/platform-architecture.md). The core interfaces exist; the launcher uses them where clean, but retains direct POSIX APIs (fork/waitpid/dlopen) as host responsibility.
