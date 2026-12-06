// SPDX-License-Identifier: GPL-3.0-only
package org.myoxmyox.launcher

import android.app.Activity
import android.content.Intent
import android.net.Uri
import android.os.Bundle
import android.widget.Button
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import android.widget.Toast
import java.io.File

/**
 * Launcher UI (V0.1 skeleton).
 *
 * Lists the .myxm packages in the app's private games directory. "Install"
 * copies a picked .myxm into that directory after the NATIVE validator
 * (the same libmyx_package the host launcher uses) accepts it; "Play" starts
 * GameActivity, which runs the game in its own process (":game", ADR 0003).
 */
class MainActivity : Activity() {

    private val gamesDir: File
        get() = File(getExternalFilesDir(null), "games")

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        refresh()
    }

    @Deprecated("Deprecated in Java for the result API; kept to avoid extra deps in the skeleton")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        if (requestCode == REQ_IMPORT && resultCode == RESULT_OK) {
            val uri: Uri = data?.data ?: return
            installFrom(uri)
        }
    }

    private fun importClicked() {
        val pick = Intent(Intent.ACTION_GET_CONTENT).apply {
            addCategory(Intent.CATEGORY_OPENABLE)
            type = "*/*"
        }
        startActivityForResult(Intent.createChooser(pick, "Choose a .myxm package"), REQ_IMPORT)
    }

    /** Validate + copy the picked package into the private games dir. */
    private fun installFrom(uri: Uri) {
        try {
            val tmp = File.createTempFile("import", ".myxm", cacheDir)
            contentResolver.openInputStream(uri)?.use { input ->
                tmp.outputStream().use { input.copyTo(it) }
            } ?: throw IllegalStateException("cannot open $uri")
            // Native validation: same parser as the host launcher.
            val report = MyxNative.validatePackage(tmp.absolutePath)
            if (!report.startsWith("VALID")) {
                toast("Package rejected: $report")
                tmp.delete()
                refresh()
                return
            }
            gamesDir.mkdirs()
            val dest = File(gamesDir, tmp.name)
            tmp.copyTo(dest, overwrite = true)
            tmp.delete()
            toast("Installed: ${dest.name}\n$report")
            refresh()
        } catch (e: Exception) {
            toast("Import failed: ${e.message}")
        }
    }

    private fun refresh() {
        val games = gamesDir.listFiles { f -> f.name.endsWith(".myxm") } ?: emptyArray()
        val layout = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(32, 32, 32, 32)
        }
        layout.addView(TextView(this).apply {
            text = "Myoxmyox V0.1 (skeleton launcher)\nInstalled games: ${games.size}"
            textSize = 18f
        })
        layout.addView(Button(this).apply {
            text = "Install .myxm..."
            setOnClickListener { importClicked() }
        })
        for (g in games) {
            layout.addView(Button(this).apply {
                text = "Play: ${g.nameWithoutExtension}"
                setOnClickListener {
                    startActivity(
                        Intent(this@MainActivity, GameActivity::class.java)
                            .putExtra("game", g.absolutePath)
                    )
                }
            })
        }
        setContentView(ScrollView(this).apply { addView(layout) })
    }

    private fun toast(msg: String) = Toast.makeText(this, msg, Toast.LENGTH_LONG).show()

    companion object {
        private const val REQ_IMPORT = 41
    }
}
