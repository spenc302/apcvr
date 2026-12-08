package com.androidvrhost.questclient

import android.app.Activity
import android.util.Log

/**
 * Loads the Khronos Android OpenXR loader and queries the Quest HMD runtime.
 * This is a runtime-discovery milestone, not yet a running XR session.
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
        if (!loaded) return FloatArray(25)
        return try {
            nativePollControllerState() ?: FloatArray(25)
        } catch (error: UnsatisfiedLinkError) {
            Log.e(TAG, "OpenXR controller state entry point unavailable", error)
            FloatArray(25)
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
    private external fun nativeQueueHaptic(controller: Int, amplitude: Float, durationMs: Long): Boolean
    private external fun nativeShutdown()
}
