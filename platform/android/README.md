# SPDX-License-Identifier: GPL-3.0-only
# Myoxmyox Android launcher (V0.1 skeleton)

Gradle + NDK project for the Android launcher. It reuses the repository's
native core (`package/`, `character/`, `runtime/`, `renderer/`, vendored
mini3 software backend) through the JNI bridge in `app/src/main/jni`.

## Status — read this first

- **Not compiled in the development sandbox** (no Android SDK/NDK there).
  The CI `android` job compiles it on GitHub-hosted runners.
- **Not run on an emulator or physical device.** Rendering uses the mini3
  software (CPU) backend — correct but slow (ADR 0005). A GLES backend is the
  recommended next milestone.
- Each game runs in its own process (`GameActivity`, `android:process=":game"`)
  and its library is extracted to the app-private code cache before `dlopen`
  (ADR 0001 / ADR 0003). There is no sandbox beyond the Android app sandbox
  and process isolation.

## Building (machine with Android SDK + NDK)

The Gradle wrapper JAR is not committed (binary artifact; generate it once):

```bash
cd platform/android
gradle wrapper --gradle-version 8.9   # one-time, needs a local gradle
./gradlew assembleDebug
```

Pinned versions: AGP 8.5.2, Gradle 8.9, NDK 27.0.12077973, CMake 3.22.1,
`minSdk` 24, `targetSdk` 34, ABIs `arm64-v8a` + `x86_64`.

## Installing a game

`MainActivity` -> "Install .myxm..." copies the picked package into the
app-private games directory **after** the native validator (the same
`libmyx_package` as the host) accepts it. Rejection reasons are surfaced
directly (corrupt / incompatible API / missing ABI), matching the host
`host_launcher --check` behavior.

## Layout

```
settings.gradle.kts        project settings
build.gradle.kts           AGP plugin pin
app/build.gradle.kts       app module (NDK + CMake config)
app/src/main/AndroidManifest.xml   activities; :game process split
app/src/main/java/...      MainActivity, GameActivity, MyxNative (JNI bridge)
app/src/main/jni/          myxandroid.cpp + CMakeLists.txt (native core)
```
