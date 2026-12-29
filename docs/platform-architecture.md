# Platform architecture — adding a new operating-system adapter

Status: PR #12 portable foundation (branch `arena/64640ffa-myoxmyox`).

## Boundary principle

The engine core (`runtime/`, `character/`, `game_api/`) must not include
platform-specific headers or call OS APIs directly. All OS-sensitive work is
behind narrow C++ interfaces in `platform/core/`.

The adapter split:

- `platform/std/` — portable C++17 defaults (used when no host adapter is
  installed, or as a base for targets that can use `std::chrono`/`std::filesystem`).
- `platform/host/posix/` — Linux host adapter owning `sigaction`/`dlopen`/
  `fork`/`waitpid`. This is the only adapter currently implemented and tested.
- `platform/host/<target>/` — future adapter directories (not yet present for
  Windows, Apple, WebAssembly; do not add empty directories and claim support).
- `platform/android/` — Android-specific JNI/EGL/Bitmap/lifecycle; kept
  separate from shared sources.

## Interface responsibilities

| Interface | Owner of implementation | What it replaces in core |
|---|---|---|
| `PlatformClock` | Adapter (std; portable default) | `clock_gettime(CLOCK_MONOTONIC, ...)` |
| `PlatformStorage` | Adapter (std; portable default) | `mkdir`, `opendir/readdir`, `fopen/fread/fwrite`, `remove` |
| `PlatformCrashReporter` | Adapter (POSIX; std is no-op) | `sigaction`, `open`/`write`/`close`, `raise` |
| `PlatformGameModuleLoader` | Adapter (POSIX) | `dlopen`/`dlsym`/`dlclose` |
| `PlatformProcessHost` | Adapter (POSIX) | `fork`/`waitpid` |
| `PlatformSurface` | Adapter (Android / CLI / future) | Presentation/surface lifecycle |
| `PlatformInputAdapter` | Adapter (Android / desktop) | Native touch/controller/event integration |

`PlatformStorage` also exposes `is_regular_file()`, a non-opening probe that
reports whether a path exists as a regular file without following symlinks.
Callers use it instead of opening every candidate, so entries such as FIFOs
(which block on open) can never stall a directory scan. The only implemented
storage/clock adapter today is the portable `std` one; the POSIX adapter
implements crash reporting, module loading and process supervision only.

The core aggregate `PlatformServices` only includes clock, storage, and crash.
Module loading, process supervision, presentation, and input are excluded by
design so hosts can supply a different loading/execution model (e.g., static
linking on iOS, Wasm loader in browser) without changing core logic.

## Service registry — lifecycle and substitution

`platform_services()` returns a process-lifetime mutable static (function-local
static in `platform/std/myx_platform_std.cpp`). `default_platform_services()`
provides the portable default. `set_platform_services()` allows a host adapter
to install overrides before any consumer creates a runtime.

Because `PlatformStorage` is accessed via a pointer captured at `open()` time,
substitution must happen before `myx_character_store_open()`. Tests can call
`set_platform_services()` with a mock aggregate; the character store caches
the storage pointer at construction, not at every call, to avoid repeated
locator overhead and to keep the interface narrow.

No constructor injection is used; the registry is a deliberately simple global
service locator. Rewriting it into per-object construction would expand scope
without improving portability, and would break existing `myx_game_api` ABI
consumers that rely on the current runtime initialization sequence.

**Safety properties verified:**
- Initialization is deterministic (`default_platform_services()` uses static
  locals, not uninitialized global order).
- Substitution does not invalidate already-opened stores (they hold the
  pointer captured at open).
- Restoration (`set_platform_services(prev)`) returns to previous pointers;
  no use-after-free because the adapter objects themselves are process-lifetime
  statics or adapter-owned instances.
- Tests can substitute and restore without game-code changes.

## Adding a future adapter — checklist

1. **Identify needed interfaces.** Process supervision and module loading are
   host-only; do not implement them in shared sources.
2. **Write adapter header and .cpp.** Put them in `platform/host/<target>/`.
3. **Implement only the interfaces the target needs.** For a CLI host with
   static linking, only clock + storage + crash may be needed.
4. **Use `platform/std/` as the portable reference implementation.** Its
   concrete clock and storage classes are implementation details in the
   `.cpp` file, not public base classes. Implement the relevant interfaces
   (`PlatformClock`, `PlatformStorage`) in the target adapter, reusing the
   standard-library approach where the target supports C++17 facilities.
5. **Keep the adapter's crash reporter inside the adapter.** The core must not
   call `sigaction`/`open`/`raise` directly; it delegates to the adapter.
6. **Update CMake correctly.** Use target properties (`target_link_libraries`,
   `target_include_directories`, `target_compile_features`) rather than
   global `add_compile_options` or hardcoded library lists. The static
   archives form an acyclic dependency chain
   (`myx_platform` <- `myx_character` <- `myx_runtime`), so
   `-Wl,--start-group` / `-Wl,--end-group` are unnecessary; link
   dependencies in reverse order (dependents first) instead. Do not add
   GNU-linker flags based on compiler identity alone.
7. **Build and test on the real target.** Do not claim support from CMake
   configure alone.

## Known limitations (honest)

- Implemented adapters: the portable `std` adapter (clock, storage, no-op
  crash) and the POSIX host adapter (crash reporting, module loading,
  process supervision). Verified by build and test: the Linux host
  (configure, build with `-Werror`, full CTest suite) in CI. Android has a
  CI build (debug APK); device/menu/touch execution is unverified in this
  workspace (no SDK/NDK/device). Windows/Apple/WASM have no adapter, no
  build, and no test — not supported.
- The crash-report test installs the POSIX adapter in its forked child
  before installing the handler; the portable std adapter is a deliberate
  no-op (no in-process signal handler), which is correct for supervised
  hosts.
- `PlatformSurface` and `PlatformInputAdapter` are interface-only; only
  partial Android and CLI implementations exist.
- The `.myxm` package format carries native libraries keyed to host ABIs;
  it is not architecture-neutral. Package persistence still uses C stdio
  file APIs directly in `package/`; only save/character persistence is
  routed through `PlatformStorage`.
