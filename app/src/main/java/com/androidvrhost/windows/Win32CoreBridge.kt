package com.androidvrhost.windows

class Win32CoreBridge {
    companion object {
        init { System.loadLibrary("win32core") }
    }

    external fun nativeLaunchGame(gamePath: String, prefixPath: String): Long
    external fun nativeInjectHaptic(
        sessionId: Long, controller: Int, amplitude: Float, durationMs: Int
    ): Boolean
    external fun nativeGetGameStatus(sessionId: Long): Int
}
