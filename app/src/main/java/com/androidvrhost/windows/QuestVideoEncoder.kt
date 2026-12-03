package com.androidvrhost.windows

import android.media.MediaCodec
import android.media.MediaFormat
import android.view.Surface
import java.nio.ByteBuffer

/**
 * Creates the MediaCodec input Surface used as DXVK's Android presentation target.
 *
 * Start this before launching a game. Encoded access units are delivered through
 * [onEncodedFrame]; the Quest transport layer is responsible for sending them.
 */
object QuestVideoEncoder {
    @Volatile
    var onEncodedFrame: ((data: ByteArray, presentationTimeUs: Long, flags: Int) -> Unit)? = null

    @Volatile
    private var draining = false

    private var codec: MediaCodec? = null
    private var inputSurface: Surface? = null
    private var drainThread: Thread? = null

    @Synchronized
    fun start(
        width: Int,
        height: Int,
        bitRate: Int,
        frameRate: Int = 72,
        iFrameIntervalSeconds: Int = 1
    ): Boolean {
        if (codec != null)
            return true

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
                    MediaCodecInfoSurface.COLOR_FORMAT
                )
                setInteger(MediaFormat.KEY_BIT_RATE, bitRate)
                setInteger(MediaFormat.KEY_FRAME_RATE, frameRate)
                setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, iFrameIntervalSeconds)
            }

            createdCodec = MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_VIDEO_AVC)
            createdCodec.configure(format, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)
            createdSurface = createdCodec.createInputSurface()
            createdCodec.start()

            // Install the native window before launching DXVK/game rendering.
            if (!Win32CoreBridge.setEncoderSurface(createdSurface)) {
                createdCodec.stop()
                createdCodec.release()
                createdSurface.release()
                return false
            }

            codec = createdCodec
            inputSurface = createdSurface
            draining = true

            val activeCodec = createdCodec
            drainThread = Thread(
                { drainEncodedOutput(activeCodec) },
                "QuestVideoEncoder"
            ).also { it.start() }

            true
        } catch (error: Exception) {
            try {
                Win32CoreBridge.setEncoderSurface(null)
            } catch (_: Exception) {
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
    fun stop() {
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
        Win32CoreBridge.setEncoderSurface(null)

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
                index == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED -> Unit
                index >= 0 -> {
                    try {
                        val output: ByteBuffer? = activeCodec.getOutputBuffer(index)
                        if (output != null && info.size > 0) {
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

    private object MediaCodecInfoSurface {
        const val COLOR_FORMAT = 0x7F000789 // COLOR_FormatSurface
    }
}
