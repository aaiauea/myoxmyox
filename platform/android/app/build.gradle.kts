// SPDX-License-Identifier: GPL-3.0-only
// Myoxmyox launcher app module (V0.1 skeleton - see platform/android status
// notes in docs/building.md).
plugins {
    id("com.android.application")
}

android {
    namespace = "org.myoxmyox.launcher"
    compileSdk = 34
    ndkVersion = "27.0.12077973"

    defaultConfig {
        applicationId = "org.myoxmyox.launcher"
        minSdk = 24
        targetSdk = 34
        versionCode = 1
        versionName = "0.1.0"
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

dependencies {
    // Keep Kotlin's split stdlib artifacts aligned. AppCompat's dependency
    // graph otherwise mixes stdlib 1.8.22 with jdk7/jdk8 1.6.21, which
    // contains duplicate classes at Android packaging time.
    implementation(platform("org.jetbrains.kotlin:kotlin-bom:1.8.22"))
    implementation("androidx.appcompat:appcompat:1.7.0")
}
