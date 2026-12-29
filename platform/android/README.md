# SPDX-License-Identifier: GPL-3.0-only
# Myoxmyox Android launcher

Gradle + NDK project for the Android launcher. It reuses the repository's
native core (`package/`, `character/`, `runtime/`, `renderer/`, vendored
mini3 software backend and Myoxmyox's optional GLES3 adapter) through the JNI
bridge in `app/src/main/jni`.

## Status — read this first

- **Android SDK/NDK compilation is not verified in this development sandbox**.
  The host C/C++ syntax checks and fake-GL tests do not replace an Android
  Gradle/NDK build or Kotlin compilation; run `./gradlew assembleDebug` on a
  machine with the pinned SDK/NDK.
- **Device execution is not confirmed here** (no emulator/physical device).
  `GameActivity` tries EGL/GLES3 on its continuous render thread and presents
  the fixed offscreen target with nearest-neighbor letterboxing. If context,
  shader, or frame setup fails, it selects the mini3 software backend before
  destroying EGL and presents through a `Bitmap`/`Canvas`. The policy-aware
  input menu and joystick/D-pad forwarding are shared with that fallback.
- Each game runs in its own process (`GameActivity`, `android:process=":game"`)
  and its library is extracted to the app-private code cache before `dlopen`
  (ADR 0001 / ADR 0003). There is no sandbox beyond the Android app sandbox
  and process isolation.
- **Audit B1 fix (v0.1.1):** the app module is Kotlin-only, so the build needs
  the Kotlin Android plugin (`org.jetbrains.kotlin.android`, pinned together
  with `kotlin-bom`). CI additionally asserts that `MainActivity`,
  `GameActivity` and `MyxNative` are really defined in the APK's
  `classes*.dex` (`tools/verify-apk-classes.sh`) — in v0.1.0 a green build
  shipped an APK whose DEX contained no application classes.

## Building (machine with Android SDK + NDK)

The Gradle wrapper JAR is not committed (binary artifact; generate it once):

```bash
cd platform/android
gradle wrapper --gradle-version 8.9   # one-time, needs a local gradle
./gradlew assembleDebug
```

Pinned versions: AGP 8.5.2, Gradle 8.9, Kotlin Android plugin (KGP) 2.1.21 +
`kotlin-bom` 2.1.21 (kept in lockstep), NDK 27.0.12077973, CMake 3.22.1,
`minSdk` 24, `targetSdk` 34, ABIs `arm64-v8a` + `x86_64`, Kotlin/Java
`jvmTarget` 17.

## Verifying the APK contains the application classes

Kotlin-only modules can silently build an APK with no classes if the Kotlin
plugin is missing or misconfigured (audit finding B1, v0.1.0). After a build,
run the same assertion CI runs:

```bash
cd platform/android
bash tools/verify-apk-classes.sh   # asserts MainActivity/GameActivity/MyxNative in classes*.dex
```

It fails (exit 1) unless all three application classes are defined in the
APK's `classes*.dex`. CI and release set `VERIFY_APK_REQUIRE_DEXDUMP=1`,
which requires successful `dexdump` inspection of every DEX file. Without
that flag, local use permits a best-effort string-table fallback; this can
match referenced descriptors too, so it is not authoritative.

## Installing a game

`MainActivity` -> "Install .myxm..." copies the picked package into the
app-private games directory **after** the native validator (the same
`libmyx_package` as the host) accepts it. Rejection reasons are surfaced
directly (corrupt / incompatible API / missing ABI), matching the host
`host_launcher --check` behavior.

## Playing a game

`MainActivity` -> "Play ..." launches `GameActivity` (`:game` process).
`GameActivity` loads the package via the JNI session API, then runs a
continuous ~60 fps loop on a dedicated render thread:

1. `nativeGraphicsInitialize(surface)` tries an EGL/GLES3 context on the render
   thread. The manifest declares ES 3 as optional so ES 2-only devices can still
   install and use the CPU path.
2. `nativeTick(dt)` advances the game and renders into the fixed 320×320
   offscreen target. The GPU path blits it with nearest filtering, centers it
   with black letterbox bars, and calls `eglSwapBuffers`.
3. If GPU initialization or presentation fails, the native bridge selects
   software before EGL teardown. `nativeReadFrame(bitmap)` then copies the RGBA8
   framebuffer into a reused `Bitmap`, which `GameActivity` scales to fit with
   aspect-preserving letterboxing.

The Menu button lists methods exposed by the engine's input policy, distinguishes
an empty method list from no selection, and offers joystick sensitivity. A
floating joystick is available when selected; the D-pad buttons appear only
while the D-pad method is selected. UI touch/menu/lifecycle callbacks enqueue
ordered commands; the render thread alone calls native input/menu JNI methods
while the session is active. D-pad and joystick press/release samples are
queued individually (not reduced to a latest-state snapshot), so short taps are
not lost between frames. Native shutdown follows a render-thread join (or occurs
before rendering starts), handing exclusive session ownership to teardown. Legacy `nativeSetMove` and discrete
`nativeSetAction` remain available for compatibility.
Lifecycle events map to the game: `onPause`/`onResume` call the game's
`on_pause`/`on_resume` callbacks, and `onDestroy` shuts the session down
cleanly (`on_shutdown`, runtime destroy, dlclose).

## Layout

```
settings.gradle.kts        project settings
build.gradle.kts           AGP + Kotlin Android plugin pins
app/build.gradle.kts       app module (NDK + CMake + Kotlin config)
app/src/main/AndroidManifest.xml   activities; :game process split
app/src/main/java/...      MainActivity, GameActivity, MyxNative (JNI bridge)
app/src/main/jni/          myxandroid.cpp, android_gles.*, CMakeLists.txt
                           (JNI session and EGL/GLES3 adapter)
tools/verify-apk-classes.sh  CI assertion: application classes in APK DEX
```
