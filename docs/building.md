# Building Myoxmyox V0.1

For the source-based portability and platform status audit, see
[platform-readiness.md](platform-readiness.md). It is an assessment, not a
claim that unbuilt targets are supported.

## 1. Requirements

### Host (desktop Linux) — used for development, unit tests, and the end-to-end demo

| Tool            | Version / Notes                                   |
|-----------------|---------------------------------------------------|
| C / C++ compiler | GCC ≥ 11 or Clang ≥ 14 (C11 + C++17)            |
| CMake           | ≥ 3.20                                           |
| GNU Make        | any (used by vendored mini3 `Makefile`, optional)|
| Python          | ≥ 3.8 (for `tools/myxm-pack` / `myxm-inspect`)   |
| ninja (optional)| any — faster builds                              |

No GPU, no `apt`, and no network access to Debian mirrors are required for the
host build: rendering uses mini3's **software** (CPU) backend. PNG support uses
vendored `stb` (no system `libpng`/`zlib` needed).

Install on a Debian/Ubuntu dev box (these are **not** required in the sandbox,
where the toolchain is pre-provisioned):

```bash
sudo apt-get update
sudo apt-get install -y cmake ninja-build build-essential python3
```

### Android (target) — not executed in the sandbox; build is configured

| Tool                          | Pinned version (see `platform/android/build.gradle`) |
|------------------------------|------------------------------------------------------|
| Android Gradle Plugin (AGP)  | 8.5.2                                               |
| Gradle                       | 8.9 (wrapper-provided)                              |
| Kotlin Android plugin (KGP)  | 2.1.21 (supports Gradle 8.9 / AGP 8.5.2)            |
| `kotlin-bom`                 | 2.1.21 (kept in lockstep with KGP)                  |
| Android NDK                  | r27 (side-by-side; `ndkVersion`)                   | 
| `minSdk`                     | 24 (Android 7.0)                                    |
| `targetSdk`                  | 34                                                   |
| CMake (Android)              | 3.22.1 (SDK-side)                                   |
| Kotlin / Java `jvmTarget`    | 17                                                   |

ABIs: `arm64-v8a` (required), `x86_64` (optional, for emulators).

## 2. Host build & tests

```bash
git clone <this repo> myoxmyox && cd myoxmyox
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

Package-format regression tests run as `package`, `e2e_interop`, `host_e2e` and
`package_schema`. They cover V0.1 compatibility, schema-2 license and dependency
declarations, the API-level rule for bundled dependencies (checked against a
level-1 parser build), bundled-dependency loading (multiple dependencies, load
order, failure reporting, stale files), and engine-isolation checks. See
[docs/myxm-format.md](myxm-format.md) and
[docs/adr/0007-package-metadata-schema-2.md](adr/0007-package-metadata-schema-2.md).

The `package_schema` test fixtures are plain C shared libraries built by CMake.
`libmyx_test_dep_b.so` depends on `libmyx_test_dep_a.so`, and its RUNPATH is
dropped, so the order tests are meaningful. The Linux `-Wl,-soname` link flag is
used to give fixtures explicit sonames.

Launcher dependency behaviour: bundled dependencies are extracted to
`<save-root>/deps/`. Regular files and symlinks left there by earlier runs are
removed first (symlinks are unlinked, never followed; subdirectories are left
alone). Each extracted file is re-read and checked against its payload. The
files are then loaded in the order listed in the package metadata, before the
game. The metadata has no dependency graph, so the launcher does not reorder or
resolve transitive dependencies. A failed load stops the launch before the game
is loaded. The launcher does **not** audit ELF `DT_NEEDED` entries. A dependency that is
missing from the package fails at launch with the dynamic linker's message.

This builds:

- `libmyx_package` — `.myxm` parser/validator + builder (C).
- `libmyx_character` — character model, skin editor logic, hats, persistence (C++).
- `libmyx_runtime` — lifecycle, fixed-timestep loop, save storage, crash handler, and the controller-independent typed input system (C++); see [input-system.md](input-system.md).
- `libmyx_physics` — rigidbodies (box/sphere), fixed-timestep solver, rope
  constraints and scene raycasting; see [physics.md](physics.md).
- `libmyx_2d` — [native 2D renderer and game overlay API](renderer-2d.md), independent of mini3.
- `libmyx_renderer` + `libmyxmini3` — mini3 wrapper with the default software
  backend and the optional GLES3 implementation, compiled from the vendored
  mini3 base and its documented local patches (its own CMakeLists/Makefile
  reference example/test files that are intentionally not vendored, so
  Myoxmyox builds the needed sources itself).
- `hello_character` (example game `.so`).
- `host_launcher` — the desktop harness driver (install → launch → play → quit).

### Run the end-to-end demo

```bash
# 1. pack the example game for the host ABI (x86_64)
python3 tools/myxm-pack --game examples/hello_character \
        --out build/hello_character.myxm

# 2. run the host launcher: validate, extract, launch in a supervised child
#    process, drive 120 fixed-timestep frames (2 s at 60 Hz), write a PNG
./build/host_launcher --run build/hello_character.myxm \
        --frames 120 --out build/shot.png

# 3. inspect / verify a package (prints every field + integrity result)
python3 tools/myxm-inspect build/hello_character.myxm
```

`host_launcher --run` validates the package, extracts the host-ABI binary,
`fork()`s a child process, `dlopen`s the game there, runs the game loop
(fixed-timestep update + render) against the active character, and writes a PNG
screenshot from the child. It prints a structured result; exit code 0 on
success, 5 if the game crashed (the harness itself survives — ADR 0003).
`--save-root D` and `--char-dir D` override the default `/tmp/myox_saves` /
`/tmp/myox_chars` locations.

## 3. Android build (configured; run on a machine with the Android SDK/NDK)

```bash
cd platform/android
gradle wrapper --gradle-version 8.9   # one-time (wrapper JAR is not committed)
./gradlew assembleDebug               # builds the launcher app + native core
```

The Android app is a **skeleton**: Gradle + NDK config, a JNI bridge that
reuses `libmyx_package` and `libmyx_runtime`, an optional EGL/GLES3 adapter
with software fallback, and activities that mirror the
host Install → Launch → Play → Quit flow (each game in its own process,
ADR 0003). It is **not compiled in this sandbox** because the Android SDK/NDK
and an emulator are unavailable here; the CI android job compiles it on
GitHub-hosted runners. Importing a `.myxm` uses the same `libmyx_package`
parser as the host.

After building, verify the application classes actually made it into the DEX
(audit finding B1, v0.1.0: the APK built "green" with no
`MainActivity`/`GameActivity`/`MyxNative` inside because the Kotlin plugin
was missing):

```bash
cd platform/android
bash tools/verify-apk-classes.sh   # same assertion the CI android job runs
```

## 4. Audio (V0.1 = silent)

The Game API declares `myx_audio_*` but V0.1 ships a no-op backend (ADR 0004).
To enable real audio, vendor **miniaudio** (single-header) and implement
`runtime/audio/miniaudio_backend.c` selected by `MYX_AUDIO_MINIAUDIO`. This is
documented as the next step, not wired in V0.1.

## 5. CI

`.github/workflows/ci.yml`:

1. **host** job (ubuntu-latest): install `cmake`, build, run `ctest`. Also runs
   `myxm-pack` + `host_launcher` as a full end-to-end check.
2. **android** job: set up JDK + Android SDK/NDK, `./gradlew assembleDebug`,
   then `tools/verify-apk-classes.sh` with `VERIFY_APK_REQUIRE_DEXDUMP=1` —
   requires successful `dexdump` inspection of every DEX and fails CI if the
   APK lacks `MainActivity`, `GameActivity` or `MyxNative` (audit B1 guard).
   The `android-release` workflow runs the same strict assertion before
   publishing an APK. Local runs may omit the flag for a best-effort
   string-table fallback, which is not authoritative because it can also
   match referenced descriptors.

See the Final Report for what ran where.
