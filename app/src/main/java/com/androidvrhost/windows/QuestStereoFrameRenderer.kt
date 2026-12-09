package com.androidvrhost.windows

import android.opengl.EGL14
import android.opengl.EGLConfig
import android.opengl.EGLContext
import android.opengl.EGLDisplay
import android.opengl.EGLExt
import android.opengl.EGLSurface
import android.opengl.GLES20
import android.view.Surface
import java.io.RandomAccessFile
import java.io.File
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.FloatBuffer
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean

/**
 * Reads the phone-side OpenXR provider's published side-by-side RGBA frame
 * and presents it to the existing MediaCodec input Surface through EGL.
 *
 * The provider writes a 40-byte APCX header followed by tightly packed RGBA.
 * Sequence values are odd while a frame is being written and even when stable.
 */
internal class QuestStereoFrameRenderer(
    private val target: Surface,
    private val framePath: String,
    private val gpuSocketPath: String? = null
) {
    private val running = AtomicBoolean(false)
    @Volatile var failureReason: String? = null
        private set
    private var worker: Thread? = null

    fun start(): Boolean {
        if (!target.isValid || !running.compareAndSet(false, true)) return false
        failureReason = null
        val ready = CountDownLatch(1)
        val succeeded = AtomicBoolean(false)
        worker = Thread({ renderLoop(ready, succeeded) }, "APCVR-OpenXR-FrameInput")
            .also { it.start() }
        val initialized = try {
            ready.await(8, TimeUnit.SECONDS)
        } catch (_: InterruptedException) {
            Thread.currentThread().interrupt()
            failureReason = "Interrupted while opening the OpenXR frame channel"
            stop()
            return false
        }
        if (!initialized || !succeeded.get()) {
            stop()
            return false
        }
        return true
    }

    fun stop() {
        running.set(false)
        val active = worker
        worker = null
        if (active != null && active !== Thread.currentThread()) {
            active.interrupt()
            try { active.join(3000) } catch (_: InterruptedException) {
                Thread.currentThread().interrupt()
            }
        }
    }

    private fun renderLoop(ready: CountDownLatch, succeeded: AtomicBoolean) {
        var frameReader = 0L
        var gpuClient: AndroidGpuBufferClient? = null
        var nextGpuConnectAttemptNs = 0L
        var display: EGLDisplay = EGL14.EGL_NO_DISPLAY
        var context: EGLContext = EGL14.EGL_NO_CONTEXT
        var window: EGLSurface = EGL14.EGL_NO_SURFACE
        var program = 0
        var texture = 0
        var startupReported = false
        try {
            RandomAccessFile(framePath, "rw").use {
                it.setLength(FILE_BYTES.toLong())
                it.seek(0)
                it.write(ByteArray(FRAME_HEADER_BYTES))
            }
            frameReader = Win32CoreBridge.openOpenXrFrameReader(framePath)
            check(frameReader != 0L) { "Could not map the OpenXR shared-frame file in the native reader" }

            display = EGL14.eglGetDisplay(EGL14.EGL_DEFAULT_DISPLAY)
            check(display != EGL14.EGL_NO_DISPLAY) { "No EGL display available" }
            val versions = IntArray(2)
            check(EGL14.eglInitialize(display, versions, 0, versions, 1)) {
                "Could not initialize EGL for OpenXR frame input"
            }
            check(EGL14.eglBindAPI(EGL14.EGL_OPENGL_ES_API)) {
                "Could not bind the OpenGL ES API for the MediaCodec compositor"
            }
            val attributes = intArrayOf(
                EGL14.EGL_RED_SIZE, 8,
                EGL14.EGL_GREEN_SIZE, 8,
                EGL14.EGL_BLUE_SIZE, 8,
                EGL14.EGL_ALPHA_SIZE, 8,
                EGL14.EGL_RENDERABLE_TYPE, EGL14.EGL_OPENGL_ES2_BIT,
                EGL14.EGL_SURFACE_TYPE, EGL14.EGL_WINDOW_BIT,
                EGL_RECORDABLE_ANDROID, 1,
                EGL14.EGL_NONE
            )
            val configs = arrayOfNulls<EGLConfig>(1)
            val count = IntArray(1)
            check(EGL14.eglChooseConfig(display, attributes, 0, configs, 0, 1, count, 0) &&
                count[0] > 0) { "No EGL config supports the MediaCodec input surface" }
            val config = configs[0] ?: error("EGL returned no config")
            context = EGL14.eglCreateContext(
                display, config, EGL14.EGL_NO_CONTEXT,
                intArrayOf(EGL14.EGL_CONTEXT_CLIENT_VERSION, 2, EGL14.EGL_NONE), 0
            )
            check(context != EGL14.EGL_NO_CONTEXT) { "Could not create EGL context" }
            window = EGL14.eglCreateWindowSurface(
                display, config, target, intArrayOf(EGL14.EGL_NONE), 0
            )
            check(window != EGL14.EGL_NO_SURFACE) {
                "Could not create EGL window surface for MediaCodec"
            }
            check(EGL14.eglMakeCurrent(display, window, window, context)) {
                "Could not make MediaCodec EGL surface current"
            }

            program = createProgram()
            val position = GLES20.glGetAttribLocation(program, "aPosition")
            val texCoord = GLES20.glGetAttribLocation(program, "aTexCoord")
            val sampler = GLES20.glGetUniformLocation(program, "uTexture")
            check(position >= 0 && texCoord >= 0 && sampler >= 0) {
                "OpenXR compositor shader is incomplete"
            }
            val names = IntArray(1)
            GLES20.glGenTextures(1, names, 0)
            texture = names[0]
            GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, texture)
            GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_MIN_FILTER, GLES20.GL_LINEAR)
            GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_MAG_FILTER, GLES20.GL_LINEAR)
            GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_WRAP_S, GLES20.GL_CLAMP_TO_EDGE)
            GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_WRAP_T, GLES20.GL_CLAMP_TO_EDGE)

            val surfaceWidth = IntArray(1)
            val surfaceHeight = IntArray(1)
            EGL14.eglQuerySurface(display, window, EGL14.EGL_WIDTH, surfaceWidth, 0)
            EGL14.eglQuerySurface(display, window, EGL14.EGL_HEIGHT, surfaceHeight, 0)
            GLES20.glViewport(0, 0, surfaceWidth[0].coerceAtLeast(1), surfaceHeight[0].coerceAtLeast(1))
            val vertices: FloatBuffer = ByteBuffer.allocateDirect(16 * 4)
                .order(ByteOrder.nativeOrder())
                .asFloatBuffer()
                .put(floatArrayOf(
                    -1f, -1f, 0f, 1f,
                     1f, -1f, 1f, 1f,
                    -1f,  1f, 0f, 0f,
                     1f,  1f, 1f, 0f
                ))
            vertices.position(0)

            val pixels = ByteBuffer.allocateDirect(MAX_FRAME_BYTES + 8)
                .order(ByteOrder.LITTLE_ENDIAN)
            var textureWidth = 0
            var textureHeight = 0
            succeeded.set(true)
            startupReported = true
            ready.countDown()

            while (running.get()) {
                val now = System.nanoTime()
                if (gpuClient == null && gpuSocketPath != null &&
                    now >= nextGpuConnectAttemptNs && File(gpuSocketPath).exists()) {
                    try {
                        gpuClient = AndroidGpuBufferClient(gpuSocketPath)
                    } catch (_: Exception) {
                        nextGpuConnectAttemptNs = now + 500_000_000L
                    }
                }

                val gpuFrame = try {
                    gpuClient?.acquireFrame()
                } catch (_: Exception) {
                    gpuClient?.close()
                    gpuClient = null
                    nextGpuConnectAttemptNs = now + 500_000_000L
                    null
                }
                if (gpuFrame != null) {
                    try {
                        gpuFrame.use { frame ->
                            frame.waitForProducer()
                            val gpuTexture = frame.importAsTexture()
                            GLES20.glUseProgram(program)
                            GLES20.glActiveTexture(GLES20.GL_TEXTURE0)
                            GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, gpuTexture)
                            GLES20.glUniform1i(sampler, 0)
                            GLES20.glEnableVertexAttribArray(position)
                            vertices.position(0)
                            GLES20.glVertexAttribPointer(position, 2, GLES20.GL_FLOAT, false, 16, vertices)
                            GLES20.glEnableVertexAttribArray(texCoord)
                            vertices.position(2)
                            GLES20.glVertexAttribPointer(texCoord, 2, GLES20.GL_FLOAT, false, 16, vertices)
                            vertices.position(0)
                            GLES20.glDrawArrays(GLES20.GL_TRIANGLE_STRIP, 0, 4)
                            GLES20.glDisableVertexAttribArray(position)
                            GLES20.glDisableVertexAttribArray(texCoord)
                            check(EGLExt.eglPresentationTimeANDROID(
                                display, window, System.nanoTime()
                            )) { "Could not set broker frame presentation timestamp" }
                            check(EGL14.eglSwapBuffers(display, window)) {
                                "Could not submit broker-backed frame to MediaCodec"
                            }
                            val released = frame.releaseToProducer()
                            check(released == 0) {
                                "GPU broker rejected frame completion handoff: $released"
                            }
                        }
                        continue
                    } catch (_: Exception) {
                        gpuClient?.close()
                        gpuClient = null
                        nextGpuConnectAttemptNs = System.nanoTime() + 500_000_000L
                    }
                }

                var frameUpdated = false
                pixels.clear()
                val frameId = Win32CoreBridge.readOpenXrFrame(frameReader, pixels)
                if (frameId < 0L) error("Native OpenXR frame reader failed: $frameId")
                if (frameId > 0L) {
                    val width = pixels.getInt(0)
                    val height = pixels.getInt(4)
                    val byteCount = width.toLong() * height.toLong() * 4L
                    check(width in 2..MAX_WIDTH && height in 2..MAX_HEIGHT &&
                        byteCount in 1..MAX_FRAME_BYTES.toLong()) {
                        "OpenXR provider published invalid frame dimensions"
                    }
                    pixels.position(8)
                    pixels.limit(8 + byteCount.toInt())
                    GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, texture)
                    if (width != textureWidth || height != textureHeight) {
                        GLES20.glTexImage2D(
                            GLES20.GL_TEXTURE_2D, 0, GLES20.GL_RGBA,
                            width, height, 0, GLES20.GL_RGBA,
                            GLES20.GL_UNSIGNED_BYTE, pixels
                        )
                        textureWidth = width
                        textureHeight = height
                    } else {
                        GLES20.glTexSubImage2D(
                            GLES20.GL_TEXTURE_2D, 0, 0, 0,
                            width, height, GLES20.GL_RGBA,
                            GLES20.GL_UNSIGNED_BYTE, pixels
                        )
                    }
                    frameUpdated = true
                }

                if (frameUpdated && textureWidth > 0 && textureHeight > 0) {
                    GLES20.glUseProgram(program)
                    GLES20.glActiveTexture(GLES20.GL_TEXTURE0)
                    GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, texture)
                    GLES20.glUniform1i(sampler, 0)
                    GLES20.glEnableVertexAttribArray(position)
                    vertices.position(0)
                    GLES20.glVertexAttribPointer(position, 2, GLES20.GL_FLOAT, false, 16, vertices)
                    GLES20.glEnableVertexAttribArray(texCoord)
                    vertices.position(2)
                    GLES20.glVertexAttribPointer(texCoord, 2, GLES20.GL_FLOAT, false, 16, vertices)
                    vertices.position(0)
                    GLES20.glDrawArrays(GLES20.GL_TRIANGLE_STRIP, 0, 4)
                    GLES20.glDisableVertexAttribArray(position)
                    GLES20.glDisableVertexAttribArray(texCoord)
                    check(EGLExt.eglPresentationTimeANDROID(
                        display, window, System.nanoTime()
                    )) {
                        "Could not set the MediaCodec frame presentation timestamp"
                    }
                    check(EGL14.eglSwapBuffers(display, window)) {
                        "Could not submit stereo frame to MediaCodec"
                    }
                }
                try { Thread.sleep(2) } catch (_: InterruptedException) { break }
            }
        } catch (error: Exception) {
            failureReason = error.message ?: error.javaClass.simpleName
        } finally {
            if (!startupReported) ready.countDown()
            gpuClient?.close()
            gpuClient = null
            if (display != EGL14.EGL_NO_DISPLAY) {
                if (texture != 0) GLES20.glDeleteTextures(1, intArrayOf(texture), 0)
                if (program != 0) GLES20.glDeleteProgram(program)
                EGL14.eglMakeCurrent(display, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_CONTEXT)
                if (window != EGL14.EGL_NO_SURFACE) EGL14.eglDestroySurface(display, window)
                if (context != EGL14.EGL_NO_CONTEXT) EGL14.eglDestroyContext(display, context)
                EGL14.eglTerminate(display)
            }
            Win32CoreBridge.closeOpenXrFrameReader(frameReader)
            running.set(false)
        }
    }

    private fun createProgram(): Int {
        val vertex = compileShader(GLES20.GL_VERTEX_SHADER, VERTEX_SHADER)
        val fragment = compileShader(GLES20.GL_FRAGMENT_SHADER, FRAGMENT_SHADER)
        val result = GLES20.glCreateProgram()
        check(result != 0) { "Could not create OpenXR compositor program" }
        GLES20.glAttachShader(result, vertex)
        GLES20.glAttachShader(result, fragment)
        GLES20.glLinkProgram(result)
        val linked = IntArray(1)
        GLES20.glGetProgramiv(result, GLES20.GL_LINK_STATUS, linked, 0)
        GLES20.glDeleteShader(vertex)
        GLES20.glDeleteShader(fragment)
        check(linked[0] == GLES20.GL_TRUE) {
            "OpenXR compositor shader link failed: " + GLES20.glGetProgramInfoLog(result)
        }
        return result
    }

    private fun compileShader(type: Int, source: String): Int {
        val shader = GLES20.glCreateShader(type)
        check(shader != 0) { "Could not create OpenXR compositor shader" }
        GLES20.glShaderSource(shader, source)
        GLES20.glCompileShader(shader)
        val compiled = IntArray(1)
        GLES20.glGetShaderiv(shader, GLES20.GL_COMPILE_STATUS, compiled, 0)
        if (compiled[0] != GLES20.GL_TRUE) {
            val log = GLES20.glGetShaderInfoLog(shader)
            GLES20.glDeleteShader(shader)
            error("OpenXR compositor shader compile failed: $log")
        }
        return shader
    }

    companion object {
        private const val MAX_FRAME_BYTES = 32 * 1024 * 1024
        private const val FRAME_HEADER_BYTES = 40
        private const val FILE_BYTES = FRAME_HEADER_BYTES + MAX_FRAME_BYTES
        private const val MAX_WIDTH = 4096
        private const val MAX_HEIGHT = 2048
        private const val EGL_RECORDABLE_ANDROID = 0x3142

        private const val VERTEX_SHADER = """
            attribute vec2 aPosition;
            attribute vec2 aTexCoord;
            varying vec2 vUv;
            void main() {
                vUv = aTexCoord;
                gl_Position = vec4(aPosition, 0.0, 1.0);
            }
        """
        private const val FRAGMENT_SHADER = """
            precision mediump float;
            varying vec2 vUv;
            uniform sampler2D uTexture;
            void main() {
                gl_FragColor = texture2D(uTexture, vUv);
            }
        """
    }
}
