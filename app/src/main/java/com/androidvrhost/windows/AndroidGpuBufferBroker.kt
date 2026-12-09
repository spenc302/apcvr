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
    private val importedTextures = mutableListOf<Int>()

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
        importedTextures += texture
        return texture
    }

    override fun close() {
        val active = handle
        if (active == 0L) return
        // EGLImage and GL texture destruction must happen on the EGL owner thread.
        nativeRelease(active)
        importedTextures.clear()
        handle = 0L
    }

    private external fun unusedInstanceNativeMarker()

    companion object {
        init {
            System.loadLibrary("apcvr_runtime")
        }

        @JvmStatic private external fun nativeAllocate(width: Int, height: Int): Long
        @JvmStatic private external fun nativeImportAsTexture(handle: Long): Int
        @JvmStatic private external fun nativeRelease(handle: Long)
    }
}
