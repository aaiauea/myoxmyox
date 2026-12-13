// SPDX-License-Identifier: GPL-3.0-only
package org.myoxmyox.launcher

import android.app.Activity
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Rect
import android.os.Bundle
import android.view.MotionEvent
import android.view.View
import android.widget.FrameLayout
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.widget.TextView
import java.io.File
import java.util.concurrent.atomic.AtomicBoolean
import kotlin.math.abs
import kotlin.math.min

/**
 * Game host activity - runs in its OWN PROCESS (android:process=":game", ADR
 * 0003) so a crash in untrusted game code cannot take the launcher down.
 *
 * The game is rendered by the mini3 software backend (CPU) into an in-memory
 * RGBA framebuffer. Each frame the framebuffer is copied into a Bitmap and
 * drawn to a SurfaceView, so no Vulkan/GLES is required. A continuous render
 * thread drives the fixed-cadence game loop and forwards touch input as a
 * virtual joystick (drag to move: up=forward, left/right=strafe).
 */
class GameActivity : Activity(), SurfaceHolder.Callback {

    private lateinit var surfaceView: SurfaceView
    private lateinit var controlsOverlay: View
    private var renderThread: Thread? = null

    private val running = AtomicBoolean(false)
    private val surfaceReady = AtomicBoolean(false)
    private val gamePaused = AtomicBoolean(false)
    private val destroyed = AtomicBoolean(false)

    // Lifecycle/render coordination.
    // lifecycleLock guards activityPaused/nativePauseApplied/gameLoaded and the
    // decision to call nativePauseGame/nativeResumeGame/nativeShutdown so pause
    // transitions are applied exactly once and loading cannot race with the
    // Activity lifecycle. The render thread never takes this lock.
    private val lifecycleLock = Object()
    private val surfaceLock = Object()
    @Volatile private var gameLoaded = false
    private var activityPaused = false
    private var nativePauseApplied = false

    // Floating-joystick state (read by render thread, written by UI thread).
    @Volatile private var moveFwd = 0f
    @Volatile private var moveStrafe = 0f
    private data class TouchControl(val action: Int, val x: Float, val y: Float,
                                   val size: Float, val visible: Boolean, val label: String)
    @Volatile private var touchControls: List<TouchControl> = emptyList()
    private var joystickPointerId = -1
    private var joystickAnchorX = 0f
    private var joystickAnchorY = 0f
    private val actionPointers = mutableMapOf<Int, Int>()

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        val gamePath = intent.getStringExtra("game")
        if (gamePath == null) {
            showError("No game given.")
            return
        }

        surfaceView = SurfaceView(this)
        surfaceView.holder.addCallback(this)
        surfaceView.setOnTouchListener { _, event -> handleTouch(event) }
        controlsOverlay = object : View(this) {
            private val fill = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = 0x88FFFFFF.toInt(); style = Paint.Style.FILL }
            private val edge = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = 0xCCFFFFFF.toInt(); style = Paint.Style.STROKE; strokeWidth = 3f }
            override fun onDraw(canvas: Canvas) {
                super.onDraw(canvas)
                val shortSide = min(width, height).toFloat()
                for (control in touchControls) {
                    if (!control.visible) continue
                    val radius = shortSide * control.size
                    val x = width * control.x
                    val y = height * control.y
                    canvas.drawCircle(x, y, radius, fill)
                    canvas.drawCircle(x, y, radius, edge)
                    if (control.action == 0) {
                        canvas.drawCircle(x + moveStrafe * radius * .55f, y - moveFwd * radius * .55f,
                            radius * .36f, edge)
                    } else {
                        fill.color = Color.WHITE; fill.textSize = radius * .25f
                        canvas.drawText(control.label, x - radius * .45f, y + radius * .08f, fill)
                        fill.color = 0x88FFFFFF.toInt()
                    }
                }
            }
        }
        controlsOverlay.visibility = View.GONE
        val root = FrameLayout(this)
        root.addView(surfaceView, FrameLayout.LayoutParams(-1, -1))
        root.addView(controlsOverlay, FrameLayout.LayoutParams(-1, -1))
        setContentView(root)

        // Load the game off the UI thread; start rendering once both the
        // surface and the game are ready. If the Activity is already paused or
        // destroyed when loading completes, synchronize native state before any
        // render tick can run.
        Thread({
            val err = loadGame(gamePath)
            if (err != null) {
                runOnUiThread { if (!destroyed.get()) showError(err) }
            } else {
                var shouldStart = false
                synchronized(lifecycleLock) {
                    if (destroyed.get()) {
                        shutdownNativeLocked()
                    } else {
                        gameLoaded = true
                        if (activityPaused && !nativePauseApplied) {
                            applyNativePauseLocked()
                        }
                        shouldStart = !destroyed.get()
                    }
                }
                if (shouldStart) maybeStartRenderThread()
            }
        }, "myx-loader").start()
    }

    private fun refreshTouchControls() {
        val specs = MyxNative.nativeTouchControls()
        val labels = MyxNative.nativeTouchControlLabels()
        touchControls = (0 until specs.size / 5).map { i ->
            val o = i * 5
            TouchControl(specs[o].toInt(), specs[o + 1], specs[o + 2], specs[o + 3],
                specs[o + 4] != 0f, labels.getOrElse(i) { "ACTION" })
        }
    }

    private fun showError(msg: String) {
        val tv = TextView(this).apply {
            text = msg
            setPadding(32, 32, 32, 32)
            setTextColor(Color.WHITE)
            setBackgroundColor(Color.BLACK)
        }
        setContentView(tv)
    }

    /**
     * Validate, extract, dlopen and initialize the game. Returns null on
     * success or a human-readable error string on failure.
     */
    private fun loadGame(gamePath: String): String? {
        val libDir = File(codeCacheDir, "games").apply { mkdirs() }
        val saveRoot = File(getExternalFilesDir(null), "saves").apply { mkdirs() }
        val charDir = File(getExternalFilesDir(null), "characters").apply { mkdirs() }
        return try {
            val result = MyxNative.nativeLoadGame(
                gamePath,
                libDir.absolutePath,
                saveRoot.absolutePath,
                charDir.absolutePath
            )
            if (result.startsWith("OK")) {
                refreshTouchControls()
                runOnUiThread { controlsOverlay.visibility = View.VISIBLE }
                null
            } else result
        } catch (e: UnsatisfiedLinkError) {
            "Native core failed to load: ${e.message}"
        } catch (e: Throwable) {
            "Game failed: ${e.message}"
        }
    }

    // ---------------- SurfaceHolder.Callback ----------------

    override fun surfaceCreated(holder: SurfaceHolder) {
        if (gameLoaded) MyxNative.nativeSetSurface(holder.surface)
        surfaceReady.set(true)
        maybeStartRenderThread()
    }

    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
        if (width > 0 && height > 0 && gameLoaded) {
            stopRenderThread()
            MyxNative.nativeResize(width, height)
            if (holder.surface.isValid) MyxNative.nativeSetSurface(holder.surface)
            maybeStartRenderThread()
        }
    }

    override fun surfaceDestroyed(holder: SurfaceHolder) {
        surfaceReady.set(false)
        stopRenderThread()
        if (gameLoaded) MyxNative.nativeSetSurface(null)
    }

    // ---------------- Lifecycle ----------------

    override fun onResume() {
        super.onResume()
        synchronized(lifecycleLock) {
            activityPaused = false
            if (gameLoaded && nativePauseApplied) {
                applyNativeResumeLocked()
            }
        }
    }

    override fun onPause() {
        synchronized(lifecycleLock) {
            activityPaused = true
            if (gameLoaded && !nativePauseApplied) {
                applyNativePauseLocked()
            }
        }
        super.onPause()
    }

    override fun onDestroy() {
        destroyed.set(true)
        // Stop the render thread before native shutdown so no tick/readFrame can
        // race with teardown.
        stopRenderThread()
        synchronized(lifecycleLock) {
            if (gameLoaded) {
                shutdownNativeLocked()
            }
        }
        super.onDestroy()
    }

    // Caller must hold lifecycleLock.
    private fun applyNativePauseLocked() {
        if (nativePauseApplied) return
        nativePauseApplied = true
        gamePaused.set(true)
        try {
            MyxNative.nativePauseGame()
        } catch (_: Throwable) {
            // Native pause is best-effort; the render thread is already paused.
        }
    }

    // Caller must hold lifecycleLock.
    private fun applyNativeResumeLocked() {
        if (!nativePauseApplied) return
        try {
            MyxNative.nativeResumeGame()
        } catch (_: Throwable) {
            // Best-effort: still clear local pause so UI/render state stays coherent.
        } finally {
            nativePauseApplied = false
            gamePaused.set(false)
        }
    }

    // Caller must hold lifecycleLock.
    private fun shutdownNativeLocked() {
        try {
            MyxNative.nativeShutdown()
        } catch (_: Throwable) {
            // Best-effort; process isolation limits blast radius.
        } finally {
            gameLoaded = false
            nativePauseApplied = false
            gamePaused.set(false)
        }
    }

    // ---------------- Render loop ----------------

    private fun maybeStartRenderThread() {
        synchronized(surfaceLock) {
            val existing = renderThread
            if (existing != null && !existing.isAlive) {
                // Defensive cleanup if a previous thread died unexpectedly.
                renderThread = null
            }
            if (gameLoaded && surfaceReady.get() && renderThread == null && !destroyed.get() && !isFinishing) {
                if (surfaceView.holder.surface.isValid) {
                    MyxNative.nativeSetSurface(surfaceView.holder.surface)
                }
                if (surfaceView.width > 0 && surfaceView.height > 0) {
                    MyxNative.nativeResize(surfaceView.width, surfaceView.height)
                }
                running.set(true)
                val t = Thread({
                    try {
                        renderLoop()
                    } catch (_: InterruptedException) {
                        // Thread interrupted during shutdown; exit cleanly.
                    } catch (_: Throwable) {
                        // A runtime/render failure should not leave a stale thread state.
                    }
                }, "myx-render")
                renderThread = t
                t.start()
            }
        }
    }

    private fun stopRenderThread() {
        running.set(false)
        val t = synchronized(surfaceLock) { renderThread } ?: return
        t.interrupt()
        var interrupted = false
        while (true) {
            try {
                t.join()
                break
            } catch (_: InterruptedException) {
                // Keep waiting for the render thread to exit so a replacement
                // cannot overlap with an active tick/readFrame.
                interrupted = true
            }
        }
        if (interrupted) {
            Thread.currentThread().interrupt()
        }
        synchronized(surfaceLock) {
            if (renderThread === t) {
                renderThread = null
            }
        }
    }

    private fun renderLoop() {
        val w = MyxNative.nativeGetWidth()
        val h = MyxNative.nativeGetHeight()
        if (w <= 0 || h <= 0) return

        var bitmap = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888)
        val dstRect = Rect()
        val clearPaint = Paint().apply { color = Color.BLACK; style = Paint.Style.FILL }
        val framePaint = Paint().apply {
            isFilterBitmap = false // nearest-neighbor keeps the blocky look crisp
            isAntiAlias = false
        }

        val targetFrameNanos = 16_666_667L // ~60 fps
        var lastNanos = System.nanoTime()
        var wasPaused = false
        var touchConfigPoll = 0

        while (running.get()) {
            if (!surfaceReady.get()) {
                try {
                    Thread.sleep(50)
                } catch (_: InterruptedException) {
                    break
                }
                lastNanos = System.nanoTime()
                continue
            }

            if (gamePaused.get()) {
                wasPaused = true
                // Do not tick while paused, but keep the last frame visible.
                try {
                    Thread.sleep(50)
                } catch (_: InterruptedException) {
                    break
                }
                continue
            }
            if (wasPaused) {
                // Avoid a large dt spike after resume.
                lastNanos = System.nanoTime()
                wasPaused = false
            }

            val frameStart = System.nanoTime()
            val dtNanos = frameStart - lastNanos
            lastNanos = frameStart
            // Clamp dt to avoid huge simulation jumps after stalls.
            val dtSec = min(dtNanos, 100_000_000L).toDouble() / 1_000_000_000.0

            val targetW = MyxNative.nativeGetWidth()
            val targetH = MyxNative.nativeGetHeight()
            if (targetW > 0 && targetH > 0 && (bitmap.width != targetW || bitmap.height != targetH)) {
                bitmap.recycle()
                bitmap = Bitmap.createBitmap(targetW, targetH, Bitmap.Config.ARGB_8888)
            }

            // Forward the current joystick state, then tick + render.
            MyxNative.nativeSetMove(moveFwd, moveStrafe)
            MyxNative.nativeTick(dtSec)
            if (++touchConfigPoll >= 30) {
                touchConfigPoll = 0
                refreshTouchControls()
            }
            controlsOverlay.postInvalidate()
            if (MyxNative.nativeHardwareActive()) {
                val frameEnd = System.nanoTime()
                val sleepNanos = targetFrameNanos - (frameEnd - frameStart)
                if (sleepNanos > 0) Thread.sleep(sleepNanos / 1_000_000L, (sleepNanos % 1_000_000L).toInt())
                continue
            }

            if (!MyxNative.nativeReadFrame(bitmap)) {
                // Session may be gone (shutdown) or a transient read failure.
                try {
                    Thread.sleep(16)
                } catch (_: InterruptedException) {
                    break
                }
                continue
            }

            val holder = surfaceView.holder
            var canvas: Canvas? = null
            try {
                canvas = holder.lockCanvas()
                if (canvas != null) {
                    drawFrame(canvas, bitmap, w, h, dstRect, clearPaint, framePaint)
                }
            } catch (_: IllegalArgumentException) {
                // Surface was abandoned between checks.
            } finally {
                if (canvas != null) {
                    try {
                        holder.unlockCanvasAndPost(canvas)
                    } catch (_: Exception) {
                        // Surface may have been destroyed.
                    }
                }
            }

            val frameEnd = System.nanoTime()
            val sleepNanos = targetFrameNanos - (frameEnd - frameStart)
            if (sleepNanos > 0) {
                try {
                    Thread.sleep(sleepNanos / 1_000_000L, (sleepNanos % 1_000_000L).toInt())
                } catch (_: InterruptedException) {
                    break
                }
            }
        }
    }

    private fun drawFrame(
        canvas: Canvas,
        bitmap: Bitmap,
        srcW: Int,
        srcH: Int,
        dstRect: Rect,
        clearPaint: Paint,
        framePaint: Paint
    ) {
        val cw = canvas.width
        val ch = canvas.height
        val scale = min(cw.toFloat() / srcW.toFloat(), ch.toFloat() / srcH.toFloat())
        val dw = (srcW * scale).toInt()
        val dh = (srcH * scale).toInt()
        val dx = (cw - dw) / 2
        val dy = (ch - dh) / 2
        dstRect.set(dx, dy, dx + dw, dy + dh)

        canvas.drawColor(Color.BLACK)
        canvas.drawBitmap(bitmap, null, dstRect, framePaint)
        // Letterbox bars are already black from drawColor; draw explicit clear
        // for safety on some devices' partial-canvas implementations.
        if (dx > 0) {
            canvas.drawRect(0f, 0f, dx.toFloat(), ch.toFloat(), clearPaint)
            canvas.drawRect((dx + dw).toFloat(), 0f, cw.toFloat(), ch.toFloat(), clearPaint)
        } else if (dy > 0) {
            canvas.drawRect(0f, 0f, cw.toFloat(), dy.toFloat(), clearPaint)
            canvas.drawRect(0f, (dy + dh).toFloat(), cw.toFloat(), ch.toFloat(), clearPaint)
        }
    }

    // ---------------- Touch input -> virtual joystick ----------------

    private fun beginPointer(event: MotionEvent, index: Int) {
        val id = event.getPointerId(index)
        val x = event.getX(index)
        val y = event.getY(index)
        val shortSide = min(surfaceView.width, surfaceView.height).toFloat()
        for (control in touchControls.asReversed()) {
            if (!control.visible || control.action == 0) continue
            val cx = surfaceView.width * control.x
            val cy = surfaceView.height * control.y
            val radius = shortSide * control.size
            if (kotlin.math.hypot((x - cx).toDouble(), (y - cy).toDouble()) <= radius * 1.2) {
                actionPointers[id] = control.action
                if (actionPointers.values.count { it == control.action } == 1)
                    MyxNative.nativeSetAction(control.action, true)
                return
            }
        }
        if (joystickPointerId < 0) {
            val stick = touchControls.firstOrNull { it.visible && it.action == 0 }
            if (stick != null) {
                val cx = surfaceView.width * stick.x
                val cy = surfaceView.height * stick.y
                val radius = shortSide * stick.size * 1.35f
                if (kotlin.math.hypot((x - cx).toDouble(), (y - cy).toDouble()) <= radius) {
                    joystickPointerId = id
                    joystickAnchorX = cx
                    joystickAnchorY = cy
                    moveFwd = 0f
                    moveStrafe = 0f
                }
            }
        }
    }

    private fun endPointer(event: MotionEvent, index: Int) {
        val id = event.getPointerId(index)
        actionPointers.remove(id)?.let { action ->
            if (actionPointers.values.none { it == action }) MyxNative.nativeSetAction(action, false)
        }
        if (joystickPointerId == id) {
            joystickPointerId = -1
            moveFwd = 0f
            moveStrafe = 0f
        }
    }

    private fun handleTouch(event: MotionEvent): Boolean {
        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN -> beginPointer(event, 0)

            MotionEvent.ACTION_POINTER_DOWN -> beginPointer(event, event.actionIndex)

            MotionEvent.ACTION_MOVE -> {
                val idx = event.findPointerIndex(joystickPointerId)
                if (idx >= 0) {
                    val dx = event.getX(idx) - joystickAnchorX
                    val dy = event.getY(idx) - joystickAnchorY
                    val stick = touchControls.firstOrNull { it.visible && it.action == 0 }
                    val radius = stick?.size?.times(min(surfaceView.width, surfaceView.height)) ?: 0f
                    val dead = radius * 0.12f
                    val ndx = if (abs(dx) < dead) 0f else dx
                    val ndy = if (abs(dy) < dead) 0f else dy
                    moveStrafe = (ndx / radius).coerceIn(-1f, 1f)
                    // Screen-up (negative dy) maps to forward (+fwd).
                    moveFwd = (-ndy / radius).coerceIn(-1f, 1f)
                }
            }

            MotionEvent.ACTION_UP -> endPointer(event, 0)
            MotionEvent.ACTION_CANCEL -> {
                actionPointers.values.toSet().forEach { MyxNative.nativeSetAction(it, false) }
                actionPointers.clear()
                joystickPointerId = -1
                moveFwd = 0f
                moveStrafe = 0f
            }

            MotionEvent.ACTION_POINTER_UP -> {
                val ptrIdx = event.actionIndex
                if (ptrIdx >= 0 && ptrIdx < event.pointerCount) {
                    actionPointers.remove(event.getPointerId(ptrIdx))?.let { MyxNative.nativeSetAction(it, false) }
                }
                if (ptrIdx >= 0 && ptrIdx < event.pointerCount &&
                    event.getPointerId(ptrIdx) == joystickPointerId
                ) {
                    // Promote another pointer to the joystick if present.
                    val newIdx = if (ptrIdx == 0) 1 else 0
                    if (newIdx < event.pointerCount) {
                        joystickPointerId = event.getPointerId(newIdx)
                        joystickAnchorX = event.getX(newIdx)
                        joystickAnchorY = event.getY(newIdx)
                        moveFwd = 0f
                        moveStrafe = 0f
                    } else {
                        joystickPointerId = -1
                        moveFwd = 0f
                        moveStrafe = 0f
                    }
                }
            }
        }
        return true
    }
}
