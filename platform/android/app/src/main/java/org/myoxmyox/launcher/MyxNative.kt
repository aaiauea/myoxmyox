// SPDX-License-Identifier: GPL-3.0-only
package org.myoxmyox.launcher

/**
 * JNI bridge to the Myoxmyox native core.
 *
 * The native side (app/src/main/jni) links the SAME sources as the host
 * build: package/ (parser), character/, runtime/ and the mini3 software
 * backend. Validation therefore behaves identically on Android and host.
 */
object MyxNative {
    init {
        System.loadLibrary("myxandroid")
    }

    /** Validate a .myxm; returns "VALID ..." or "REJECTED ..." like the host. */
    external fun validatePackage(path: String): String

    /**
     * Full Install -> Launch -> Play -> Quit run for one game, in-process of
     * this ":game" Android process. Returns a report string (RESULT ok /
     * PACKAGE REJECTED / GAME CRASHED ...). frames = fixed-timestep ticks.
     */
    external fun runGame(
        myxmPath: String,
        libDir: String,
        saveRoot: String,
        charDir: String,
        frames: Int
    ): String
}
