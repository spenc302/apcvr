package com.androidvrhost.windows

import android.app.Activity
import android.app.ActivityManager
import android.Manifest
import android.content.pm.PackageManager
import android.media.projection.MediaProjectionManager
import android.os.Build
import android.os.SystemClock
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
import java.util.Properties
import java.util.zip.ZipInputStream
import org.winehq.wine.WineActivity
import org.json.JSONObject

class MainActivity : Activity() {
    private lateinit var gamePath: EditText
    private lateinit var prefixPath: EditText
    private lateinit var runtimePath: EditText
    private lateinit var status: TextView
    private lateinit var questHost: EditText
    private lateinit var questPort: EditText
    private var bridgeReady = false
    private var questStreaming = false
    private var questStartupInProgress = false
    @Volatile private var wineMonitorActive = false

    private val gamesDirectory by lazy { File(filesDir, "games") }
    private val defaultPrefix by lazy { File(filesDir, "wine-prefix") }
    private val defaultRuntime by lazy { File(filesDir, "apcvr-runtime") }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        gamesDirectory.mkdirs()
        defaultPrefix.mkdirs()

        val nativeBridgeLoaded = Win32CoreBridge.initialize(this)
        if (nativeBridgeLoaded) Win32CoreBridge.setRuntimeDirectory(defaultRuntime)
        bridgeReady = nativeBridgeLoaded
        QuestInputReceiver.onState = { state -> Win32CoreBridge.updateQuestControllerState(state) }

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
            text = if (nativeBridgeLoaded) {
                "Android host bridge is ready. Import a runtime bundle, then initialize the Wine prefix."
            } else {
                "Native host bridge failed to load. Prefix initialization and Quest tracking are unavailable."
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
            isEnabled = false
        }
        content.addView(prefixPath, params())

        content.addView(actionButton("Initialize / configure Wine prefix") {
            if (!bridgeReady) {
                showMessage("The native runtime bridge is unavailable; prefix initialization cannot start.")
            } else {
                runBackground("Initializing Wine prefix and installing APCVR graphics/OpenXR components…") {
                    val result = Win32CoreBridge.initializePrefix(defaultPrefix.absolutePath)
                    if (result != 0) {
                        throw IllegalStateException("Wine prefix initialization failed (status $result).")
                    }
                    "Wine prefix initialized and configured for FEX ARM64EC, DXVK/VKD3D, and APCVR OpenXR."
                }
            }
        })

        content.addView(TextView(this).apply {
            text = "Open AP-CVR Quest Receiver on the headset first. Enter the IP it displays below; phone and Quest must be on the same local network."
            textSize = 13f
        }, params())
        content.addView(TextView(this).apply { text = "Quest receiver IP address" })
        questHost = EditText(this).apply { setSingleLine(true); hint = "Quest IP address" }
        content.addView(questHost, params())
        content.addView(TextView(this).apply { text = "Quest UDP port" })
        questPort = EditText(this).apply { setSingleLine(true); setText("9944"); inputType = android.text.InputType.TYPE_CLASS_NUMBER }
        content.addView(questPort, params())
        content.addView(actionButton("Start Quest video test stream") { startQuestTestStream() })
        content.addView(actionButton("Stop Quest video stream") { stopQuestStream("Quest stream stopped.") })
        content.addView(actionButton("Enable Quest game-audio capture") { startQuestAudioCapture() })

        content.addView(actionButton("Launch Windows game to Quest") { launchGameToQuest() })
        content.addView(actionButton("Launch Windows game") {
            val executable = gamePath.text.toString().trim()
            if (executable.isBlank()) {
                showMessage("Choose a Windows executable first.")
            } else {
                try {
                    val source = File(executable)
                    require(source.isFile) { "Selected game file is missing." }
                    val target = File(defaultPrefix, "drive_c/apcvr/" + source.name)
                    target.parentFile?.mkdirs()
                    source.copyTo(target, overwrite = true)
                    val windowsPath = "c:\\apcvr\\" + target.name
                    startWineActivity(windowsPath)
                } catch (error: Exception) {
                    showMessage(error.message ?: "Could not prepare the game file.")
                }
            }
        })

        content.addView(TextView(this).apply {
            text = "APCVR includes an experimental phone-side Windows OpenXR D3D11 runtime. Its current producer still publishes side-by-side frames through the APCX CPU-readback fallback. A cross-process AHardwareBuffer/fence broker and host EGL-to-MediaCodec GPU consumer are now wired, and Wine Vulkan loads the broker C ABI; the game swapchain producer hook is still outstanding. D3D12/Vulkan OpenXR bindings and device validation remain outstanding."
            textSize = 13f
        }, params())

        setContentView(scroll)
    }

    private fun actionButton(label: String, action: () -> Unit) =
        Button(this).apply { text = label; setOnClickListener { action() } }


    private fun startQuestHostService(): Boolean {
        return try {
            val intent = Intent(this, QuestHostService::class.java)
            if (Build.VERSION.SDK_INT >= 26) startForegroundService(intent)
            else startService(intent)
            true
        } catch (error: Exception) {
            showMessage("Could not keep the Quest host active: " +
                (error.message ?: error.javaClass.simpleName))
            false
        }
    }

    private fun startQuestAudioCapture() {
        val host = questHost.text.toString().trim()
        val port = questPort.text.toString().trim().toIntOrNull()
        if (host.isBlank() || port == null || port !in 1..65532) {
            showMessage("Enter the Quest IP and a video port from 1 to 65532 first.")
            return
        }
        if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(
                arrayOf(Manifest.permission.RECORD_AUDIO),
                REQUEST_AUDIO_PERMISSION
            )
            return
        }
        val manager = getSystemService(MEDIA_PROJECTION_SERVICE) as MediaProjectionManager
        startActivityForResult(manager.createScreenCaptureIntent(), REQUEST_AUDIO_PROJECTION)
    }

    override fun onRequestPermissionsResult(
        requestCode: Int,
        permissions: Array<out String>,
        grantResults: IntArray
    ) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        if (requestCode == REQUEST_AUDIO_PERMISSION) {
            if (grantResults.firstOrNull() == PackageManager.PERMISSION_GRANTED) {
                startQuestAudioCapture()
            } else {
                showMessage("Microphone/playback-capture permission was not granted.")
            }
        }
    }

    private fun launchGameToQuest() {
        if (wineMonitorActive) { showMessage("A Wine session is already active."); return }
        if (!bridgeReady) { showMessage("Native Android bridge unavailable."); return }
        val executable = gamePath.text.toString().trim()
        if (executable.isBlank()) { showMessage("Choose a Windows executable first."); return }
        val host = questHost.text.toString().trim()
        val port = questPort.text.toString().trim().toIntOrNull()
        if (host.isBlank() || port == null || port !in 1..65532) {
            showMessage("Enter the Quest IP address and UDP port first."); return
        }
        val endpointResult = Win32CoreBridge.setQuestEndpoint(host, port)
        if (endpointResult != 0) {
            showMessage("Quest haptic endpoint setup failed ($endpointResult); video and controller uplink can still start.")
        }
        if (!File(defaultRuntime, "lib/wine/aarch64-unix/ntdll.so").isFile) {
            showMessage("Import a complete Android/Bionic runtime bundle first."); return
        }
        val prefixSystem32 = File(defaultPrefix, "drive_c/windows/system32")
        val requiredPrefixComponents = listOf(
            "libarm64ecfex.dll", "libwow64fex.dll",
            "dxgi.dll", "d3d8.dll", "d3d9.dll", "d3d10.dll",
            "d3d10core.dll", "d3d11.dll", "d3d12.dll", "d3d12core.dll",
            "openxr_apcvr.dll", "openxr_apcvr.json"
        )
        val missingPrefixComponents = requiredPrefixComponents.filterNot {
            File(prefixSystem32, it).isFile
        }
        if (missingPrefixComponents.isNotEmpty()) {
            showMessage("Initialize/configure the Wine prefix first. Missing: " +
                missingPrefixComponents.joinToString())
            return
        }
        val source = File(executable)
        if (!source.isFile) { showMessage("Selected game file is missing."); return }
        val target = File(defaultPrefix, "drive_c/apcvr/" + source.name)
        target.parentFile?.mkdirs()
        try { source.copyTo(target, overwrite = true) } catch (error: Exception) {
            showMessage(error.message ?: "Could not prepare the game file."); return
        }
        if (questStreaming || questStartupInProgress) return
        if (!startQuestHostService()) return
        questStartupInProgress = true
        Thread {
            var frameInputReady = false
            var startupError: String? = null
            try {
                QuestVideoEncoder.stop()
                val transportReady = QuestUdpTransport.start(host, port, stereoSideBySide = true)
                check(transportReady) { "Could not start Quest video transport." }
                check(QuestInputReceiver.start(port + 1)) { "Could not bind Quest controller input port." }
                check(QuestVideoEncoder.start(3664, 1920, 18000000, 60)) {
                    "Could not initialize the stereo video encoder."
                }
                val framePath = File(defaultRuntime, "openxr-frame.bin").absolutePath
                val gpuBrokerSocket = File(
                    File(defaultRuntime.parentFile, "tmp"),
                    "apcvr-gpu.sock"
                ).absolutePath
                frameInputReady = QuestVideoEncoder.startStereoFrameInput(
                    framePath, gpuBrokerSocket
                )
                if (!frameInputReady) {
                    startupError = QuestVideoEncoder.testPatternError
                        ?: "Could not initialize the OpenXR shared-frame input."
                }
            } catch (error: Exception) {
                startupError = error.message ?: error.javaClass.simpleName
            }
            runOnUiThread {
                questStartupInProgress = false
                if (frameInputReady) {
                    questStreaming = true
                    startWineActivity("c:\\apcvr\\" + target.name)
                } else {
                    stopQuestStream("Quest game-stream startup failed: " +
                        (startupError ?: "unknown initialization error"))
                }
            }
        }.start()
    }
    private fun startQuestTestStream() {
        if (questStreaming || questStartupInProgress) return
        val host = questHost.text.toString().trim()
        val port = questPort.text.toString().trim().toIntOrNull()
        if (host.isBlank() || port == null || port !in 1..65532) {
            showMessage("Enter a Quest IP address and video UDP port from 1 to 65532."); return
        }
        if (questStartupInProgress) return
        if (!startQuestHostService()) return
        questStartupInProgress = true
        Thread {
            var patternReady = false
            var startupError: String? = null
            try {
                check(QuestUdpTransport.start(host, port)) { "Could not start Quest video transport." }
                check(QuestInputReceiver.start(port + 1)) { "Could not bind Quest controller input port." }
                check(QuestVideoEncoder.start(1280, 720, 8000000, 30)) {
                    "Could not initialize the Quest video encoder."
                }
                patternReady = QuestVideoEncoder.startTestPattern()
                if (!patternReady) {
                    startupError = QuestVideoEncoder.testPatternError
                        ?: "EGL test-pattern renderer could not start."
                }
            } catch (error: Exception) {
                startupError = error.message ?: error.javaClass.simpleName
            }
            runOnUiThread {
                questStartupInProgress = false
                questStreaming = patternReady
                if (patternReady) status.text = "Sending 1280×720 test pattern to $host:$port. 2D transport test only; not game capture or stereo VR."
                else stopQuestStream("Quest test-stream startup failed: " +
                    (startupError ?: "unknown initialization error"))
            }
        }.start()
    }

    private fun stopQuestStream(message: String) {
        QuestVideoEncoder.stopTestPattern()
        QuestVideoEncoder.stop()
        QuestUdpTransport.stop()
        QuestInputReceiver.stop()
        stopService(Intent(this, QuestAudioCaptureService::class.java))
        stopService(Intent(this, QuestHostService::class.java))
        questStreaming = false
        questStartupInProgress = false
        if (::status.isInitialized) status.text = message
    }

    override fun onDestroy() {
        if (isFinishing) stopQuestStream("Phone host closed.")
        super.onDestroy()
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

        if (requestCode == REQUEST_AUDIO_PROJECTION) {
            if (resultCode != RESULT_OK || data == null) {
                status.text = "Quest audio capture permission was not granted."
                return
            }
            val host = questHost.text.toString().trim()
            val port = questPort.text.toString().trim().toIntOrNull()
            if (host.isBlank() || port == null || port !in 1..65532) {
                status.text = "Enter a valid Quest IP and video port before enabling audio."
                return
            }
            val serviceIntent = Intent(this, QuestAudioCaptureService::class.java).apply {
                putExtra(QuestAudioCaptureService.EXTRA_RESULT_CODE, resultCode)
                putExtra(QuestAudioCaptureService.EXTRA_PERMISSION_DATA, data)
                putExtra(QuestAudioCaptureService.EXTRA_HOST, host)
                putExtra(QuestAudioCaptureService.EXTRA_VIDEO_PORT, port)
            }
            try {
                if (Build.VERSION.SDK_INT >= 26) startForegroundService(serviceIntent)
                else startService(serviceIntent)
                status.text = "Quest audio capture started. Android may exclude game audio if Wine's playback stream is not capture-eligible."
            } catch (error: Exception) {
                status.text = "Could not start Quest audio capture: " + (error.message ?: error.javaClass.simpleName)
            }
            return
        }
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

            val manifestFile = File(staging, "manifest.json")
            require(manifestFile.isFile) { "Runtime manifest is missing." }
            val manifest = JSONObject(manifestFile.readText())
            require(manifest.optInt("format", -1) == 2) {
                "Unsupported runtime manifest format; expected format 2."
            }
            require(manifest.optString("architecture") == "arm64-v8a" &&
                    manifest.optString("host_abi") == "Android Bionic AArch64" &&
                    manifest.optString("windows_abi") == "ARM64EC") {
                "Runtime bundle ABI does not match the Android ARM64EC host."
            }

            val requiredAndroidLibraries = listOf(
                "libapcvr_runtime.so",
                "libapcvr_gpu_broker.so"
            )
            val manifestAndroidLibraries = manifest.getJSONArray(
                "required_android_native_libraries"
            )
            val declaredAndroidLibraries = (0 until manifestAndroidLibraries.length()).map {
                manifestAndroidLibraries.getString(it)
            }
            require(requiredAndroidLibraries.all { declaredAndroidLibraries.contains(it) }) {
                "Runtime manifest omits required APCVR Android native libraries."
            }
            val nativeLibraryDirectory = File(applicationInfo.nativeLibraryDir)
            val missingAndroidLibraries = requiredAndroidLibraries.filterNot {
                File(nativeLibraryDirectory, it).isFile
            }
            require(missingAndroidLibraries.isEmpty()) {
                "APK is missing required native libraries: " +
                    missingAndroidLibraries.joinToString()
            }
            val layout = manifest.getJSONObject("runtime_layout")
            require(layout.optString("wine_unix_dlls") == "lib/wine/aarch64-unix" &&
                    layout.optString("wine_windows_dlls") == "lib/wine/aarch64-windows" &&
                    layout.optString("apcvr_pe_modules") == "lib/apcvr-dlls" &&
                    layout.optString("prefix_pe_modules") == "drive_c/windows/system32" &&
                    layout.optString("fex_arm64ec_module") ==
                        "drive_c/windows/system32/libarm64ecfex.dll" &&
                    layout.optString("openxr_provider") ==
                        "drive_c/windows/system32/openxr_apcvr.dll") {
                "Runtime manifest contains an unsupported DLL layout."
            }

            val requiredRuntimeFiles = listOf(
                "manifest.json",
                "bin/wine",
                "bin/wineboot",
                "bin/wineserver",
                "lib/wine/aarch64-unix/ntdll.so",
                "lib/wine/aarch64-unix/wineandroid.so",
                "lib/wine/aarch64-windows/wineandroid.drv",
                "lib/apcvr-dlls/libarm64ecfex.dll",
                "lib/apcvr-dlls/libwow64fex.dll",
                "lib/apcvr-dlls/openxr_apcvr.dll",
                "lib/apcvr-dlls/openxr_apcvr.json",
                "lib/apcvr-dlls/dxgi.dll",
                "lib/apcvr-dlls/d3d8.dll",
                "lib/apcvr-dlls/d3d9.dll",
                "lib/apcvr-dlls/d3d10.dll",
                "lib/apcvr-dlls/d3d10core.dll",
                "lib/apcvr-dlls/d3d11.dll",
                "lib/apcvr-dlls/d3d12.dll",
                "lib/apcvr-dlls/d3d12core.dll"
            )
            val manifestFiles = manifest.getJSONArray("required_files")
            val manifestRequired = (0 until manifestFiles.length()).map {
                manifestFiles.getString(it)
            }
            require(requiredRuntimeFiles.all { manifestRequired.contains(it) }) {
                "Runtime manifest omits one or more required APCVR runtime files."
            }
            val missingRuntimeFiles = (requiredRuntimeFiles + manifestRequired).distinct().filterNot {
                File(staging, it).isFile
            }
            require(missingRuntimeFiles.isEmpty()) {
                "Runtime bundle is incomplete: " + missingRuntimeFiles.joinToString()
            }
            File(staging, "bin").walkTopDown()
                .filter { it.isFile }
                .forEach { it.setExecutable(true, false) }

            val backup = File(filesDir, "apcvr-runtime-backup")
            backup.deleteRecursively()
            if (defaultRuntime.exists()) {
                check(defaultRuntime.renameTo(backup)) {
                    "Could not preserve the previously installed runtime."
                }
            }
            if (!staging.renameTo(defaultRuntime)) {
                if (backup.exists()) backup.renameTo(defaultRuntime)
                error("Could not install runtime into app storage; previous runtime restored.")
            }
            backup.deleteRecursively()
            runOnUiThread { runtimePath.setText(defaultRuntime.absolutePath) }
            "Runtime bundle installed. Initialize the Wine prefix next."
        }
    }

    private fun startWineActivity(target: String) {
        if (wineMonitorActive) {
            showMessage("A Wine session is already active.")
            return
        }
        if (!File(defaultRuntime, "lib/wine/aarch64-unix/ntdll.so").isFile) {
            showMessage("Import a complete Android/Bionic runtime bundle first.")
            return
        }

        val questStateFile = if (questStreaming) {
            Win32CoreBridge.prepareQuestIpc(defaultRuntime.absolutePath)
        } else null
        if (questStreaming && questStateFile == null) {
            stopQuestStream("Could not prepare the shared Quest tracking channel.")
            showMessage("Could not prepare the shared Quest tracking channel.")
            return
        }

        status.text = "Starting Windows game…"
        val intent = Intent(this, WineActivity::class.java).apply {
            putExtra("apcvr_target", target)
            if (questStateFile != null) {
                putExtra("apcvr_quest_state_file", questStateFile)
                putExtra("apcvr_quest_frame_file",
                    File(defaultRuntime, "openxr-frame.bin").absolutePath)
                putExtra("apcvr_quest_haptic_host", questHost.text.toString().trim())
                val videoPort = questPort.text.toString().trim().toIntOrNull() ?: 9944
                putExtra("apcvr_quest_haptic_port", videoPort + 2)
            }
        }
        val sessionMarker = File(filesDir, WINE_SESSION_MARKER)
        sessionMarker.delete()
        try {
            startActivity(intent)
            monitorWineProcess(sessionMarker)
        } catch (error: Exception) {
            stopQuestStream("Could not launch Wine: " +
                (error.message ?: error.javaClass.simpleName))
        }
    }

    private fun isWineProcessRunning(pid: Int): Boolean {
        if (pid <= 0) return false
        val expectedName = "$packageName:wine"
        val manager = getSystemService(ACTIVITY_SERVICE) as ActivityManager
        val listed = manager.runningAppProcesses?.any {
            it.pid == pid && it.processName == expectedName
        } == true
        if (listed) return true
        return try {
            val cmdline = File("/proc/$pid/cmdline").readBytes()
                .toString(Charsets.UTF_8).trimEnd('\u0000')
            cmdline.startsWith(expectedName)
        } catch (_: Exception) {
            false
        }
    }

    private fun monitorWineProcess(marker: File) {
        if (wineMonitorActive) return
        wineMonitorActive = true
        Thread {
            val deadline = SystemClock.elapsedRealtime() + WINE_START_TIMEOUT_MS
            var pid = -1
            var processObserved = false
            var runningStateSeenAt = 0L
            var terminalMessage: String? = null

            while (terminalMessage == null) {
                try {
                    if (marker.isFile) {
                        val state = Properties()
                        marker.inputStream().use { state.load(it) }
                        pid = state.getProperty("pid")?.toIntOrNull() ?: pid
                        val phase = state.getProperty("state", "")
                        val detail = state.getProperty("message", "")
                        if (phase == "running" && runningStateSeenAt == 0L) {
                            runningStateSeenAt = SystemClock.elapsedRealtime()
                        }
                        if (phase == "failed" || phase == "ended" || phase == "stopped") {
                            terminalMessage = detail.ifBlank {
                                if (phase == "failed") "Wine failed to start."
                                else "Wine session ended."
                            }
                            break
                        }
                    }

                    if (pid > 0) {
                        val running = isWineProcessRunning(pid)
                        if (running) {
                            processObserved = true
                        } else if (processObserved) {
                            terminalMessage = "Wine process exited; the game session has ended."
                            break
                        } else if (runningStateSeenAt > 0L &&
                            SystemClock.elapsedRealtime() - runningStateSeenAt >= WINE_PROCESS_EXIT_GRACE_MS) {
                            terminalMessage = "Wine process exited during startup."
                            break
                        }
                    }

                    if (SystemClock.elapsedRealtime() >= deadline && !processObserved) {
                        terminalMessage = "Wine process did not start within the expected time."
                        break
                    }
                    Thread.sleep(WINE_MONITOR_INTERVAL_MS)
                } catch (error: Exception) {
                    terminalMessage = "Wine process monitoring failed: " +
                        (error.message ?: error.javaClass.simpleName)
                }
            }

            val shutdownStatus = if (bridgeReady) {
                Win32CoreBridge.terminateWineSession(defaultPrefix.absolutePath)
            } else {
                -38
            }
            if (pid > 0 && isWineProcessRunning(pid)) {
                android.os.Process.killProcess(pid)
            }
            val finalMessage = if (shutdownStatus == 0 || shutdownStatus == -38) {
                terminalMessage ?: "Wine session ended."
            } else {
                "${terminalMessage ?: "Wine session ended."} (wineserver shutdown status $shutdownStatus)"
            }
            runOnUiThread {
                wineMonitorActive = false
                stopQuestStream(finalMessage)
            }
        }.start()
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
        private const val WINE_SESSION_MARKER = "wine-session.properties"
        private const val WINE_START_TIMEOUT_MS = 30000L
        private const val WINE_MONITOR_INTERVAL_MS = 500L
        private const val WINE_PROCESS_EXIT_GRACE_MS = 3000L
        private const val REQUEST_AUDIO_PERMISSION = 1201
        private const val REQUEST_AUDIO_PROJECTION = 1202
    }
}
