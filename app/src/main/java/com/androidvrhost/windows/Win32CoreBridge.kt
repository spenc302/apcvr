package com.androidvrhost.windows

import android.content.Context
import android.util.Log
import android.view.Surface

object Win32CoreBridge {
    private const val TAG = "Win32CoreBridge"
    private var loaded = false

    @Suppress("UNUSED_PARAMETER")
    external fun nativeLaunchGame(gamePath: String, prefixPath: String): Int
    external fun nativeSetEncoderSurface(surface: Surface?): Boolean
    external fun nativeInjectHaptic(sessionId: String, controller: Int, amplitude: Float, durationMs: Long)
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
            loaded = true
            Log.i(TAG, "AP-CVR native runtime bridge loaded")
            true
        } catch (e: UnsatisfiedLinkError) {
            Log.e(TAG, "Failed to load AP-CVR runtime bridge", e)
            false
        }
    }

    fun launchGame(gamePath: String, prefixPath: String): Int = nativeLaunchGame(gamePath, prefixPath)

    fun launchGameWithQuestOutput(
        gamePath: String,
        prefixPath: String,
        width: Int,
        height: Int,
        bitRate: Int,
        frameRate: Int = 72
    ): Int {
        check(loaded) { "Win32 core must be initialized before launching a game" }
        check(QuestVideoEncoder.start(width, height, bitRate, frameRate)) {
            "Could not initialize the Quest video encoder"
        }

        return try {
            nativeLaunchGame(gamePath, prefixPath)
        } finally {
            // The native game call returns after its rendering session exits.
            QuestVideoEncoder.stop()
        }
    }

    fun setEncoderSurface(surface: Surface?): Boolean = nativeSetEncoderSurface(surface)
    fun injectHaptic(sessionId: String, controller: Int, amplitude: Float, durationMs: Long) = nativeInjectHaptic(sessionId, controller, amplitude, durationMs)
    fun getGameStatus(sessionId: String): GameStatus = nativeGetGameStatus(sessionId)
}