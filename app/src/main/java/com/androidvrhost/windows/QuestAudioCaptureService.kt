package com.androidvrhost.windows

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.Service
import android.content.Intent
import android.content.pm.ServiceInfo
import android.media.MediaCodecInfo
import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioPlaybackCaptureConfiguration
import android.media.AudioRecord
import android.media.MediaCodec
import android.media.MediaFormat
import android.media.projection.MediaProjection
import android.media.projection.MediaProjectionManager
import android.os.Build
import android.os.IBinder
import android.util.Log
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetAddress
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.concurrent.atomic.AtomicBoolean

/**
 * Captures eligible app playback with Android's user-consented MediaProjection
 * playback-capture API, AAC-encodes it, and sends bounded UDP audio packets.
 * Android capture policy may exclude Wine/game audio; this is reported as a
 * capability, not assumed to work for every game.
 */
class QuestAudioCaptureService : Service() {
    private val running = AtomicBoolean(false)
    private var worker: Thread? = null
    private var projection: MediaProjection? = null
    private var recorder: AudioRecord? = null
    private var encoder: MediaCodec? = null
    private var socket: DatagramSocket? = null
    private var target: InetAddress? = null
    private var targetPort = 9947
    private var sequence = 1

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (running.get()) return START_NOT_STICKY
        if (Build.VERSION.SDK_INT >= 29) {
            startForeground(
                NOTIFICATION_ID, buildNotification(),
                ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PROJECTION
            )
        } else {
            startForeground(NOTIFICATION_ID, buildNotification())
        }
        val resultCode = intent?.getIntExtra(EXTRA_RESULT_CODE, 0) ?: 0
        val permissionData = intent?.getParcelableExtra<Intent>(EXTRA_PERMISSION_DATA)
        val host = intent?.getStringExtra(EXTRA_HOST)
        val videoPort = intent?.getIntExtra(EXTRA_VIDEO_PORT, 9944) ?: 9944
        if (resultCode == 0 || permissionData == null || host.isNullOrBlank() ||
            videoPort !in 1..65532) {
            stopSelf()
            return START_NOT_STICKY
        }

        try {
            target = InetAddress.getByName(host)
            targetPort = videoPort + 3
            socket = DatagramSocket()
            val manager = getSystemService(MEDIA_PROJECTION_SERVICE) as MediaProjectionManager
            projection = manager.getMediaProjection(resultCode, permissionData)
                ?: error("MediaProjection permission was not granted")
            projection?.registerCallback(object : MediaProjection.Callback() {
                override fun onStop() {
                    stopCapture(stopProjection = false)
                    stopSelf()
                }
            }, null)
            startCapture()
        } catch (error: Exception) {
            Log.e(TAG, "Could not start Quest audio capture", error)
            stopSelf()
        }
        return START_NOT_STICKY
    }

    private fun startCapture() {
        val activeProjection = projection ?: error("MediaProjection unavailable")
        val captureConfig = AudioPlaybackCaptureConfiguration.Builder(activeProjection)
            .addMatchingUsage(AudioAttributes.USAGE_GAME)
            .addMatchingUsage(AudioAttributes.USAGE_MEDIA)
            .addMatchingUsage(AudioAttributes.USAGE_UNKNOWN)
            .build()
        val audioFormat = AudioFormat.Builder()
            .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
            .setSampleRate(SAMPLE_RATE)
            .setChannelMask(AudioFormat.CHANNEL_IN_STEREO)
            .build()
        val minimum = AudioRecord.getMinBufferSize(
            SAMPLE_RATE, AudioFormat.CHANNEL_IN_STEREO, AudioFormat.ENCODING_PCM_16BIT
        )
        require(minimum > 0) { "AudioRecord does not support 48 kHz stereo capture" }
        val newRecorder = AudioRecord.Builder()
            .setAudioFormat(audioFormat)
            .setBufferSizeInBytes(maxOf(minimum * 2, 16384))
            .setAudioPlaybackCaptureConfig(captureConfig)
            .build()
        require(newRecorder.state == AudioRecord.STATE_INITIALIZED) {
            "Android playback capture could not initialize"
        }

        recorder = newRecorder
        val format = MediaFormat.createAudioFormat(
            MediaFormat.MIMETYPE_AUDIO_AAC, SAMPLE_RATE, CHANNELS
        ).apply {
            setInteger(MediaFormat.KEY_AAC_PROFILE, MediaCodecInfo.CodecProfileLevel.AACObjectLC)
            setInteger(MediaFormat.KEY_BIT_RATE, BIT_RATE)
            setInteger(MediaFormat.KEY_MAX_INPUT_SIZE, 16384)
        }
        val newEncoder = MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_AUDIO_AAC)
        encoder = newEncoder
        newEncoder.configure(format, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)
        newEncoder.start()

        encoder = newEncoder
        running.set(true)
        newRecorder.startRecording()
        worker = Thread({ captureLoop(newRecorder, newEncoder) }, "APCVR-Audio-Capture")
            .also { it.start() }
    }

    private fun captureLoop(audio: AudioRecord, codec: MediaCodec) {
        val pcm = ByteArray(8192)
        val info = MediaCodec.BufferInfo()
        var formatSent = false
        while (running.get()) {
            val read = try {
                audio.read(pcm, 0, pcm.size, AudioRecord.READ_BLOCKING)
            } catch (error: Exception) {
                Log.e(TAG, "Playback capture read failed", error)
                break
            }
            if (read < 0) {
                Log.w(TAG, "AudioRecord returned error $read")
                break
            }
            if (read > 0) {
                val inputIndex = codec.dequeueInputBuffer(10000)
                if (inputIndex >= 0) {
                    val input = codec.getInputBuffer(inputIndex)
                    if (input != null && read <= input.remaining()) {
                        input.clear()
                        input.put(pcm, 0, read)
                        codec.queueInputBuffer(
                            inputIndex, 0, read, System.nanoTime() / 1000L, 0
                        )
                    } else {
                        codec.queueInputBuffer(inputIndex, 0, 0, System.nanoTime() / 1000L, 0)
                    }
                }
            }

            while (true) {
                val outputIndex = codec.dequeueOutputBuffer(info, 0)
                when {
                    outputIndex == MediaCodec.INFO_TRY_AGAIN_LATER -> break
                    outputIndex == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED -> {
                        if (!formatSent) {
                            sendFormat(codec.outputFormat)
                            formatSent = true
                        }
                    }
                    outputIndex >= 0 -> {
                        try {
                            val output = codec.getOutputBuffer(outputIndex)
                            val config = (info.flags and MediaCodec.BUFFER_FLAG_CODEC_CONFIG) != 0
                            val eos = (info.flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0
                            if (output != null && info.size > 0 && !config && !eos && formatSent) {
                                val bytes = ByteArray(info.size)
                                output.position(info.offset)
                                output.limit(info.offset + info.size)
                                output.get(bytes)
                                sendPayload(TYPE_AUDIO, info.presentationTimeUs, bytes)
                            }
                        } finally {
                            codec.releaseOutputBuffer(outputIndex, false)
                        }
                    }
                }
            }
        }
        stopSelf()
    }

    private fun sendFormat(format: MediaFormat) {
        val csd = format.getByteBuffer("csd-0")?.let { buffer ->
            val copy = buffer.duplicate()
            ByteArray(copy.remaining()).also { bytes -> copy.get(bytes) }
        } ?: ByteArray(0)
        val payload = ByteBuffer.allocate(12 + csd.size)
            .order(ByteOrder.BIG_ENDIAN)
            .putInt(SAMPLE_RATE)
            .putInt(CHANNELS)
            .putInt(csd.size)
            .put(csd)
            .array()
        sendPayload(TYPE_FORMAT, 0L, payload)
    }

    private fun sendPayload(type: Int, ptsUs: Long, payload: ByteArray) {
        val address = target ?: return
        val active = socket ?: return
        val id = sequence++
        val count = maxOf(1, (payload.size + PAYLOAD_SIZE - 1) / PAYLOAD_SIZE)
        if (count > MAX_PACKET_COUNT) return
        for (index in 0 until count) {
            val offset = index * PAYLOAD_SIZE
            val size = minOf(PAYLOAD_SIZE, payload.size - offset)
            val packet = ByteBuffer.allocate(HEADER_SIZE + size)
                .order(ByteOrder.BIG_ENDIAN)
                .putInt(MAGIC)
                .put(VERSION.toByte())
                .put(type.toByte())
                .put(0)
                .put(0)
                .putInt(id)
                .putLong(ptsUs)
                .putShort(index.toShort())
                .putShort(count.toShort())
                .putShort(size.toShort())
                .put(payload, offset, size)
                .array()
            try {
                active.send(DatagramPacket(packet, packet.size, address, targetPort))
            } catch (error: Exception) {
                Log.w(TAG, "Audio UDP send failed", error)
                return
            }
        }
    }

    private fun stopCapture(stopProjection: Boolean = true) {
        running.set(false)
        try { recorder?.stop() } catch (_: Exception) {}
        worker?.let { if (it !== Thread.currentThread()) it.join(500) }
        worker = null
        try { recorder?.release() } catch (_: Exception) {}
        recorder = null
        try { encoder?.stop() } catch (_: Exception) {}
        try { encoder?.release() } catch (_: Exception) {}
        encoder = null
        socket?.close()
        socket = null
        val activeProjection = projection
        projection = null
        if (stopProjection) try { activeProjection?.stop() } catch (_: Exception) {}
    }

    override fun onDestroy() {
        stopCapture()
        if (Build.VERSION.SDK_INT >= 24) stopForeground(STOP_FOREGROUND_REMOVE)
        else {
            @Suppress("DEPRECATION")
            stopForeground(true)
        }
        super.onDestroy()
    }

    private fun buildNotification(): Notification {
        val manager = getSystemService(NOTIFICATION_SERVICE) as NotificationManager
        if (Build.VERSION.SDK_INT >= 26) {
            manager.createNotificationChannel(
                NotificationChannel(CHANNEL_ID, "AP-CVR audio stream", NotificationManager.IMPORTANCE_LOW)
            )
        }
        return if (Build.VERSION.SDK_INT >= 26) {
            Notification.Builder(this, CHANNEL_ID)
                .setSmallIcon(android.R.drawable.ic_media_play)
                .setContentTitle("AP-CVR audio capture")
                .setContentText("Streaming eligible game audio to Quest")
                .setOngoing(true)
                .build()
        } else {
            @Suppress("DEPRECATION")
            Notification.Builder(this)
                .setSmallIcon(android.R.drawable.ic_media_play)
                .setContentTitle("AP-CVR audio capture")
                .setContentText("Streaming eligible game audio to Quest")
                .setOngoing(true)
                .build()
        }
    }

    companion object {
        const val EXTRA_RESULT_CODE = "projection_result_code"
        const val EXTRA_PERMISSION_DATA = "projection_permission_data"
        const val EXTRA_HOST = "quest_host"
        const val EXTRA_VIDEO_PORT = "quest_video_port"
        private const val TAG = "QuestAudioCapture"
        private const val CHANNEL_ID = "apcvr_audio_capture"
        private const val NOTIFICATION_ID = 9947
        private const val SAMPLE_RATE = 48000
        private const val CHANNELS = 2
        private const val BIT_RATE = 128000
        private const val MAGIC = 0x41504356
        private const val VERSION = 1
        private const val TYPE_FORMAT = 1
        private const val TYPE_AUDIO = 2
        private const val HEADER_SIZE = 26
        private const val PAYLOAD_SIZE = 1174
        private const val MAX_PACKET_COUNT = 256
    }
}
