// SPDX-License-Identifier: GPL-3.0-only
package org.myoxmyox.launcher

import android.annotation.SuppressLint
import android.app.Activity
import android.os.Bundle
import android.widget.LinearLayout
import android.widget.TextView
import java.io.File

/**
 * Game host activity (V0.1 skeleton) — runs in its OWN PROCESS
 * (android:process=":game", ADR 0003) so a crash in game code cannot take
 * the launcher down.
 *
 * Install -> Launch -> Play -> Quit for one game:
 *  1. validate + extract the arm64/x86_64 library to the private code-cache
 *     dir (ADR 0001),
 *  2. load it via MyxNative (dlopen) and run the fixed-timestep loop,
 *  3. render through the same software backend used on the host (slow but
 *     correct; a GLES mini3 backend is the recommended next step, ADR 0005),
 *  4. quit cleanly and report the run.
 */
class GameActivity : Activity() {

    @SuppressLint("SetTextI18n")
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val gamePath = intent.getStringExtra("game")
        val layout = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(32, 32, 32, 32)
        }
        if (gamePath == null) {
            layout.addView(TextView(this).apply { text = "No game given." })
            setContentView(layout)
            return
        }

        layout.addView(TextView(this).apply {
            text = "Launching $gamePath..."
        })
        setContentView(layout)

        val report = runGame(gamePath)
        layout.addView(TextView(this).apply { text = report })
    }

    /**
     * Drive the whole game run in native code and return a report string.
     * All failure/crash paths surface as a human-readable string (the process
     * itself stays alive here; a hard SIGSEGV still only kills ":game").
     */
    private fun runGame(gamePath: String): String {
        val libDir = File(codeCacheDir, "games").apply { mkdirs() }
        val saveRoot = File(getExternalFilesDir(null), "saves").apply { mkdirs() }
        val charDir = File(getExternalFilesDir(null), "characters").apply { mkdirs() }
        return try {
            MyxNative.runGame(
                gamePath,
                libDir.absolutePath,
                saveRoot.absolutePath,
                charDir.absolutePath,
                /*frames=*/ 120
            )
        } catch (e: UnsatisfiedLinkError) {
            "Native core failed to load: ${e.message}"
        } catch (e: Exception) {
            "Game failed: ${e.message}"
        }
    }
}
