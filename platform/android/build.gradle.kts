// SPDX-License-Identifier: GPL-3.0-only
// Top-level Gradle file for the Myoxmyox Android launcher (skeleton).
//
// Audit B1 (v0.1.0): the app module contains only Kotlin sources, so AGP
// alone compiled nothing into the APK. The Kotlin Android plugin pin must
// stay in lockstep with kotlin-bom (app/build.gradle.kts) — one Kotlin
// version across compiler and stdlib artifacts.
plugins {
    id("com.android.application") version "8.5.2" apply false
    id("org.jetbrains.kotlin.android") version "2.1.21" apply false
}
