package com.androidvrhost.windows

import android.media.MediaCodec
import android.media.MediaCodecInfo
import android.media.MediaFormat
import android.view.Surface
import java.nio.ByteBuffer

/**
 * Creates the MediaCodec input Surface in the phone host process.
 *
 * The isolated Wine process does not receive this process-local ANativeWindow.
 * The current OpenXR path copies released eye images into a shared frame file;
 * QuestStereoFrameRenderer consumes that file and renders into this Surface.
 * Direct native-window attachment is reserved for the optional in-process
 * launcher path. Encoded access units are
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
    private var testPatternRenderer: QuestTestPatternRenderer? = null
    private var stereoFrameRenderer: QuestStereoFrameRenderer? = null
    @Volatile var testPatternError: String? = null
        private set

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
        if (testPatternRenderer != null) return true
        val target = inputSurface ?: return false
        val renderer = QuestTestPatternRenderer(target)
        testPatternError = null
        if (!renderer.start()) {
            testPatternError = renderer.failureReason ?: "EGL test renderer could not start"
            return false
        }
        testPatternRenderer = renderer
        return true
    }

    @Synchronized
    fun startStereoFrameInput(framePath: String): Boolean {
        if (stereoFrameRenderer != null) return true
        val target = inputSurface ?: return false
        val renderer = QuestStereoFrameRenderer(target, framePath)
        if (!renderer.start()) {
            testPatternError = renderer.failureReason ?: "OpenXR stereo frame input could not start"
            return false
        }
        stereoFrameRenderer = renderer
        return true
    }

    @Synchronized
    fun stopStereoFrameInput() {
        val renderer = stereoFrameRenderer
        stereoFrameRenderer = null
        renderer?.stop()
    }

    @Synchronized
    fun stopTestPattern() {
        val renderer = testPatternRenderer
        testPatternRenderer = null
        renderer?.stop()
    }

    @Synchronized
    fun stop() {
        stopTestPattern()
        stopStereoFrameInput()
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

        val activeCodec = codec
        codec = null
        if (activeCodec != null) {
            try {
                activeCodec.stop()
            } catch (_: IllegalStateException) {
            }
            activeCodec.release()
        }

        inputSurface?.release()
        inputSurface = null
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
