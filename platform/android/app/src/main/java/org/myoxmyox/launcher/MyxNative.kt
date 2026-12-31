// SPDX-License-Identifier: GPL-3.0-only
package org.myoxmyox.launcher

import android.graphics.Bitmap

/**
 * JNI bridge to the Myoxmyox native core.
 *
 * The native side (app/src/main/jni) links the SAME sources as the host
 * build: package/ (parser), character/, runtime/ and the mini3 software
 * backend. Validation therefore behaves identically on Android and host.
 *
 * The game runs as a session: load -> (tick + readFrame)* -> shutdown. The
 * caller owns the frame pacing (GameActivity runs a continuous render loop on
 * a background thread). Runtime input JNI calls are thread-confined to that
 * render loop after load; the UI posts commands instead of calling input JNI
 * directly. Shutdown follows a render-thread join, or occurs before the loop
 * starts.
 */
object MyxNative {
    init {
        System.loadLibrary("myxandroid")
    }

    /** Validate a .myxm; returns "VALID ..." or "REJECTED ..." like the host. */
    external fun validatePackage(path: String): String

    /**
     * Load and initialize a game package. Extracts the host-ABI library,
     * creates the runtime, loads the active character, and calls on_init.
     * Returns "OK <w>x<h>" on success or "ERROR: ..." on failure.
     */
    external fun nativeLoadGame(
        myxmPath: String,
        libDir: String,
        saveRoot: String,
        charDir: String
    ): String

    /**
     * Run one frame: on_update(dtSeconds) + on_render() + present(). GPU
     * presentation may return zero visible pixels; CPU fallback returns the
     * software visible-pixel count. Negative means error or pause. A GPU
     * failure switches to software before EGL is destroyed.
     */
    external fun nativeTick(dtSeconds: Double): Int

    /** Try a GLES3/EGL surface on the calling render thread. Returns false and
     * leaves the software renderer active when GPU setup is unavailable. */
    external fun nativeGraphicsInitialize(surface: android.view.Surface): Boolean

    /** Switch to software before destroying EGL. Called by the render thread
     * during teardown or after a GPU frame failure. */
    external fun nativeGraphicsShutdown()

    /** Queue a surface size/density change (physical pixels + display density).
     *  Applied on the render thread at the next nativeTick. */
    external fun nativeSurfaceChanged(width: Int, height: Int, density: Float)

    /** Map a touch position in surface pixels to logical UI units [x, y]. */
    external fun nativePointerToLogical(x: Float, y: Float): FloatArray

    /** Map a touch position in surface pixels to NDC [x, y] ([-1,1], y up). */
    external fun nativePointerToNdc(x: Float, y: Float): FloatArray

    /** True only while the direct EGL/GLES presentation path is active. */
    external fun nativeUsesGpu(): Boolean

    /**
     * Copy the current RGBA8 framebuffer into [bitmap], which must be
     * ARGB_8888 and match the runtime dimensions. Used by the CPU presentation
     * path (including after a GPU failure). Returns true on success.
     */
    external fun nativeReadFrame(bitmap: Bitmap): Boolean

    external fun nativeGetWidth(): Int
    external fun nativeGetHeight(): Int

    /**
     * Stateful runtime/input/menu JNI calls below are render-thread-only after
     * nativeLoadGame. GameActivity UI callbacks must enqueue commands instead.
     */
    /** Forward movement input to the Game API (fwd/strafe each in [-1, 1]). */
    external fun nativeSetMove(fwd: Float, strafe: Float)

    /** Forward a discrete action to the Game API (and dispatch on_input). */
    external fun nativeSetAction(action: Int, down: Boolean)

    /** In-game input menu data from the engine policy and registered methods. */
    external fun nativeInputMenuStatus(): String
    /** Entries are encoded as id\\tname\\tselected\\tselectionGroup, one method per entry. */
    external fun nativeInputMenuMethods(): Array<String>
    external fun nativeSelectInputMethod(id: String, selected: Boolean): Boolean
    external fun nativeInputMethodSelected(id: String): Boolean
    external fun nativeSetDpad(mask: Int)
    external fun nativeConfigureJoystickSensitivity(sensitivity: Float): Boolean
    external fun nativeGetJoystickSensitivity(): Float

    /** Pause the running game (calls on_pause, halts ticking). */
    external fun nativePauseGame()

    /** Resume a paused game (calls on_resume). */
    external fun nativeResumeGame()

    /** Clean shutdown: on_shutdown, destroy runtime, unload game library. */
    external fun nativeShutdown()
}
