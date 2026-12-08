package com.androidvrhost.windows

import android.media.MediaFormat
import android.util.Log
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetAddress
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.concurrent.atomic.AtomicInteger

/** First-pass 2D display mirror transport; not a stereo/OpenXR link. */
object QuestUdpTransport {
    private const val TAG = "QuestUdpTransport"
    private const val MAGIC = 0x41504356 // APCV
    private const val VERSION = 1
    private const val TYPE_FORMAT = 1
    private const val TYPE_VIDEO = 2
    private const val FORMAT_FLAG_STEREO_SBS = 1
    private const val HEADER_SIZE = 26
    private const val DATAGRAM_LIMIT = 1200
    private const val PAYLOAD_LIMIT = DATAGRAM_LIMIT - HEADER_SIZE
    private const val MAX_FRAME_BYTES = 4 * 1024 * 1024
    private const val MAX_PACKET_COUNT = 4096
    private const val FORMAT_REPEAT_INTERVAL_MS = 5000L

    private val frameIds = AtomicInteger(1)
    @Volatile private var socket: DatagramSocket? = null
    @Volatile private var address: InetAddress? = null
    @Volatile private var port: Int = 9944
    @Volatile private var stereoSideBySide: Boolean = false
    @Volatile private var lastFormatPayload: ByteArray? = null
    @Volatile private var lastFormatFlags: Int = 0
    @Volatile private var lastFormatSentAtMs: Long = 0L

    @Synchronized
    fun start(
        host: String,
        targetPort: Int = 9944,
        stereoSideBySide: Boolean = false
    ): Boolean {
        stop()
        return try {
            require(targetPort in 1..65535)
            address = InetAddress.getByName(host)
            port = targetPort
            this.stereoSideBySide = stereoSideBySide
            socket = DatagramSocket()
            frameIds.set(1)
            QuestVideoEncoder.onOutputFormatChanged = { sendFormat(it) }
            QuestVideoEncoder.onEncodedFrame = { bytes, pts, flags ->
                sendVideoFrame(bytes, pts, flags)
            }
            true
        } catch (error: Exception) {
            Log.e(TAG, "Could not start UDP transport", error)
            stop()
            false
        }
    }

    @Synchronized
    fun stop() {
        QuestVideoEncoder.onOutputFormatChanged = null
        QuestVideoEncoder.onEncodedFrame = null
        socket?.close()
        socket = null
        address = null
        stereoSideBySide = false
        lastFormatPayload = null
        lastFormatFlags = 0
        lastFormatSentAtMs = 0L
    }


    /** Send a bounded haptic command to the Quest receiver's control port. */
    fun sendHaptic(controller: Int, amplitude: Float, durationMs: Long) {
        val target = address ?: return
        val activeSocket = socket ?: return
        val targetPort = port + 2
        if (targetPort !in 1..65535) return
        val packet = ByteBuffer.allocate(15)
            .order(ByteOrder.BIG_ENDIAN)
            .putInt(0x41504349)
            .put(VERSION.toByte())
            .put(4.toByte())
            .put(controller.coerceIn(0, 1).toByte())
            .putFloat(amplitude.coerceIn(0f, 1f))
            .putInt(durationMs.coerceIn(1L, 1000L).toInt())
            .array()
        try {
            activeSocket.send(DatagramPacket(packet, packet.size, target, targetPort))
        } catch (error: Exception) {
            Log.w(TAG, "Haptic command send failed", error)
        }
    }

    private fun sendFormat(format: MediaFormat) {
        try {
            val width = format.getInteger(MediaFormat.KEY_WIDTH)
            val height = format.getInteger(MediaFormat.KEY_HEIGHT)
            val csd0 = format.getByteBuffer("csd-0")?.let(::copyBuffer) ?: ByteArray(0)
            val csd1 = format.getByteBuffer("csd-1")?.let(::copyBuffer) ?: ByteArray(0)
            val payload = ByteBuffer.allocate(16 + csd0.size + csd1.size)
                .order(ByteOrder.BIG_ENDIAN)
                .putInt(width)
                .putInt(height)
                .putInt(csd0.size)
                .put(csd0)
                .putInt(csd1.size)
                .put(csd1)
                .array()
            // Format flag 0x01 means the encoded frame is side-by-side stereo:
            // left eye occupies the left half, right eye the right half.
            val flags = if (stereoSideBySide) FORMAT_FLAG_STEREO_SBS else 0
            lastFormatPayload = payload
            lastFormatFlags = flags
            lastFormatSentAtMs = android.os.SystemClock.elapsedRealtime()
            sendPayload(TYPE_FORMAT, flags, 0, payload)
        } catch (error: Exception) {
            Log.e(TAG, "Could not send codec format", error)
        }
    }

    private fun copyBuffer(source: ByteBuffer): ByteArray {
        val buffer = source.duplicate()
        val bytes = ByteArray(buffer.remaining())
        buffer.get(bytes)
        return bytes
    }

    private fun sendVideoFrame(data: ByteArray, ptsUs: Long, codecFlags: Int) {
        val now = android.os.SystemClock.elapsedRealtime()
        val format = lastFormatPayload
        if (format != null && now - lastFormatSentAtMs >= FORMAT_REPEAT_INTERVAL_MS) {
            sendPayload(TYPE_FORMAT, lastFormatFlags, 0, format)
            lastFormatSentAtMs = now
        }
        val flags = (if ((codecFlags and 1) != 0) 1 else 0) or
            (if ((codecFlags and 2) != 0) 2 else 0)
        sendPayload(TYPE_VIDEO, flags, ptsUs, data)
    }

    private fun sendPayload(type: Int, flags: Int, ptsUs: Long, payload: ByteArray) {
        val target = address ?: return
        val activeSocket = socket ?: return
        if (payload.size > MAX_FRAME_BYTES) {
            Log.w(TAG, "Dropping oversized frame payload: ${payload.size} bytes")
            return
        }
        val frameId = if (type == TYPE_VIDEO) frameIds.getAndIncrement() else 0
        val packetCount = maxOf(1, (payload.size + PAYLOAD_LIMIT - 1) / PAYLOAD_LIMIT)
        if (packetCount > MAX_PACKET_COUNT) return

        for (index in 0 until packetCount) {
            val offset = index * PAYLOAD_LIMIT
            val length = minOf(PAYLOAD_LIMIT, payload.size - offset)
            val packet = ByteBuffer.allocate(HEADER_SIZE + length)
                .order(ByteOrder.BIG_ENDIAN)
                .putInt(MAGIC)
                .put(VERSION.toByte())
                .put(type.toByte())
                .put(flags.toByte())
                .put(0)
                .putInt(frameId)
                .putLong(ptsUs)
                .putShort(index.toShort())
                .putShort(packetCount.toShort())
                .putShort(length.toShort())
                .put(payload, offset, length)
                .array()
            try {
                activeSocket.send(DatagramPacket(packet, packet.size, target, port))
            } catch (error: Exception) {
                Log.w(TAG, "UDP send failed", error)
                return
            }
        }
    }
}
