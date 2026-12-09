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

    /**
     * Returns the next published producer frame, or null when no frame is ready.
     * Must be called on the EGL render thread because the returned image is
     * imported into that thread's current EGL context.
     */
    fun acquireFrame(): AcquiredFrame? {
        check(client != 0L) { "GPU broker client is disconnected" }
        val values = nativeAcquireFrame(client) ?: return null
        if (values.size == 1) {
            if (values[0] == -11L) return null // EAGAIN: no frame is ready yet.
            error("GPU broker frame acquisition failed: ${values[0]}")
        }
        check(values.size == 6 && values[2] != 0L && values[3] >= 0L) {
            "GPU broker returned invalid frame metadata"
        }
        return AcquiredFrame(
            client, values[0], values[1], values[2], values[3].toInt(),
            values[4].toInt(), values[5].toInt()
        )
    }

    fun waitUntilBufferReusable(bufferId: Long): Int {
        check(client != 0L) { "GPU broker client is disconnected" }
        return nativeWaitBuffer(client, bufferId)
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

    internal class AcquiredFrame internal constructor(
        private val client: Long,
        val bufferId: Long,
        val frameId: Long,
        private val localHandle: Long,
        private var producerFenceFd: Int,
        val width: Int,
        val height: Int
    ) : AutoCloseable {
        private var texture = 0
        private var released = false
        private var closed = false

        fun waitForProducer() {
            check(producerFenceFd >= 0) { "Producer fence was already consumed" }
            val fd = producerFenceFd
            producerFenceFd = -1
            check(nativeWaitProducerFence(fd) == 0) {
                "Could not enqueue the producer GPU completion wait"
            }
        }

        fun importAsTexture(): Int {
            check(producerFenceFd < 0) { "Wait for the producer fence before sampling the frame" }
            check(texture == 0) { "Frame texture has already been imported" }
            texture = nativeImportAsTexture(localHandle)
            check(texture != 0) { "Could not import the frame AHardwareBuffer into EGL" }
            return texture
        }

        fun releaseToProducer(): Int {
            check(!released) { "Frame was already returned to the producer" }
            val fence = nativeExportCompletionFence()
            check(fence >= 0) { "Could not export the consumer GPU completion fence" }
            val result = nativeReleaseFrame(client, bufferId, frameId, fence)
            released = result == 0
            return result
        }

        override fun close() {
            if (closed) return
            var handoffFailure: IllegalStateException? = null
            if (!released) {
                try {
                    if (producerFenceFd >= 0) waitForProducer()
                    val fence = nativeExportCompletionFence()
                    check(fence >= 0) { "Could not export a frame-release fence" }
                    val result = nativeReleaseFrame(client, bufferId, frameId, fence)
                    check(result == 0) {
                        "Could not return the frame slot to the producer: $result"
                    }
                    released = true
                } catch (error: IllegalStateException) {
                    handoffFailure = error
                }
            }
            val releaseResult = nativeReleaseBuffer(localHandle)
            if (releaseResult == 0) closed = true
            else if (handoffFailure == null) {
                error("Frame image must be released on its EGL context-owning thread: $releaseResult")
            }
            handoffFailure?.let { throw it }
        }
    }

    companion object {
        init {
            System.loadLibrary("apcvr_gpu_broker")
        }

        @JvmStatic private external fun nativeConnect(socketPath: String): Long
        @JvmStatic private external fun nativeImportBuffer(
            client: Long,
            bufferId: Long
        ): LongArray?
        @JvmStatic private external fun nativeImportAsTexture(handle: Long): Int
        @JvmStatic private external fun nativeReleaseBuffer(handle: Long): Int
        @JvmStatic private external fun nativeAcquireFrame(client: Long): LongArray?
        @JvmStatic private external fun nativeWaitProducerFence(fenceFd: Int): Int
        @JvmStatic private external fun nativeExportCompletionFence(): Int
        @JvmStatic private external fun nativeReleaseFrame(
            client: Long, bufferId: Long, frameId: Long, consumerFenceFd: Int
        ): Int
        @JvmStatic private external fun nativeWaitBuffer(client: Long, bufferId: Long): Int
        @JvmStatic private external fun nativeDisconnect(client: Long)
    }
}
