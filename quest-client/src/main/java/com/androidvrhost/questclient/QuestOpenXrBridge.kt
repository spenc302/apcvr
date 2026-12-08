package com.androidvrhost.questclient

import android.app.Activity
import android.util.Log

/**
 * Owns the Quest OpenXR stereo session, swapchains, Touch controller actions,
 * tracked poses, and controller haptic requests.
 */
object QuestOpenXrBridge {
    private const val TAG = "QuestOpenXrBridge"
    @Volatile private var loaded = false

    @Synchronized
    fun initialize(activity: Activity): String {
        return try {
            if (!loaded) {
                System.loadLibrary("quest_openxr")
                loaded = true
            }
            nativeInitialize(activity)
        } catch (error: UnsatisfiedLinkError) {
            Log.e(TAG, "OpenXR native bridge unavailable", error)
            "OpenXR native bridge could not load: ${error.message}"
        } catch (error: Exception) {
            Log.e(TAG, "OpenXR initialization failed", error)
            "OpenXR initialization failed: ${error.message}"
        }
    }

    fun pollControllerState(): FloatArray {
        if (!loaded) return FloatArray(0)
        return try {
            nativePollControllerState() ?: FloatArray(28)
        } catch (error: UnsatisfiedLinkError) {
            Log.e(TAG, "OpenXR controller state entry point unavailable", error)
            FloatArray(28)
        }
    }

    fun setVideoSurfaceSize(width: Int, height: Int): Boolean {
        if (!loaded) return false
        return try {
            nativeSetVideoSurfaceSize(width, height)
        } catch (error: UnsatisfiedLinkError) {
            Log.e(TAG, "OpenXR video-surface resize entry point unavailable", error)
            false
        }
    }

    fun setStereoSideBySide(enabled: Boolean) {
        if (!loaded) return
        try {
            nativeSetStereoSideBySide(enabled)
        } catch (error: UnsatisfiedLinkError) {
            Log.e(TAG, "OpenXR stereo-layout entry point unavailable", error)
        }
    }

    fun queueHaptic(controller: Int, amplitude: Float, durationMs: Long): Boolean {
        if (!loaded) return false
        return try {
            nativeQueueHaptic(controller, amplitude, durationMs)
        } catch (error: UnsatisfiedLinkError) {
            Log.e(TAG, "OpenXR haptic entry point unavailable", error)
            false
        }
    }

    @Synchronized
    fun shutdown() {
        if (!loaded) return
        try {
            nativeShutdown()
        } catch (error: UnsatisfiedLinkError) {
            Log.e(TAG, "OpenXR shutdown entry point unavailable", error)
        }
    }

    private external fun nativeInitialize(activity: Activity): String
    private external fun nativePollControllerState(): FloatArray
    private external fun nativeSetVideoSurfaceSize(width: Int, height: Int): Boolean
    private external fun nativeSetStereoSideBySide(enabled: Boolean)
    private external fun nativeQueueHaptic(controller: Int, amplitude: Float, durationMs: Long): Boolean
    private external fun nativeShutdown()
}
