package com.androidvrhost.windows

/**
 * Owns Android Hardware Buffer allocations used as GPU-shareable frame storage.
 *
 * Importing an allocation creates an EGLImage-backed GL texture in the caller's
 * current EGL context. The returned texture is owned by this broker and remains
 * valid until [close] is called on the EGL render thread.
 *
 * This is the Android allocation/import primitive only. A Windows graphics
 * backend still needs to export compatible memory and synchronization into
 * this allocation; that cross-ABI producer bridge is not yet implemented.
 */
internal class AndroidGpuBufferBroker(
    val width: Int,
    val height: Int
) : AutoCloseable {
    private var handle: Long = 0L

    init {
        require(width in 1..8192 && height in 1..8192)
        handle = nativeAllocate(width, height)
        check(handle != 0L) {
            "Android could not allocate a GPU-shareable hardware buffer"
        }
    }

    /** Imports the allocation into the current EGL context as a GL_TEXTURE_2D. */
    fun importAsTexture(): Int {
        check(handle != 0L) { "GPU buffer has already been released" }
        val texture = nativeImportAsTexture(handle)
        check(texture != 0) {
            "The current EGL context cannot import this Android Hardware Buffer"
        }
        return texture
    }

    /**
     * Inserts a GPU completion fence after previously submitted GL commands
     * and returns an owned sync-file descriptor. The caller must close it or
     * transfer it with the native broker socket helper.
     */
    fun exportCompletionFence(): Int {
        check(handle != 0L) { "GPU buffer has already been released" }
        return nativeExportEglFence().also {
            check(it >= 0) { "EGL native-fence export is unavailable" }
        }
    }

    /**
     * Enqueues a GPU-side wait for a producer sync-file descriptor. Ownership
     * of [fenceFd] transfers to native EGL code, including on failure.
     */
    fun waitForProducerFence(fenceFd: Int) {
        require(fenceFd >= 0)
        check(nativeWaitEglFence(fenceFd) == 0) {
            "Could not import or enqueue the EGL native-fence wait"
        }
    }

    override fun close() {
        val active = handle
        if (active == 0L) return
        // EGLImage and GL texture destruction must happen on the EGL owner thread.
        nativeRelease(active)
        handle = 0L
    }

    companion object {
        init {
            System.loadLibrary("apcvr_gpu_broker")
        }

        @JvmStatic private external fun nativeAllocate(width: Int, height: Int): Long
        @JvmStatic private external fun nativeImportAsTexture(handle: Long): Int
        @JvmStatic private external fun nativeRelease(handle: Long)
        @JvmStatic private external fun nativeExportEglFence(): Int
        @JvmStatic private external fun nativeWaitEglFence(fenceFd: Int): Int
    }
}
