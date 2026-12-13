package org.myoxmyox.launcher

import android.app.Activity
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Rect
import android.os.Bundle
import android.view.MotionEvent
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.widget.TextView
import java.io.File
import java.util.concurrent.atomic.AtomicBoolean
import kotlin.math.abs
import kotlin.math.max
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
    private var renderThread: Thread? = null

    private val running = AtomicBoolean(false)
    private val surfaceReady = AtomicBoolean(false)
    private val gamePaused = AtomicBoolean(false)
    private val destroyed = AtomicBoolean(false)

    @Volatile private var gameLoaded = false
    @Volatile private var activityPausedByLifecycle = false

    // Floating-joystick state (read by render thread, written by UI thread).
    @Volatile private var moveFwd = 0f
    @Volatile private var moveStrafe = 0f
    private var joystickPointerId = -1
    private var joystickAnchorX = 0f
    private var joystickAnchorY = 0f

    private val surfaceLock = Object()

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
        setContentView(surfaceView)

        // Load the game off the UI thread; start rendering once both the
        // surface and the game are ready.
        Thread({
            val err = loadGame(gamePath)
            if (err != null) {
                runOnUiThread { if (!destroyed.get()) showError(err) }
            } else {
                var shouldStart = false
                synchronized(surfaceLock) {
                    if (destroyed.get()) {
                        try {
                            MyxNative.nativeShutdown()
                        } catch (_: Throwable) {
                        }
                    } else {
                        gameLoaded = true
                        shouldStart = true
                        surfaceLock.notifyAll()
                    }
                }
                if (shouldStart) maybeStartRenderThread()
            }
        }, "myx-loader").start()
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
            if (result.startsWith("OK")) null else result
        } catch (e: UnsatisfiedLinkError) {
            "Native core failed to load: ${e.message}"
        } catch (e: Throwable) {
            "Game failed: ${e.message}"
        }
    }

    // ---------------- SurfaceHolder.Callback ----------------

    override fun surfaceCreated(holder: SurfaceHolder) {
        surfaceReady.set(true)
        maybeStartRenderThread()
    }

    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
        // Nothing to do: the software framebuffer is a fixed size and is scaled
        // to fit the surface while preserving aspect ratio.
    }

    override fun surfaceDestroyed(holder: SurfaceHolder) {
        surfaceReady.set(false)
        stopRenderThread()
    }

    // ---------------- Lifecycle ----------------

    override fun onResume() {
        super.onResume()
        if (gameLoaded && activityPausedByLifecycle) {
            MyxNative.nativeResumeGame()
            gamePaused.set(false)
            activityPausedByLifecycle = false
        }
    }

    override fun onPause() {
        if (gameLoaded && !activityPausedByLifecycle) {
            activityPausedByLifecycle = true
            gamePaused.set(true)
            MyxNative.nativePauseGame()
        }
        super.onPause()
    }

    override fun onDestroy() {
        destroyed.set(true)
        stopRenderThread()
        if (gameLoaded) {
            try {
                MyxNative.nativeShutdown()
            } catch (_: Throwable) {
                // Best-effort; process isolation limits blast radius.
            }
            gameLoaded = false
        }
        super.onDestroy()
    }

    // ---------------- Render loop ----------------

    private fun maybeStartRenderThread() {
        synchronized(surfaceLock) {
            if (gameLoaded && surfaceReady.get() && renderThread == null && !isFinishing) {
                running.set(true)
                val t = Thread({ renderLoop() }, "myx-render")
                renderThread = t
                t.start()
            }
        }
    }

    private fun stopRenderThread() {
        running.set(false)
        val t: Thread?
        synchronized(surfaceLock) {
            t = renderThread
            renderThread = null
        }
        if (t != null) {
            t.interrupt()
            try {
                t.join(2000)
            } catch (_: InterruptedException) {
                Thread.currentThread().interrupt()
            }
        }
    }

    private fun renderLoop() {
        val w = MyxNative.nativeGetWidth()
        val h = MyxNative.nativeGetHeight()
        if (w <= 0 || h <= 0) return

        val bitmap = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888)
        val dstRect = Rect()
        val clearPaint = Paint().apply { color = Color.BLACK; style = Paint.Style.FILL }
        val framePaint = Paint().apply {
            isFilterBitmap = false // nearest-neighbor keeps the blocky look crisp
            isAntiAlias = false
        }

        val targetFrameNanos = 16_666_667L // ~60 fps
        var lastNanos = System.nanoTime()
        var wasPaused = false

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

            // Forward the current joystick state, then tick + render.
            MyxNative.nativeSetMove(moveFwd, moveStrafe)
            MyxNative.nativeTick(dtSec)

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

    private fun handleTouch(event: MotionEvent): Boolean {
        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                joystickPointerId = event.getPointerId(0)
                joystickAnchorX = event.x
                joystickAnchorY = event.y
                moveFwd = 0f
                moveStrafe = 0f
            }

            MotionEvent.ACTION_POINTER_DOWN -> {
                // Only the primary joystick finger is tracked.
            }

            MotionEvent.ACTION_MOVE -> {
                val idx = event.findPointerIndex(joystickPointerId)
                if (idx >= 0) {
                    val dx = event.getX(idx) - joystickAnchorX
                    val dy = event.getY(idx) - joystickAnchorY
                    val radius = max(surfaceView.width, surfaceView.height) / 6f
                    val dead = radius * 0.12f
                    val ndx = if (abs(dx) < dead) 0f else dx
                    val ndy = if (abs(dy) < dead) 0f else dy
                    moveStrafe = (ndx / radius).coerceIn(-1f, 1f)
                    // Screen-up (negative dy) maps to forward (+fwd).
                    moveFwd = (-ndy / radius).coerceIn(-1f, 1f)
                }
            }

            MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> {
                joystickPointerId = -1
                moveFwd = 0f
                moveStrafe = 0f
            }

            MotionEvent.ACTION_POINTER_UP -> {
                val ptrIdx = event.actionIndex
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
