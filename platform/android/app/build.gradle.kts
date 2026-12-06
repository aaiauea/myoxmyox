// SPDX-License-Identifier: GPL-3.0-only
// Myoxmyox launcher app module (V0.1 skeleton - see platform/android status
// notes in docs/building.md).
import org.jetbrains.kotlin.gradle.dsl.JvmTarget

plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

android {
    namespace = "org.myoxmyox.launcher"
    compileSdk = 34
    ndkVersion = "27.0.12077973"

    defaultConfig {
        applicationId = "org.myoxmyox.launcher"
        minSdk = 24
        targetSdk = 34
        versionCode = 2
        versionName = "0.1.1"
        // The native core is built from the repository root sources; the JNI
        // bridge (app/src/main/jni) reuses the package parser + runtime.
        externalNativeBuild {
            cmake {
                arguments += listOf(
                    "-DANDROID_STL=c++_shared",
                    "-DMYX_ANDROID=ON"
                )
            }
        }
        ndk {
            // A .myxm must carry an arm64-v8a binary to install on devices;
            // x86_64 is kept for emulator smoke testing.
            abiFilters += listOf("arm64-v8a", "x86_64")
        }
    }

    externalNativeBuild {
        cmake {
            path = file("src/main/jni/CMakeLists.txt")
            version = "3.22.1"
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    buildTypes {
        release {
            isMinifyEnabled = false
        }
    }
}

// Audit B1 (v0.1.0): the Kotlin Android plugin was missing, so every source
// file in src/main/java was silently skipped and the APK shipped without
// MainActivity / GameActivity / MyxNative in classes.dex. The plugin above
// fixes the compilation; this block sets the Kotlin JVM target to match the
// Java compileOptions (VERSION_17), which AGP requires to be consistent.
// (android.kotlinOptions is deprecated since Kotlin 2.0; use compilerOptions.)
kotlin {
    compilerOptions {
        jvmTarget.set(JvmTarget.JVM_17)
    }
}

dependencies {
    // Keep Kotlin's split stdlib artifacts aligned - the BOM version MUST
    // match the org.jetbrains.kotlin.android plugin pin in the top-level
    // build.gradle.kts. AppCompat's dependency graph otherwise mixes stdlib
    // 1.8.22 with jdk7/jdk8 1.6.21, which contains duplicate classes at
    // Android packaging time; a BOM aligned with the Kotlin plugin pins every
    // org.jetbrains.kotlin artifact (stdlib, jdk7, jdk8, ...) to one version.
    implementation(platform("org.jetbrains.kotlin:kotlin-bom:2.1.21"))
    implementation("androidx.appcompat:appcompat:1.7.0")
}
