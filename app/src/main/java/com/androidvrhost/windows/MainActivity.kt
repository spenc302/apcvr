package com.androidvrhost.windows

import android.app.Activity
import android.content.Intent
import android.net.Uri
import android.os.Bundle
import android.view.ViewGroup
import android.widget.Button
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import android.widget.Toast
import java.io.File
import java.util.zip.ZipInputStream

class MainActivity : Activity() {
    private lateinit var gamePath: EditText
    private lateinit var prefixPath: EditText
    private lateinit var runtimePath: EditText
    private lateinit var status: TextView
    private var bridgeReady = false

    private val gamesDirectory by lazy { File(filesDir, "games") }
    private val defaultPrefix by lazy { File(filesDir, "wine-prefix") }
    private val defaultRuntime by lazy { File(filesDir, "apcvr-runtime") }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        gamesDirectory.mkdirs()
        defaultPrefix.mkdirs()

        bridgeReady = Win32CoreBridge.initialize(this)
        Win32CoreBridge.setRuntimeDirectory(defaultRuntime)

        val content = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(18), dp(18), dp(18), dp(18))
        }
        val scroll = ScrollView(this).apply { addView(content) }

        content.addView(TextView(this).apply {
            text = "AP-CVR"
            textSize = 26f
        })
        content.addView(TextView(this).apply {
            text = "Android phone = Windows game host • Quest = headset"
            textSize = 14f
        })

        status = TextView(this).apply {
            text = if (bridgeReady) {
                "Native host bridge loaded. Import a runtime bundle to continue."
            } else {
                "Native host bridge failed to load."
            }
            textSize = 14f
        }
        content.addView(status, params())

        content.addView(TextView(this).apply { text = "Runtime directory" })
        runtimePath = EditText(this).apply {
            setSingleLine(true)
            setText(defaultRuntime.absolutePath)
            isEnabled = false
        }
        content.addView(runtimePath, params())
        content.addView(actionButton("Import runtime bundle (.zip)") {
            openDocument(REQUEST_RUNTIME, arrayOf("application/zip", "application/octet-stream"))
        })

        content.addView(TextView(this).apply { text = "Windows game executable" })
        gamePath = EditText(this).apply {
            setSingleLine(true)
            hint = "Choose a local .exe file"
        }
        content.addView(gamePath, params())
        content.addView(actionButton("Choose game executable") {
            openDocument(REQUEST_GAME, arrayOf("application/octet-stream", "application/x-msdownload", "*/*"))
        })

        content.addView(TextView(this).apply { text = "Wine prefix directory" })
        prefixPath = EditText(this).apply {
            setSingleLine(true)
            setText(defaultPrefix.absolutePath)
        }
        content.addView(prefixPath, params())

        content.addView(actionButton("Initialize / configure Wine prefix") {
            val prefix = prefixPath.text.toString().trim()
            runBackground("Initializing Wine prefix…") {
                val result = Win32CoreBridge.initializePrefix(prefix)
                if (result == 0) "Wine prefix initialized and ARM64EC DLLs configured."
                else "Prefix initialization failed: $result"
            }
        })

        content.addView(actionButton("Launch Windows game") {
            val executable = gamePath.text.toString().trim()
            val prefix = prefixPath.text.toString().trim()
            if (executable.isBlank() || prefix.isBlank()) {
                showMessage("Choose a game and prefix first.")
            } else {
                runBackground("Starting Wine…") {
                    val result = Win32CoreBridge.launchGame(executable, prefix)
                    if (result == 0) "Wine game process started."
                    else "Game launch failed: $result"
                }
            }
        })

        content.addView(actionButton("Refresh game status") {
            try {
                val current = Win32CoreBridge.getGameStatus("default")
                status.text = if (current.running) {
                    "Running • PID " + current.pid
                } else {
                    "Stopped • exit " + current.exitCode +
                        (current.error?.let { " • " + it } ?: "")
                }
            } catch (error: Exception) {
                showMessage(error.message ?: "Could not read game status.")
            }
        })

        content.addView(actionButton("Stop game") {
            runBackground("Stopping game…") {
                val result = Win32CoreBridge.stopGame()
                if (result == 0) "Game stopped."
                else "Could not stop game: $result"
            }
        })

        content.addView(TextView(this).apply {
            text = "Quest video streaming and controller/tracking transport are not connected yet. Launching here starts the Windows process only; it does not mean the game is already visible in the headset."
            textSize = 13f
        }, params())

        setContentView(scroll)
    }

    private fun actionButton(label: String, action: () -> Unit) =
        Button(this).apply {
            text = label
            isEnabled = bridgeReady
            setOnClickListener { action() }
        }

    private fun params() = LinearLayout.LayoutParams(
        ViewGroup.LayoutParams.MATCH_PARENT,
        ViewGroup.LayoutParams.WRAP_CONTENT
    ).apply {
        bottomMargin = dp(10)
    }

    private fun dp(value: Int): Int =
        (value * resources.displayMetrics.density).toInt()

    private fun openDocument(request: Int, types: Array<String>) {
        val intent = Intent(Intent.ACTION_OPEN_DOCUMENT).apply {
            addCategory(Intent.CATEGORY_OPENABLE)
            type = if (types.size == 1) types[0] else "*/*"
            putExtra(Intent.EXTRA_MIME_TYPES, types)
        }
        startActivityForResult(intent, request)
    }

    @Deprecated("Legacy activity result API is used to keep the app dependency-free.")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        if (resultCode != RESULT_OK) return
        val uri = data?.data ?: return
        when (requestCode) {
            REQUEST_GAME -> importGame(uri)
            REQUEST_RUNTIME -> importRuntime(uri)
        }
    }

    private fun importGame(uri: Uri) {
        runBackground("Copying game executable…") {
            val name = queryDisplayName(uri)
                .replace(Regex("[^A-Za-z0-9._-]"), "_")
                .ifBlank { "game.exe" }
            val destination = File(gamesDirectory, name)
            contentResolver.openInputStream(uri)?.use { input ->
                destination.outputStream().use { output -> input.copyTo(output) }
            } ?: error("Could not open selected game file.")
            runOnUiThread { gamePath.setText(destination.absolutePath) }
            "Game copied to " + destination.absolutePath
        }
    }

    private fun importRuntime(uri: Uri) {
        runBackground("Importing runtime bundle… this may take a while.") {
            val staging = File(filesDir, "apcvr-runtime-import")
            staging.deleteRecursively()
            staging.mkdirs()

            contentResolver.openInputStream(uri)?.use { raw ->
                ZipInputStream(raw.buffered()).use { zip ->
                    while (true) {
                        val entry = zip.nextEntry ?: break
                        val target = File(staging, entry.name).canonicalFile
                        val root = staging.canonicalFile
                        require(target == root || target.path.startsWith(root.path + File.separator)) {
                            "Unsafe path in runtime archive."
                        }
                        if (entry.isDirectory) {
                            target.mkdirs()
                        } else {
                            target.parentFile?.mkdirs()
                            target.outputStream().use { output -> zip.copyTo(output) }
                        }
                        zip.closeEntry()
                    }
                }
            } ?: error("Could not open runtime archive.")

            require(File(staging, "bin/wine").isFile) {
                "Bundle is missing bin/wine."
            }
            require(File(staging, "bin/wineboot").isFile) {
                "Bundle is missing bin/wineboot."
            }
            require(File(staging, "lib/apcvr-dlls/libarm64ecfex.dll").isFile) {
                "Bundle is missing the FEX ARM64EC module."
            }
            File(staging, "bin/wine").setExecutable(true, false)
            File(staging, "bin/wineboot").setExecutable(true, false)
            File(staging, "bin/wineserver").setExecutable(true, false)

            defaultRuntime.deleteRecursively()
            check(staging.renameTo(defaultRuntime)) {
                "Could not install runtime into app storage."
            }
            runOnUiThread { runtimePath.setText(defaultRuntime.absolutePath) }
            "Runtime bundle installed. Initialize the Wine prefix next."
        }
    }

    private fun queryDisplayName(uri: Uri): String {
        val cursor = contentResolver.query(uri, null, null, null, null)
        cursor?.use {
            val index = it.getColumnIndex(android.provider.OpenableColumns.DISPLAY_NAME)
            if (index >= 0 && it.moveToFirst()) return it.getString(index) ?: "game.exe"
        }
        return "game.exe"
    }

    private fun runBackground(startMessage: String, work: () -> String) {
        status.text = startMessage
        Thread {
            val result = try {
                work()
            } catch (error: Exception) {
                "Operation failed: " + (error.message ?: error.javaClass.simpleName)
            }
            runOnUiThread { status.text = result }
        }.start()
    }

    private fun showMessage(message: String) {
        Toast.makeText(this, message, Toast.LENGTH_LONG).show()
    }

    companion object {
        private const val REQUEST_GAME = 1001
        private const val REQUEST_RUNTIME = 1002
    }
}
