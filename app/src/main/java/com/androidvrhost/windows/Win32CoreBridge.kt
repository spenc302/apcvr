package com.androidvrhost.windows

import android.content.Context
import android.util.Log
import java.io.File
import java.nio.ByteBuffer

object Win32CoreBridge {
    private const val TAG = "Win32CoreBridge"
    @Volatile
    private var loaded = false
    @Volatile
    private var runtimeDirectory: String? = null
    @Volatile
    private var questOutputActive = false

    external fun nativeLaunchGame(
        gamePath: String,
        prefixPath: String,
        runtimePath: String
    ): Int
    external fun nativeStopGame(): Int
    private external fun nativeSetNativeLibraryDirectory(path: String)
    external fun nativeInitializePrefix(runtimePath: String, prefixPath: String): Int
    external fun nativeTerminateWineSession(runtimePath: String, prefixPath: String): Int
    private external fun nativeSetQuestControllerState(values: FloatArray)
    private external fun nativeSetQuestEndpoint(host: String, videoPort: Int): Int
    private external fun nativePrepareQuestIpc(runtimePath: String): String?
    private external fun nativeOpenOpenXrFrameReader(path: String): Long
    private external fun nativeReadOpenXrFrame(reader: Long, destination: ByteBuffer): Long
    private external fun nativeCloseOpenXrFrameReader(reader: Long)
    external fun nativeInjectHaptic(
        sessionId: String,
        controller: Int,
        amplitude: Float,
        durationMs: Long
    )
    external fun nativeGetGameStatus(sessionId: String): GameStatus

    data class GameStatus(
        val running: Boolean,
        val pid: Int,
        val exitCode: Int,
        val error: String?
    )

    fun initialize(context: Context): Boolean {
        if (loaded) return true
        return try {
            System.loadLibrary("apcvr_runtime")
            nativeSetNativeLibraryDirectory(context.applicationInfo.nativeLibraryDir)
            runtimeDirectory = File(
                context.applicationContext.filesDir,
                "apcvr-runtime"
            ).absolutePath
            loaded = true
            Log.i(TAG, "AP-CVR native host bridge loaded")
            true
        } catch (e: UnsatisfiedLinkError) {
            Log.e(TAG, "Failed to load AP-CVR native host bridge", e)
            false
        }
    }

    /**
     * Sets the private app-storage directory containing bin/wine, bin/wineserver,
     * lib/, and lib/wine/. The runtime must be installed there before launch.
     */
    fun setRuntimeDirectory(directory: File) {
        require(directory.isAbsolute) { "Runtime directory must be an absolute path" }
        runtimeDirectory = directory.absolutePath
    }

    fun launchGame(gamePath: String, prefixPath: String): Int {
        check(loaded) { "APCVR native host bridge is not initialized" }
        val runtime = runtimeDirectory
            ?: return -22
        return nativeLaunchGame(gamePath, prefixPath, runtime)
    }

    fun launchGameWithQuestOutput(
        gamePath: String,
        prefixPath: String,
        width: Int,
        height: Int,
        bitRate: Int,
        frameRate: Int = 72
    ): Int {
        check(loaded) { "APCVR native host bridge is not initialized" }
        check(QuestVideoEncoder.start(width, height, bitRate, frameRate)) {
            "Could not initialize the Quest video encoder"
        }

        val runtime = runtimeDirectory
        val filesDirectory = runtime?.let { File(it).parentFile }
        val brokerSocket = filesDirectory?.let {
            File(File(it, "tmp"), "apcvr-gpu.sock")
        }
        val frameFile = runtime?.let { File(it, "openxr-frame.bin") }
        if (brokerSocket == null || frameFile == null ||
            !QuestVideoEncoder.startStereoFrameInput(
                frameFile.absolutePath, brokerSocket.absolutePath
            )) {
            QuestVideoEncoder.stop()
            return -5
        }

        // Prepare the shared APCX file and EGL consumer before Wine starts.
        // The GPU broker connection is retried once the Wine process creates it.
        val result = launchGame(gamePath, prefixPath)
        if (result == 0) {
            questOutputActive = true
        } else {
            QuestVideoEncoder.stop()
        }
        return result
    }

    fun initializePrefix(prefixPath: String): Int {
        check(loaded) { "APCVR native host bridge is not initialized" }
        val runtime = runtimeDirectory ?: return -22
        return nativeInitializePrefix(runtime, prefixPath)
    }

    fun terminateWineSession(prefixPath: String): Int {
        if (!loaded) return -22
        val runtime = runtimeDirectory ?: return -22
        return try {
            nativeTerminateWineSession(runtime, prefixPath)
        } catch (error: UnsatisfiedLinkError) {
            Log.e(TAG, "Wine session shutdown JNI method unavailable", error)
            -38
        }
    }

    fun stopGame(): Int {
        if (!loaded) return -22
        val result = nativeStopGame()
        QuestVideoEncoder.stop()
        questOutputActive = false
        return result
    }

    fun openOpenXrFrameReader(path: String): Long {
        check(loaded) { "APCVR native host bridge is not initialized" }
        return nativeOpenOpenXrFrameReader(path)
    }

    fun readOpenXrFrame(reader: Long, destination: ByteBuffer): Long {
        if (!loaded || reader == 0L) return -22
        return nativeReadOpenXrFrame(reader, destination)
    }

    fun closeOpenXrFrameReader(reader: Long) {
        if (loaded && reader != 0L) nativeCloseOpenXrFrameReader(reader)
    }

    fun prepareQuestIpc(runtimeDirectory: String): String? {
        if (!loaded) return null
        return try {
            nativePrepareQuestIpc(runtimeDirectory)
        } catch (error: UnsatisfiedLinkError) {
            Log.e(TAG, "Quest shared-state IPC entry point unavailable", error)
            null
        }
    }

    fun setQuestEndpoint(host: String, videoPort: Int): Int {
        if (!loaded) return -22
        return try {
            nativeSetQuestEndpoint(host, videoPort)
        } catch (error: UnsatisfiedLinkError) {
            Log.e(TAG, "Quest endpoint JNI method unavailable", error)
            -38
        }
    }

    fun updateQuestControllerState(state: QuestControllerState) {
        if (!loaded) return
        try {
            nativeSetQuestControllerState(state.toNativeArray())
        } catch (error: UnsatisfiedLinkError) {
            Log.e(TAG, "Quest controller state JNI method unavailable", error)
        }
    }

    fun injectHaptic(
        sessionId: String,
        controller: Int,
        amplitude: Float,
        durationMs: Long
    ) = QuestUdpTransport.sendHaptic(controller, amplitude, durationMs)

    fun getGameStatus(sessionId: String): GameStatus {
        check(loaded) { "APCVR native host bridge is not initialized" }
        val status = nativeGetGameStatus(sessionId)
        if (questOutputActive && !status.running) {
            QuestVideoEncoder.stop()
            questOutputActive = false
        }
        return status
    }
}
