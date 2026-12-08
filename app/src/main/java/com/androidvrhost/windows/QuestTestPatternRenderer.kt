package com.androidvrhost.windows

import android.opengl.EGL14
import android.opengl.EGLConfig
import android.opengl.EGLContext
import android.opengl.EGLDisplay
import android.opengl.EGLSurface
import android.opengl.GLES20
import android.view.Surface
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.FloatBuffer
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean

/**
 * GPU-rendered test pattern for a MediaCodec input Surface.
 *
 * MediaCodec encoder surfaces are intended to be fed by a graphics producer.
 * This EGL path avoids relying on CPU Canvas locking support for codec surfaces.
 */
internal class QuestTestPatternRenderer(private val target: Surface) {
    private val running = AtomicBoolean(false)
    @Volatile var failureReason: String? = null
        private set
    private var worker: Thread? = null

    fun start(): Boolean {
        if (!target.isValid || !running.compareAndSet(false, true)) return false
        val initialized = CountDownLatch(1)
        val startupSucceeded = AtomicBoolean(false)
        worker = Thread({
            renderLoop(initialized, startupSucceeded)
        }, "APCVR-EGL-TestPattern").also { it.start() }

        val didInitialize = try {
            initialized.await(5, TimeUnit.SECONDS)
        } catch (_: InterruptedException) {
            Thread.currentThread().interrupt()
            failureReason = "Interrupted while initializing the EGL test renderer"
            stop()
            return false
        }
        if (!didInitialize) {
            failureReason = "Timed out initializing the EGL test renderer"
            stop()
            return false
        }
        if (!startupSucceeded.get()) {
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
            try {
                active.join(1500)
            } catch (_: InterruptedException) {
                Thread.currentThread().interrupt()
            }
        }
    }

    private fun renderLoop(initialized: CountDownLatch, startupSucceeded: AtomicBoolean) {
        var display: EGLDisplay = EGL14.EGL_NO_DISPLAY
        var context: EGLContext = EGL14.EGL_NO_CONTEXT
        var windowSurface: EGLSurface = EGL14.EGL_NO_SURFACE
        var program = 0
        var startupReported = false
        try {
            display = EGL14.eglGetDisplay(EGL14.EGL_DEFAULT_DISPLAY)
            check(display != EGL14.EGL_NO_DISPLAY) { "No EGL display available" }
            val versions = IntArray(2)
            check(EGL14.eglInitialize(display, versions, 0, versions, 1)) {
                "Could not initialize EGL"
            }

            val configAttributes = intArrayOf(
                EGL14.EGL_RED_SIZE, 8,
                EGL14.EGL_GREEN_SIZE, 8,
                EGL14.EGL_BLUE_SIZE, 8,
                EGL14.EGL_ALPHA_SIZE, 8,
                EGL14.EGL_RENDERABLE_TYPE, EGL14.EGL_OPENGL_ES2_BIT,
                EGL14.EGL_SURFACE_TYPE, EGL14.EGL_WINDOW_BIT,
                EGL14.EGL_NONE
            )
            val configs = arrayOfNulls<EGLConfig>(1)
            val count = IntArray(1)
            check(EGL14.eglChooseConfig(
                display, configAttributes, 0, configs, 0, configs.size, count, 0
            ) && count[0] > 0) { "No EGL config supports an encoder window surface" }
            val config = configs[0] ?: error("EGL returned an empty config")

            context = EGL14.eglCreateContext(
                display, config, EGL14.EGL_NO_CONTEXT,
                intArrayOf(EGL14.EGL_CONTEXT_CLIENT_VERSION, 2, EGL14.EGL_NONE), 0
            )
            check(context != EGL14.EGL_NO_CONTEXT) { "Could not create GLES2 context" }

            windowSurface = EGL14.eglCreateWindowSurface(
                display, config, target, intArrayOf(EGL14.EGL_NONE), 0
            )
            check(windowSurface != EGL14.EGL_NO_SURFACE) {
                "Could not create EGL window surface for MediaCodec"
            }
            check(EGL14.eglMakeCurrent(display, windowSurface, windowSurface, context)) {
                "Could not make encoder EGL surface current"
            }

            program = createProgram()
            val position = GLES20.glGetAttribLocation(program, "aPosition")
            val timeUniform = GLES20.glGetUniformLocation(program, "uTime")
            check(position >= 0 && timeUniform >= 0) { "Test-pattern shader uniforms unavailable" }

            val width = IntArray(1)
            val height = IntArray(1)
            EGL14.eglQuerySurface(display, windowSurface, EGL14.EGL_WIDTH, width, 0)
            EGL14.eglQuerySurface(display, windowSurface, EGL14.EGL_HEIGHT, height, 0)
            GLES20.glViewport(0, 0, width[0].coerceAtLeast(1), height[0].coerceAtLeast(1))

            val vertices: FloatBuffer = ByteBuffer.allocateDirect(8 * 4)
                .order(ByteOrder.nativeOrder())
                .asFloatBuffer()
                .put(floatArrayOf(-1f, -1f, 1f, -1f, -1f, 1f, 1f, 1f))
            vertices.position(0)

            startupSucceeded.set(true)
            startupReported = true
            initialized.countDown()
            val startNanos = System.nanoTime()
            while (running.get()) {
                val elapsed = (System.nanoTime() - startNanos) / 1_000_000_000f
                GLES20.glUseProgram(program)
                GLES20.glUniform1f(timeUniform, elapsed)
                GLES20.glEnableVertexAttribArray(position)
                GLES20.glVertexAttribPointer(position, 2, GLES20.GL_FLOAT, false, 0, vertices)
                GLES20.glDrawArrays(GLES20.GL_TRIANGLE_STRIP, 0, 4)
                GLES20.glDisableVertexAttribArray(position)
                check(EGL14.eglSwapBuffers(display, windowSurface)) {
                    "EGL could not submit a frame to MediaCodec"
                }
                try {
                    Thread.sleep(33)
                } catch (_: InterruptedException) {
                    break
                }
            }
        } catch (error: Exception) {
            failureReason = error.message ?: error.javaClass.simpleName
        } finally {
            if (!startupReported) initialized.countDown()
            if (display != EGL14.EGL_NO_DISPLAY) {
                if (program != 0) GLES20.glDeleteProgram(program)
                EGL14.eglMakeCurrent(
                    display, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_SURFACE,
                    EGL14.EGL_NO_CONTEXT
                )
                if (windowSurface != EGL14.EGL_NO_SURFACE) {
                    EGL14.eglDestroySurface(display, windowSurface)
                }
                if (context != EGL14.EGL_NO_CONTEXT) EGL14.eglDestroyContext(display, context)
                EGL14.eglTerminate(display)
            }
            running.set(false)
        }
    }

    private fun createProgram(): Int {
        val vertex = compileShader(GLES20.GL_VERTEX_SHADER, VERTEX_SHADER)
        val fragment = compileShader(GLES20.GL_FRAGMENT_SHADER, FRAGMENT_SHADER)
        val program = GLES20.glCreateProgram()
        check(program != 0) { "Could not create GLES program" }
        GLES20.glAttachShader(program, vertex)
        GLES20.glAttachShader(program, fragment)
        GLES20.glLinkProgram(program)
        val linked = IntArray(1)
        GLES20.glGetProgramiv(program, GLES20.GL_LINK_STATUS, linked, 0)
        GLES20.glDeleteShader(vertex)
        GLES20.glDeleteShader(fragment)
        check(linked[0] == GLES20.GL_TRUE) {
            "Could not link test-pattern shader: " + GLES20.glGetProgramInfoLog(program)
        }
        return program
    }

    private fun compileShader(type: Int, source: String): Int {
        val shader = GLES20.glCreateShader(type)
        check(shader != 0) { "Could not create GLES shader" }
        GLES20.glShaderSource(shader, source)
        GLES20.glCompileShader(shader)
        val compiled = IntArray(1)
        GLES20.glGetShaderiv(shader, GLES20.GL_COMPILE_STATUS, compiled, 0)
        if (compiled[0] != GLES20.GL_TRUE) {
            val log = GLES20.glGetShaderInfoLog(shader)
            GLES20.glDeleteShader(shader)
            error("Could not compile test-pattern shader: $log")
        }
        return shader
    }

    companion object {
        private const val VERTEX_SHADER = """
            attribute vec2 aPosition;
            varying vec2 vUv;
            void main() {
                vUv = (aPosition + 1.0) * 0.5;
                gl_Position = vec4(aPosition, 0.0, 1.0);
            }
        """

        private const val FRAGMENT_SHADER = """
            precision mediump float;
            varying vec2 vUv;
            uniform float uTime;
            void main() {
                float sweep = fract(uTime * 0.22);
                float bar = 1.0 - smoothstep(0.025, 0.035, abs(vUv.x - sweep));
                float gridX = step(0.985, fract(vUv.x * 20.0));
                float gridY = step(0.985, fract(vUv.y * 12.0));
                vec3 base = vec3(0.025, 0.045, 0.085);
                vec3 grid = vec3(0.08, 0.13, 0.20) * max(gridX, gridY);
                vec3 color = base + grid + vec3(0.05, 0.55, 0.72) * bar;
                gl_FragColor = vec4(color, 1.0);
            }
        """
    }
}
