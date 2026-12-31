// SPDX-License-Identifier: GPL-3.0-only
package org.myoxmyox.launcher

import android.app.Activity
import android.app.AlertDialog
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Rect
import android.os.Bundle
import android.view.Gravity
import android.view.MotionEvent
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.widget.TextView
import android.widget.Button
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.SeekBar
import java.io.File
import java.util.concurrent.ConcurrentLinkedQueue
import java.util.concurrent.atomic.AtomicBoolean
import kotlin.math.abs
import kotlin.math.max
import kotlin.math.min

/**
 * Game host activity - runs in its OWN PROCESS (android:process=":game", ADR
 * 0003) so a crash in untrusted game code cannot take the launcher down.
 *
 * The game normally uses the optional GLES3 backend: Mini3 renders into a
 * fixed 320x320 offscreen target, which is nearest-neighbor letterboxed and
 * swapped directly to the EGL surface. If GLES initialization or rendering
 * fails, the render thread switches to the portable CPU framebuffer before
 * destroying EGL and presents through a Bitmap/Canvas instead. A continuous
 * render thread drives the fixed-cadence game loop and forwards touch input
 * through the engine's virtual joystick or D-pad methods. The in-game Menu
 * exposes only methods allowed by the current input configuration policy.
 */
class GameActivity : Activity(), SurfaceHolder.Callback {

    private data class InputMethodOption(val id: String, val name: String, val selected: Boolean, val group: String)
    private data class InputSnapshot(
        val status: String,
        val methods: List<InputMethodOption>,
        val sensitivity: Float,
        val dpadSelected: Boolean
    )
    private sealed interface InputCommand {
        data class Move(val forward: Float, val strafe: Float) : InputCommand
        data class Dpad(val mask: Int) : InputCommand
        data class Select(val id: String, val selected: Boolean) : InputCommand
        data class ConfigureSensitivity(val value: Float) : InputCommand
        data object Pause : InputCommand
        data object Resume : InputCommand
    }

    private val inputCommands = ConcurrentLinkedQueue<InputCommand>()
    @Volatile private var inputSnapshot = InputSnapshot(
        "Input methods are loading.", emptyList(), 1.0f, false
    )

    private lateinit var surfaceView: SurfaceView
    private lateinit var dpadPanel: LinearLayout
    @Volatile private var dpadMask = 0
    @Volatile private var dpadSelectedForUi = false
    private var renderThread: Thread? = null

    private val running = AtomicBoolean(false)
    private val surfaceReady = AtomicBoolean(false)
    private val gamePaused = AtomicBoolean(false)
    private val destroyed = AtomicBoolean(false)

    // Lifecycle/render coordination.
    // lifecycleLock guards activityPaused/nativePauseApplied/gameLoaded and
    // enqueues pause/resume transitions exactly once. The render thread never
    // takes this lock or waits for the UI thread.
    private val lifecycleLock = Object()
    private val surfaceLock = Object()
    @Volatile private var gameLoaded = false
    private var activityPaused = false
    private var nativePauseApplied = false

    // Motion stays on the UI thread; native input is only touched by draining
    // inputCommands on the render thread.
    private var joystickPointerId = -1
    private var joystickAnchorX = 0f
    private var joystickAnchorY = 0f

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
        val root = FrameLayout(this)
        root.addView(surfaceView, FrameLayout.LayoutParams(
            FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT
        ))
        val menuButton = Button(this).apply {
            text = "Menu"
            setOnClickListener { showInputMenu() }
        }
        root.addView(menuButton, FrameLayout.LayoutParams(
            FrameLayout.LayoutParams.WRAP_CONTENT, FrameLayout.LayoutParams.WRAP_CONTENT,
            Gravity.TOP or Gravity.END
        ).apply { setMargins(12, 24, 12, 0) })
        dpadPanel = makeDpadPanel()
        root.addView(dpadPanel, FrameLayout.LayoutParams(
            FrameLayout.LayoutParams.WRAP_CONTENT, FrameLayout.LayoutParams.WRAP_CONTENT,
            Gravity.BOTTOM or Gravity.END
        ).apply { setMargins(0, 0, 20, 24) })
        setContentView(root)
        refreshInputControls()

        // Load the game off the UI thread; start rendering once both the
        // surface and the game are ready. After load-time initialization, the
        // render thread owns native input state. Lifecycle input work is queued
        // before the first tick if the Activity is already paused.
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
                if (shouldStart) {
                    runOnUiThread { if (!destroyed.get()) refreshInputControls() }
                    maybeStartRenderThread()
                }
            }
        }, "myx-loader").start()
    }

    private fun makeDpadPanel(): LinearLayout {
        val panel = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL; visibility = android.view.View.GONE }
        fun row(): LinearLayout = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER }
        val controls = listOf(
            Triple(0, 1, 1 to "↑"), Triple(1, 0, 4 to "←"),
            Triple(1, 2, 8 to "→"), Triple(2, 1, 2 to "↓")
        )
        for (rowIndex in 0..2) {
            val controlsRow = row()
            for (column in 0..2) {
                val spec = controls.firstOrNull { it.first == rowIndex && it.second == column }
                val cell = LinearLayout.LayoutParams(dp(58), dp(50)).apply { setMargins(dp(2), dp(2), dp(2), dp(2)) }
                if (spec == null) {
                    controlsRow.addView(android.view.View(this), cell)
                } else {
                    val (bit, label) = spec.third
                    val button = Button(this).apply {
                        text = label
                        setOnTouchListener { _, event ->
                            when (event.actionMasked) {
                                MotionEvent.ACTION_DOWN -> { dpadMask = dpadMask or bit; enqueueInput(InputCommand.Dpad(dpadMask)); true }
                                MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> { dpadMask = dpadMask and bit.inv(); enqueueInput(InputCommand.Dpad(dpadMask)); true }
                                else -> true
                            }
                        }
                    }
                    controlsRow.addView(button, cell)
                }
            }
            panel.addView(controlsRow)
        }
        return panel
    }

    private fun dp(value: Int): Int = (value * resources.displayMetrics.density).toInt()

    private fun enqueueInput(command: InputCommand) {
        if (gameLoaded && !destroyed.get()) inputCommands.add(command)
    }

    private fun refreshInputControls(snapshot: InputSnapshot = inputSnapshot) {
        if (!::dpadPanel.isInitialized || !gameLoaded) return
        dpadSelectedForUi = snapshot.dpadSelected
        dpadPanel.visibility = if (dpadSelectedForUi) android.view.View.VISIBLE else android.view.View.GONE
        if (!dpadSelectedForUi && dpadMask != 0) {
            dpadMask = 0
            enqueueInput(InputCommand.Dpad(0))
        }
    }

    private fun showInputMenu() {
        if (!gameLoaded) return
        val snapshot = inputSnapshot
        val builder = AlertDialog.Builder(this).setTitle("Input methods").setMessage(snapshot.status)
        val methods = snapshot.methods
        if (methods.isEmpty()) {
            builder.setPositiveButton("Close", null).show()
            return
        }
        builder.setMultiChoiceItems(methods.map { it.name }.toTypedArray(), methods.map { it.selected }.toBooleanArray()) { dialog, which, checked ->
            val item = methods[which]
            enqueueInput(InputCommand.Select(item.id, checked))
            if (checked && item.group.isNotEmpty()) {
                val list = (dialog as AlertDialog).listView
                methods.forEachIndexed { index, other ->
                    if (index != which && other.group == item.group) list.setItemChecked(index, false)
                }
            }
            if (item.group == "primary") {
                // Method selection causes engine-side cancellation; drop any
                // queued D-pad state after the selection command in FIFO order.
                dpadMask = 0
                enqueueInput(InputCommand.Dpad(0))
            }
        }
        builder.setPositiveButton("Done", null)
        if (methods.any { it.id == "myoxmyox.virtual_joystick" }) {
            builder.setNeutralButton("Joystick settings") { _, _ -> showJoystickSettings() }
        }
        builder.show()
    }

    private fun showJoystickSettings() {
        val slider = SeekBar(this).apply {
            max = 200
            progress = ((inputSnapshot.sensitivity - 0.25f) * 100f).toInt().coerceIn(0, max)
        }
        AlertDialog.Builder(this)
            .setTitle("Joystick sensitivity")
            .setMessage("Adjust how quickly the virtual joystick reaches full input.")
            .setView(slider)
            .setPositiveButton("Save") { _, _ ->
                enqueueInput(InputCommand.ConfigureSensitivity(0.25f + slider.progress / 100f))
            }
            .setNegativeButton("Cancel", null)
            .show()
    }

    /** Runs on the render thread, or after it has joined during teardown. */
    private fun drainInputCommands() {
        while (true) {
            when (val command = inputCommands.poll() ?: break) {
                is InputCommand.Move -> {
                    if (!gamePaused.get() || (command.forward == 0f && command.strafe == 0f))
                        MyxNative.nativeSetMove(command.forward, command.strafe)
                }
                is InputCommand.Dpad -> {
                    // Ignore stale presses if selection changed earlier in this
                    // same FIFO batch; detach already emitted cancellation.
                    val selected = MyxNative.nativeInputMethodSelected("myoxmyox.dpad")
                    if (!gamePaused.get() || command.mask == 0)
                        MyxNative.nativeSetDpad(if (selected) command.mask else 0)
                }
                is InputCommand.Select -> MyxNative.nativeSelectInputMethod(command.id, command.selected)
                is InputCommand.ConfigureSensitivity -> {
                    if (!MyxNative.nativeConfigureJoystickSensitivity(command.value)) {
                        runOnUiThread {
                            if (!destroyed.get()) android.widget.Toast.makeText(
                                this, "Could not save joystick sensitivity", android.widget.Toast.LENGTH_SHORT
                            ).show()
                        }
                    }
                }
                InputCommand.Pause -> MyxNative.nativePauseGame()
                InputCommand.Resume -> {
                    MyxNative.nativeResumeGame()
                    gamePaused.set(false)
                }
            }
        }
    }

    /** Called on render thread after queued input commands and game tick. */
    private fun publishInputSnapshot() {
        if (!gameLoaded) return
        val methods = MyxNative.nativeInputMenuMethods().mapNotNull { encoded ->
            val parts = encoded.split('\t')
            if (parts.size < 3) null else InputMethodOption(
                parts[0], parts[1], parts[2] == "1", parts.getOrElse(3) { "" }
            )
        }
        val snapshot = InputSnapshot(
            MyxNative.nativeInputMenuStatus(), methods,
            MyxNative.nativeGetJoystickSensitivity(),
            MyxNative.nativeInputMethodSelected("myoxmyox.dpad")
        )
        if (snapshot != inputSnapshot) {
            inputSnapshot = snapshot
            runOnUiThread { if (!destroyed.get()) refreshInputControls(snapshot) }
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
        // Physical surface size + display density. The native side queues this
        // and applies it on the render thread (resizes the framebuffer and GLES
        // target, updates the camera aspect, and keeps logical UI coordinates
        // density-scaled), so rotation and window resizes work at runtime.
        if (width > 0 && height > 0) {
            val density = resources.displayMetrics.density
            try {
                MyxNative.nativeSurfaceChanged(width, height, density)
            } catch (_: Throwable) {
                // Native library not ready yet; the initial size will be applied.
            }
        }
    }

    override fun surfaceDestroyed(holder: SurfaceHolder) {
        surfaceReady.set(false)
        stopRenderThread()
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
        if (gameLoaded) {
            dpadMask = 0
            enqueueInput(InputCommand.Dpad(0))
            enqueueInput(InputCommand.Move(0f, 0f))
        }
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
        enqueueInput(InputCommand.Pause)
    }

    // Caller must hold lifecycleLock.
    private fun applyNativeResumeLocked() {
        if (!nativePauseApplied) return
        nativePauseApplied = false
        enqueueInput(InputCommand.Resume)
    }

    // Caller must hold lifecycleLock.
    private fun shutdownNativeLocked() {
        try {
            // stopRenderThread() has completed (or loading never started it),
            // so teardown temporarily takes exclusive ownership and flushes
            // queued releases before game on_shutdown runs.
            drainInputCommands()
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

        val dstRect = Rect()
        val clearPaint = Paint().apply { color = Color.BLACK; style = Paint.Style.FILL }
        val framePaint = Paint().apply {
            isFilterBitmap = false // nearest-neighbor keeps the blocky look crisp
            isAntiAlias = false
        }
        var bitmap: Bitmap? = null

        try {
            // EGL must be initialized and destroyed on this render thread. A
            // false result simply retains the portable software path.
            MyxNative.nativeGraphicsInitialize(surfaceView.holder.surface)

            val targetFrameNanos = 16_666_667L // ~60 fps
            var lastNanos = System.nanoTime()
            var wasPaused = false

            while (running.get()) {
                drainInputCommands()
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
                    publishInputSnapshot()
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

                val tickResult = MyxNative.nativeTick(dtSec)
                publishInputSnapshot()

                if (MyxNative.nativeUsesGpu()) {
                    // nativeTick presented and swapped the EGL surface. GPU
                    // visible-pixel counts may legitimately be zero.
                    if (tickResult < 0) {
                        try {
                            Thread.sleep(16)
                        } catch (_: InterruptedException) {
                            break
                        }
                    }
                } else {
                    // Software, or a GPU failure which already switched the
                    // runtime to software. Create the Bitmap only when needed.
                    val currentBitmap = bitmap ?: Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888).also {
                        bitmap = it
                    }
                    if (!MyxNative.nativeReadFrame(currentBitmap)) {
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
                        if (canvas != null)
                            drawFrame(canvas, currentBitmap, w, h, dstRect, clearPaint, framePaint)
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
        } finally {
            // This runs before surfaceDestroyed returns and before native
            // shutdown, so no GL resource is left without a current context.
            MyxNative.nativeGraphicsShutdown()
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

    /* Last primary pointer in mapped spaces (logical UI units and NDC). */
    @Volatile private var touchLogicalX = 0f
    @Volatile private var touchLogicalY = 0f
    @Volatile private var touchNdcX = 0f
    @Volatile private var touchNdcY = 0f

    private fun handleTouch(event: MotionEvent): Boolean {
        // Publish the primary pointer in logical/NDC space for UI picking.
        // MotionEvent coordinates are physical surface pixels; the native
        // display model converts them using the display density and logical
        // size (kept separate from the 3D render resolution).
        try {
            val ndc = MyxNative.nativePointerToNdc(event.x, event.y)
            if (ndc.size == 2) { touchNdcX = ndc[0]; touchNdcY = ndc[1] }
            val logical = MyxNative.nativePointerToLogical(event.x, event.y)
            if (logical.size == 2) { touchLogicalX = logical[0]; touchLogicalY = logical[1] }
        } catch (_: Throwable) { /* native not ready */ }
        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                joystickPointerId = event.getPointerId(0)
                joystickAnchorX = event.x
                joystickAnchorY = event.y
                enqueueInput(InputCommand.Move(0f, 0f))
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
                    val strafe = (ndx / radius).coerceIn(-1f, 1f)
                    // Screen-up (negative dy) maps to forward (+fwd).
                    val forward = (-ndy / radius).coerceIn(-1f, 1f)
                    enqueueInput(InputCommand.Move(forward, strafe))
                }
            }

            MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> {
                joystickPointerId = -1
                enqueueInput(InputCommand.Move(0f, 0f))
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
                        enqueueInput(InputCommand.Move(0f, 0f))
                    } else {
                        joystickPointerId = -1
                        enqueueInput(InputCommand.Move(0f, 0f))
                    }
                }
            }
        }
        return true
    }
}
