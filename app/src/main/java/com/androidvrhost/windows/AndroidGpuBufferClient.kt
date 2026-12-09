package com.androidvrhost.windows

/**
 * Host-process client for importing AHardwareBuffers allocated by the Wine
 * process. Call importBuffer and close the returned image on the EGL render
 * thread with its context current.
 */
internal class AndroidGpuBufferClient(socketPath: String) : AutoCloseable {
    private var client: Long = nativeConnect(socketPath)

    init {
        check(client != 0L) {
            "Could not connect to the Wine-process GPU broker at $socketPath"
        }
    }

    fun importBuffer(bufferId: Long): ImportedBuffer {
        check(client != 0L) { "GPU broker client is disconnected" }
        require(bufferId > 0L)
        val values = nativeImportBuffer(client, bufferId)
            ?: error("Could not import broker buffer $bufferId")
        check(values.size == 3 && values[0] != 0L) {
            "GPU broker returned invalid imported-buffer metadata"
        }
        val handle = values[0]
        val texture = nativeImportAsTexture(handle)
        if (texture == 0) {
            check(nativeReleaseBuffer(handle) == 0) { "Could not release failed EGL import" }
            error("Could not import broker AHardwareBuffer into the current EGL context")
        }
        return ImportedBuffer(values[1].toInt(), values[2].toInt(), texture, handle)
    }

    override fun close() {
        val active = client
        if (active == 0L) return
        nativeDisconnect(active)
        client = 0L
    }

    internal class ImportedBuffer internal constructor(
        val width: Int,
        val height: Int,
        val textureId: Int,
        private val localHandle: Long
    ) : AutoCloseable {
        private var released = false

        override fun close() {
            if (released) return
            // Must be called on the EGL context-owning render thread.
            check(AndroidGpuBufferClient.nativeReleaseBuffer(localHandle) == 0) {
                "Imported buffer must be released on its EGL context-owning thread"
            }
            released = true
        }

    }

    companion object {
        init {
            System.loadLibrary("apcvr_runtime")
        }

        @JvmStatic private external fun nativeConnect(socketPath: String): Long
        @JvmStatic private external fun nativeImportBuffer(
            client: Long,
            bufferId: Long
        ): LongArray?
        @JvmStatic private external fun nativeImportAsTexture(handle: Long): Int
        @JvmStatic private external fun nativeReleaseBuffer(handle: Long): Int
        @JvmStatic private external fun nativeDisconnect(client: Long)
    }
}
