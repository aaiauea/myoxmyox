// SPDX-License-Identifier: GPL-3.0-only
package org.myoxmyox.launcher

import android.app.Activity
import android.graphics.Color
import android.os.Bundle
import android.util.Log
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.widget.TextView

/** Debug-only runtime check used by the Android emulator CI job. */
class GlesSmokeActivity : Activity(), SurfaceHolder.Callback {
    private lateinit var result: TextView
    private var completed = false

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        result = TextView(this).apply {
            setTextColor(Color.WHITE)
            setBackgroundColor(Color.BLACK)
            text = "Waiting for EGL surface…"
        }
        val view = SurfaceView(this)
        view.holder.addCallback(this)
        setContentView(view)
    }

    override fun surfaceCreated(holder: SurfaceHolder) = Unit

    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
        if (completed || width <= 0 || height <= 0) return
        completed = true
        val passed = MyxNative.nativeGlesSmoke(holder.surface)
        Log.i("myx-gles-smoke", if (passed) "MYX_GLES_SMOKE_OK" else "MYX_GLES_SMOKE_FAILED")
        runOnUiThread {
            result.text = if (passed) "GLES runtime smoke passed" else "GLES runtime smoke failed"
            setContentView(result)
        }
    }

    override fun surfaceDestroyed(holder: SurfaceHolder) = Unit
}
