# Platform readiness assessment

This is an architecture and source audit, not a support claim. Only platforms
with an actual successful build and test run should be called supported. The
current automated host coverage is Linux; Android has a configured NDK/Gradle
path and CI job, but this workspace has no Android SDK/NDK/device toolchain.

## Code classification

| Area | Current code | Portability notes |
|---|---|---|
| Shared data/core | `package/`, `character/`, `game_api/` | C11/C++17 data and ABI code. Package and character persistence still use C stdio and POSIX directory/stat APIs in places; separate data logic from storage to make a truly platform-neutral core. |
| Runtime | `runtime/myx_runtime.*`, `runtime/myx_input.*` | Game API, event pipeline, simulation lifecycle and input methods are reusable C++ code. The runtime implementation directly uses POSIX monotonic time, file APIs, signals/crash reporting, and `unistd`/`sys/*`; `InputSystem` is intentionally single-thread-affine, not internally synchronized. Isolate those OS services before promising non-POSIX builds. |
| Renderer/graphics | `renderer/`, `third_party/mini3` | The software rasterizer and framebuffer-oriented Mini3 API do not require a GPU and are the most readily reusable graphics path. Presentation is host-specific: Android copies pixels to a `Bitmap`/`SurfaceView`; the current CLI host writes screenshots. No shared window/surface adapter or hardware graphics backend exists. |
| Input | `runtime/myx_input.*`; Android controls in `GameActivity.kt` | The typed input pipeline, virtual joystick and D-pad are device-independent sources. Android supplies touch UI. Desktop keyboard/gamepad, browser DOM/Gamepad and Apple touch/controller adapters are not implemented. Input state must be mutated from one serialized owner thread (Android now queues UI commands to its render thread). |
| Host integration | `launcher/host_launcher.cpp`; `platform/android/app/src/main/jni/myxandroid.cpp` and Kotlin | The host launcher uses POSIX `fork`, `waitpid`, `dlopen`, `unistd` and `sys/*`. Android has JNI, Android logging/bitmap APIs, NDK `dlopen`, and a separate app process instead of `fork`. Apple would need a UIKit/SwiftUI shell and Objective-C++ bridge; Windows needs a Win32 host; web needs a browser/JS shell. |
| Filesystem/network/audio/windowing | `package/`, `character/`, `runtime/`, Android host | Package/save/character files use path-based C/POSIX operations; Android supplies app-private directories. There is no networking implementation. Audio API is currently a no-op. Windowing is absent on the host and Android-specific in the app. Each target needs small storage, lifecycle, presentation and input adapters; do not add a general framework until a target requires it. |
| Build and packaging | root `CMakeLists.txt`, `tests/`; Android Gradle/NDK; `.myxm` package | Root CMake is C/C++-centric but includes Unix warning/link assumptions (including `-Wall/-Wextra`, `m`, and dynamic-loader libraries). Android has a separate NDK source build and Gradle APK packaging. `.myxm` currently carries native libraries keyed to supported host ABIs; it is not an architecture-neutral game format. Windows toolchain selection, Apple app signing/bundling, and Emscripten output/package rules are absent. |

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
