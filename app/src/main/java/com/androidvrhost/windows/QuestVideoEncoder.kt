package com.androidvrhost.windows

import android.media.MediaCodec
import android.media.MediaCodecInfo
import android.media.MediaFormat
import android.view.Surface
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.Color
import java.nio.ByteBuffer

/**
 * Creates the MediaCodec input Surface for the future Wine/Android graphics
 * presentation bridge.
 *
 * The native bridge retains the ANativeWindow and exposes an acquire function
 * for Wine's Android Vulkan WSI. Vulkan presentation to MediaCodec surfaces is
 * device-dependent and remains unverified. Encoded access units are
 * delivered through [onEncodedFrame]; codec configuration is delivered through
 * [onOutputFormatChanged]. The Quest transport layer sends them.
 */
object QuestVideoEncoder {
    @Volatile
    var onOutputFormatChanged: ((format: MediaFormat) -> Unit)? = null

    @Volatile
    var onEncodedFrame: ((data: ByteArray, presentationTimeUs: Long, flags: Int) -> Unit)? = null

    @Volatile
    private var draining = false

    private var codec: MediaCodec? = null
    private var inputSurface: Surface? = null
    private var nativeSurfaceAttached = false
    private var drainThread: Thread? = null
    @Volatile private var patternRunning = false
    private var patternThread: Thread? = null

    @Synchronized
    fun start(
        width: Int,
        height: Int,
        bitRate: Int,
        frameRate: Int = 72,
        iFrameIntervalSeconds: Int = 1,
        attachNativeWindow: Boolean = true
    ): Boolean {
        if (codec != null) {
            if (attachNativeWindow && !nativeSurfaceAttached) {
                val existingSurface = inputSurface ?: return false
                if (!Win32CoreBridge.setEncoderSurface(existingSurface)) return false
                nativeSurfaceAttached = true
            }
            return true
        }

        require(width > 0 && height > 0)
        require(bitRate > 0 && frameRate > 0)

        var createdCodec: MediaCodec? = null
        var createdSurface: Surface? = null

        return try {
            val format = MediaFormat.createVideoFormat(
                MediaFormat.MIMETYPE_VIDEO_AVC,
                width,
                height
            ).apply {
                setInteger(
                    MediaFormat.KEY_COLOR_FORMAT,
                    MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface
                )
                setInteger(MediaFormat.KEY_BIT_RATE, bitRate)
                setInteger(MediaFormat.KEY_FRAME_RATE, frameRate)
                setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, iFrameIntervalSeconds)
                setInteger(MediaFormat.KEY_MAX_B_FRAMES, 0)
            }

            val newCodec = MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_VIDEO_AVC)
            createdCodec = newCodec
            newCodec.configure(format, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)
            val newSurface = newCodec.createInputSurface()
            createdSurface = newSurface
            newCodec.start()

            // Install the native window before launching DXVK/game rendering.
            if (attachNativeWindow) {
                if (!Win32CoreBridge.setEncoderSurface(newSurface)) {
                    newCodec.stop()
                    newCodec.release()
                    newSurface.release()
                    return false
                }
                nativeSurfaceAttached = true
            }

            codec = newCodec
            inputSurface = newSurface
            draining = true

            val activeCodec = newCodec
            drainThread = Thread(
                { drainEncodedOutput(activeCodec) },
                "QuestVideoEncoder"
            ).also { it.start() }

            true
        } catch (error: Exception) {
            if (nativeSurfaceAttached) {
                try { Win32CoreBridge.setEncoderSurface(null) } catch (_: Exception) {}
                nativeSurfaceAttached = false
            }
            try {
                createdCodec?.stop()
            } catch (_: Exception) {
            }
            createdCodec?.release()
            createdSurface?.release()
            codec = null
            inputSurface = null
            false
        }
    }

    @Synchronized
    fun startTestPattern(): Boolean {
        val target = inputSurface ?: return false
        if (patternRunning) return true
        patternRunning = true
        patternThread = Thread({
            val paint = Paint(Paint.ANTI_ALIAS_FLAG)
            var frame = 0
            while (patternRunning) {
                var canvas: Canvas? = null
                try {
                    canvas = target.lockCanvas(null)
                    val w = canvas.width.toFloat()
                    val h = canvas.height.toFloat()
                    canvas.drawColor(Color.rgb(12, 18, 32))
                    paint.color = Color.rgb(30, 180, 220)
                    canvas.drawRect(0f, 0f, w * ((frame % 120) + 1) / 120f, h * 0.12f, paint)
                    paint.color = Color.WHITE
                    paint.textSize = h * 0.07f
                    canvas.drawText("AP-CVR QUEST LINK TEST", w * 0.06f, h * 0.45f, paint)
                    canvas.drawText("Frame $frame", w * 0.06f, h * 0.56f, paint)
                } catch (_: Exception) {
                    // The surface may be released during teardown.
                } finally {
                    if (canvas != null) try { target.unlockCanvasAndPost(canvas) } catch (_: Exception) {}
                }
                frame++
                try { Thread.sleep(33) } catch (_: InterruptedException) { break }
            }
        }, "APCVR-TestPattern").also { it.start() }
        return true
    }

    @Synchronized
    fun stopTestPattern() {
        patternRunning = false
        val worker = patternThread
        patternThread = null
        if (worker != null && worker !== Thread.currentThread()) {
            try { worker.join(500) } catch (_: InterruptedException) { Thread.currentThread().interrupt() }
        }
    }

    @Synchronized
    fun stop() {
        stopTestPattern()
        draining = false

        val worker = drainThread
        drainThread = null
        if (worker != null && worker !== Thread.currentThread()) {
            try {
                worker.join(500)
            } catch (_: InterruptedException) {
                Thread.currentThread().interrupt()
            }
        }

        // Clear DXVK's retained ANativeWindow before releasing the Java Surface.
        if (nativeSurfaceAttached) {
            Win32CoreBridge.setEncoderSurface(null)
            nativeSurfaceAttached = false
        }

        inputSurface?.release()
        inputSurface = null

        val activeCodec = codec
        codec = null
        if (activeCodec != null) {
            try {
                activeCodec.stop()
            } catch (_: IllegalStateException) {
            }
            activeCodec.release()
        }
    }

    private fun drainEncodedOutput(activeCodec: MediaCodec) {
        val info = MediaCodec.BufferInfo()

        while (draining) {
            val index = try {
                activeCodec.dequeueOutputBuffer(info, 10_000)
            } catch (_: IllegalStateException) {
                break
            }

            when {
                index == MediaCodec.INFO_TRY_AGAIN_LATER -> Unit
                index == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED -> {
                    try {
                        onOutputFormatChanged?.invoke(activeCodec.outputFormat)
                    } catch (_: Exception) {
                        // Format notification failures must not stop encoder draining.
                    }
                }
                index >= 0 -> {
                    try {
                        val output: ByteBuffer? = activeCodec.getOutputBuffer(index)
                        // Codec configuration is already carried in the output format's
                        // csd-0/csd-1 fields. Sending it again as a video access unit can
                        // confuse decoders, so only forward actual encoded frames.
                        val isCodecConfig =
                            (info.flags and MediaCodec.BUFFER_FLAG_CODEC_CONFIG) != 0
                        val isEndOfStream =
                            (info.flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0
                        if (output != null && info.size > 0 && !isCodecConfig && !isEndOfStream) {
                            val packet = ByteArray(info.size)
                            output.position(info.offset)
                            output.limit(info.offset + info.size)
                            output.get(packet)

                            try {
                                onEncodedFrame?.invoke(
                                    packet,
                                    info.presentationTimeUs,
                                    info.flags
                                )
                            } catch (_: Exception) {
                                // A transport callback must not terminate the codec drain loop.
                            }
                        }
                    } finally {
                        activeCodec.releaseOutputBuffer(index, false)
                    }
                }
            }
        }
    }

}
