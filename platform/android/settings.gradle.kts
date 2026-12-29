// SPDX-License-Identifier: GPL-3.0-only
// Myoxmyox Android launcher (V0.1 skeleton).
//
// Status: this Gradle/NDK project mirrors the host Install -> Launch -> Play
// -> Quit flow with the same native core (libmyx_package, libmyx_runtime,
// mini3 software backend plus the optional GLES3 adapter). It has NOT been compiled or run in the development
// sandbox (no Android SDK/NDK available there); it is compiled by the CI
// android job. See docs/building.md for the exact verification status.
pluginManagement {
    repositories {
        gradlePluginPortal()
        google()
        mavenCentral()
    }
}
dependencyResolutionManagement {
    repositories {
        google()
        mavenCentral()
    }
}
rootProject.name = "Myoxmyox"
include(":app")
