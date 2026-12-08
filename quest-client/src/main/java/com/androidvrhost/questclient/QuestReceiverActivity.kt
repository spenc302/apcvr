package com.androidvrhost.questclient

import android.app.Activity
import android.media.MediaCodec
import android.media.MediaFormat
import android.os.Bundle
import android.os.SystemClock
import android.view.Surface
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.widget.Button
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.TextView
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetSocketAddress
import java.net.Inet4Address
import java.net.NetworkInterface
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.LinkedHashMap

class QuestReceiverActivity : Activity(), SurfaceHolder.Callback {
    private lateinit var status: TextView
    private lateinit var videoSurface: SurfaceView
    private lateinit var portInput: EditText
    @Volatile private var receiverPort = 9944

    @Volatile private var running = false
    @Volatile private var outputSurface: Surface? = null
    @Volatile private var decoder: MediaCodec? = null
    @Volatile private var pendingFormat: VideoFormat? = null
    @Volatile private var needsKeyFrame = true
    private var receiverThread: Thread? = null
    private var socket: DatagramSocket? = null

    private data class VideoFormat(
        val width: Int,
        val height: Int,
        val csd0: ByteArray,
        val csd1: ByteArray
    )

    private class Assembly(
        val type: Int,
        val flags: Int,
        val ptsUs: Long,
        val count: Int
    ) {
        val parts = arrayOfNulls<ByteArray>(count)
        var received = 0
        var totalBytes = 0
        var lastUpdatedMs = SystemClock.elapsedRealtime()

        fun add(index: Int, bytes: ByteArray): ByteArray? {
            if (index !in parts.indices || parts[index] != null) return null
            if (bytes.size > MAX_FRAME_BYTES - totalBytes) return null
            parts[index] = bytes
            received++
            totalBytes += bytes.size
            lastUpdatedMs = SystemClock.elapsedRealtime()
            if (received != count) return null
            val result = ByteArray(totalBytes)
            var offset = 0
            for (part in parts) {
                val value = part ?: return null
                System.arraycopy(value, 0, result, offset, value.size)
                offset += value.size
            }
            return result
        }
    }

    private val assemblies = LinkedHashMap<Int, Assembly>()

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        window.decorView.systemUiVisibility =
            android.view.View.SYSTEM_UI_FLAG_FULLSCREEN or
            android.view.View.SYSTEM_UI_FLAG_HIDE_NAVIGATION or
            android.view.View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY or
            android.view.View.SYSTEM_UI_FLAG_LAYOUT_STABLE
        val layout = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        status = TextView(this).apply {
            text = "Waiting for AP-CVR phone stream"
            textSize = 14f
            setPadding(12, 8, 12, 8)
        }
        portInput = EditText(this).apply {
            setSingleLine(true)
            inputType = android.text.InputType.TYPE_CLASS_NUMBER
            setText(receiverPort.toString())
            hint = "UDP port"
        }
        val controls = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            addView(portInput, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
            addView(Button(this@QuestReceiverActivity).apply {
                text = "Apply / listen"
                setOnClickListener {
                    val selectedPort = portInput.text.toString().toIntOrNull()
                    if (selectedPort == null || selectedPort !in 1..65535) {
                        status.text = "Enter a UDP port from 1 to 65535."
                    } else {
                        receiverPort = selectedPort
                        stopReceiver()
                        startReceiver()
                    }
                }
            }, LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT))
        }
        videoSurface = SurfaceView(this)
        videoSurface.holder.addCallback(this)
        layout.addView(status, LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ))
        layout.addView(controls, LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ))
        layout.addView(videoSurface, LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f
        ))
        setContentView(layout)
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (hasFocus) {
            window.decorView.systemUiVisibility =
                android.view.View.SYSTEM_UI_FLAG_FULLSCREEN or
                android.view.View.SYSTEM_UI_FLAG_HIDE_NAVIGATION or
                android.view.View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY or
                android.view.View.SYSTEM_UI_FLAG_LAYOUT_STABLE
        }
    }

    override fun surfaceCreated(holder: SurfaceHolder) {
        outputSurface = holder.surface
        pendingFormat?.let { configureDecoder(it, holder.surface) }
        startReceiver()
    }

    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) = Unit

    override fun surfaceDestroyed(holder: SurfaceHolder) {
        stopReceiver()
        outputSurface = null
        releaseDecoder()
    }

    private fun startReceiver() {
        if (running) return
        running = true
        receiverThread = Thread({ receiveLoop() }, "APCVR-Quest-UDP").also { it.start() }
    }

    private fun stopReceiver() {
        running = false
        socket?.close()
        socket = null
        receiverThread?.join(500)
        receiverThread = null
        synchronized(assemblies) { assemblies.clear() }
    }

    private fun receiveLoop() {
        val activeSocket = try {
            DatagramSocket(null).apply {
                reuseAddress = true
                bind(InetSocketAddress(receiverPort))
                soTimeout = 1000
            }
        } catch (error: Exception) {
            runOnUiThread { status.text = "Could not bind UDP $receiverPort: " + error.message }
            running = false
            return
        }
        socket = activeSocket
        val localAddresses = try {
            NetworkInterface.getNetworkInterfaces().toList()
                .flatMap { it.inetAddresses.toList() }
                .filterIsInstance<Inet4Address>()
                .filter { !it.isLoopbackAddress && it.isSiteLocalAddress }
                .map { it.hostAddress }
                .distinct()
        } catch (_: Exception) {
            emptyList()
        }
        runOnUiThread {
            status.text = "Listening on UDP $receiverPort. Enter this Quest IP and port in the phone app: " +
                (localAddresses.joinToString(", ").ifBlank { "IP unavailable; check Quest Wi-Fi settings" })
        }

        val buffer = ByteArray(1200)
        while (running) {
            try {
                val packet = DatagramPacket(buffer, buffer.size)
                activeSocket.receive(packet)
                handlePacket(packet.data, packet.length)
            } catch (_: java.net.SocketTimeoutException) {
                Unit
            } catch (_: Exception) {
                if (running) runOnUiThread { status.text = "Stream connection interrupted." }
            }
        }
        activeSocket.close()
    }

    private fun handlePacket(data: ByteArray, length: Int) {
        if (length < HEADER_SIZE) return
        val header = ByteBuffer.wrap(data, 0, length).order(ByteOrder.BIG_ENDIAN)
        if (header.int != MAGIC) return
        if ((header.get().toInt() and 0xff) != VERSION) return
        val type = header.get().toInt() and 0xff
        val flags = header.get().toInt() and 0xff
        header.get()
        val frameId = header.int
        val ptsUs = header.long
        val packetIndex = header.short.toInt() and 0xffff
        val packetCount = header.short.toInt() and 0xffff
        val payloadLength = header.short.toInt() and 0xffff
        if ((type != TYPE_FORMAT && type != TYPE_VIDEO) ||
            packetCount == 0 || packetCount > MAX_PACKET_COUNT ||
            packetIndex >= packetCount ||
            payloadLength != length - HEADER_SIZE ||
            payloadLength > MAX_PACKET_BYTES) return

        val payload = data.copyOfRange(HEADER_SIZE, HEADER_SIZE + payloadLength)
        val complete = synchronized(assemblies) {
            val now = SystemClock.elapsedRealtime()
            val expired = assemblies.entries.iterator()
            while (expired.hasNext()) {
                val stale = expired.next().value
                if (now - stale.lastUpdatedMs > ASSEMBLY_TIMEOUT_MS) {
                    if (stale.type == TYPE_VIDEO) needsKeyFrame = true
                    expired.remove()
                }
            }
            if (type == TYPE_FORMAT && packetIndex == 0) assemblies.remove(frameId)
            val current = assemblies.getOrPut(frameId) {
                Assembly(type, flags, ptsUs, packetCount)
            }
            if (current.type != type || current.count != packetCount) {
                assemblies.remove(frameId)
                if (type == TYPE_VIDEO || current.type == TYPE_VIDEO) needsKeyFrame = true
                return
            }
            val assembled = current.add(packetIndex, payload)
            if (assembled != null) assemblies.remove(frameId)
            while (assemblies.size > MAX_IN_FLIGHT_FRAMES) {
                val oldest = assemblies.entries.iterator()
                if (oldest.hasNext()) {
                    val evicted = oldest.next().value
                    if (evicted.type == TYPE_VIDEO) needsKeyFrame = true
                    oldest.remove()
                }
            }
            assembled?.let { Triple(current, it, type) }
        } ?: return

        val assembly = complete.first
        if (complete.third == TYPE_FORMAT) {
            parseFormat(complete.second)?.let { format ->
                pendingFormat = format
                outputSurface?.let { configureDecoder(format, it) }
            }
        } else if (complete.third == TYPE_VIDEO) {
            decodeFrame(complete.second, assembly.ptsUs, assembly.flags)
        }
    }

    private fun parseFormat(bytes: ByteArray): VideoFormat? {
        return try {
            val input = ByteBuffer.wrap(bytes).order(ByteOrder.BIG_ENDIAN)
            val width = input.int
            val height = input.int
            val csd0Size = input.int
            if (width <= 0 || height <= 0 || width > MAX_VIDEO_DIMENSION ||
                height > MAX_VIDEO_DIMENSION || csd0Size < 0 ||
                csd0Size > input.remaining()) return null
            val csd0 = ByteArray(csd0Size).also { input.get(it) }
            val csd1Size = input.int
            if (csd1Size < 0 || csd1Size > input.remaining()) return null
            val csd1 = ByteArray(csd1Size).also { input.get(it) }
            VideoFormat(width, height, csd0, csd1)
        } catch (_: Exception) {
            null
        }
    }

    @Synchronized
    private fun configureDecoder(format: VideoFormat, surface: Surface) {
        releaseDecoder()
        try {
            val mediaFormat = MediaFormat.createVideoFormat(
                MediaFormat.MIMETYPE_VIDEO_AVC, format.width, format.height
            )
            if (format.csd0.isNotEmpty()) mediaFormat.setByteBuffer("csd-0", ByteBuffer.wrap(format.csd0))
            if (format.csd1.isNotEmpty()) mediaFormat.setByteBuffer("csd-1", ByteBuffer.wrap(format.csd1))
            val newDecoder = MediaCodec.createDecoderByType(MediaFormat.MIMETYPE_VIDEO_AVC)
            newDecoder.configure(mediaFormat, surface, null, 0)
            newDecoder.start()
            decoder = newDecoder
            needsKeyFrame = true
            runOnUiThread {
                status.text = "Receiving " + format.width + "×" + format.height + " video from phone"
            }
        } catch (error: Exception) {
            runOnUiThread { status.text = "Decoder setup failed: " + error.message }
        }
    }

    @Synchronized
    private fun decodeFrame(bytes: ByteArray, ptsUs: Long, flags: Int) {
        val activeDecoder = decoder ?: return
        val isKeyFrame = (flags and 1) != 0
        if (needsKeyFrame && !isKeyFrame) return
        try {
            val inputIndex = activeDecoder.dequeueInputBuffer(5000)
            if (inputIndex >= 0) {
                val input = activeDecoder.getInputBuffer(inputIndex)
                if (input == null) {
                    needsKeyFrame = true
                    activeDecoder.queueInputBuffer(inputIndex, 0, 0, ptsUs, 0)
                    return
                }
                input.clear()
                if (bytes.size <= input.remaining()) {
                    input.put(bytes)
                    val codecFlags = if (isKeyFrame) MediaCodec.BUFFER_FLAG_KEY_FRAME else 0
                    activeDecoder.queueInputBuffer(inputIndex, 0, bytes.size, ptsUs, codecFlags)
                    if (isKeyFrame) needsKeyFrame = false
                } else {
                    activeDecoder.queueInputBuffer(inputIndex, 0, 0, ptsUs, 0)
                    needsKeyFrame = true
                }
            } else {
                needsKeyFrame = true
            }
            val info = MediaCodec.BufferInfo()
            while (true) {
                val outputIndex = activeDecoder.dequeueOutputBuffer(info, 0)
                if (outputIndex < 0) break
                activeDecoder.releaseOutputBuffer(outputIndex, true)
            }
        } catch (_: Exception) {
            needsKeyFrame = true
            // Drop a damaged access unit without terminating the receive loop.
        }
    }

    @Synchronized
    private fun releaseDecoder() {
        val active = decoder
        decoder = null
        if (active != null) {
            try { active.stop() } catch (_: Exception) {}
            try { active.release() } catch (_: Exception) {}
        }
    }

    override fun onDestroy() {
        stopReceiver()
        releaseDecoder()
        super.onDestroy()
    }

    companion object {
        private const val MAGIC = 0x41504356
        private const val VERSION = 1
        private const val TYPE_FORMAT = 1
        private const val TYPE_VIDEO = 2
        private const val HEADER_SIZE = 26
        private const val MAX_VIDEO_DIMENSION = 4096
        private const val MAX_PACKET_BYTES = 1174
        private const val MAX_PACKET_COUNT = 4096
        private const val MAX_FRAME_BYTES = 4 * 1024 * 1024
        private const val MAX_IN_FLIGHT_FRAMES = 12
        private const val ASSEMBLY_TIMEOUT_MS = 1500L
    }
}
