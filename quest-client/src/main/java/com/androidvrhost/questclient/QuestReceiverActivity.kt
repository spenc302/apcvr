package com.androidvrhost.questclient

import android.app.Activity
import android.media.MediaCodec
import android.media.MediaFormat
import android.os.Bundle
import android.os.SystemClock
import android.os.Handler
import android.os.Looper
import android.hardware.Sensor
import android.hardware.SensorEvent
import android.hardware.SensorEventListener
import android.hardware.SensorManager
import android.view.Surface
import android.view.KeyEvent
import android.view.MotionEvent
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

class QuestReceiverActivity : Activity(), SurfaceHolder.Callback, SensorEventListener {
    private lateinit var status: TextView
    private lateinit var videoSurface: SurfaceView
    private lateinit var portInput: EditText
    @Volatile private var receiverPort = 9944

    @Volatile private var running = false
    @Volatile private var outputSurface: Surface? = null
    @Volatile private var xrOutputSurface: Surface? = null
    @Volatile private var decoder: MediaCodec? = null
    @Volatile private var decoderSurface: Surface? = null
    @Volatile private var activeVideoFormat: VideoFormat? = null
    @Volatile private var pendingFormat: VideoFormat? = null
    @Volatile private var needsKeyFrame = true
    private var receiverThread: Thread? = null
    private var openXrAttempted = false
    @Volatile private var activityResumed = false
    private var socket: DatagramSocket? = null
    private lateinit var sensorManager: SensorManager
    private var rotationSensor: Sensor? = null
    @Volatile private var headX = 0f
    @Volatile private var headY = 0f
    @Volatile private var headZ = 0f
    @Volatile private var headW = 1f
    @Volatile private var headPosX = 0f
    @Volatile private var headPosY = 0f
    @Volatile private var headPosZ = 0f
    @Volatile private var phoneAddress: InetAddress? = null
    @Volatile private var controlStarted = false
    @Volatile private var controllerButtons = 0L
    @Volatile private var leftX = 0f
    @Volatile private var leftY = 0f
    @Volatile private var rightX = 0f
    @Volatile private var rightY = 0f
    @Volatile private var leftTrigger = 0f
    @Volatile private var rightTrigger = 0f
    @Volatile private var leftPosX = 0f
    @Volatile private var leftPosY = 0f
    @Volatile private var leftPosZ = 0f
    @Volatile private var leftQuatX = 0f
    @Volatile private var leftQuatY = 0f
    @Volatile private var leftQuatZ = 0f
    @Volatile private var leftQuatW = 1f
    @Volatile private var rightPosX = 0f
    @Volatile private var rightPosY = 0f
    @Volatile private var rightPosZ = 0f
    @Volatile private var rightQuatX = 0f
    @Volatile private var rightQuatY = 0f
    @Volatile private var rightQuatZ = 0f
    @Volatile private var rightQuatW = 1f
    private val xrInputHandler = Handler(Looper.getMainLooper())
    private val xrInputPoller = object : Runnable {
        override fun run() {
            val state = QuestOpenXrBridge.pollControllerState()
            if (state.size >= 28) {
                controllerButtons = state[0].toLong()
                leftX = state[1]; leftY = state[2]
                rightX = state[3]; rightY = state[4]
                leftTrigger = state[5]; rightTrigger = state[6]
                headX = state[7]; headY = state[8]; headZ = state[9]; headW = state[10]
                headPosX = state[11]; headPosY = state[12]; headPosZ = state[13]
                leftPosX = state[14]; leftPosY = state[15]; leftPosZ = state[16]
                leftQuatX = state[17]; leftQuatY = state[18]
                leftQuatZ = state[19]; leftQuatW = state[20]
                rightPosX = state[21]; rightPosY = state[22]; rightPosZ = state[23]
                rightQuatX = state[24]; rightQuatY = state[25]
                rightQuatZ = state[26]; rightQuatW = state[27]
                sendControllerState()
            }
            if (activityResumed) xrInputHandler.postDelayed(this, 16)
        }
    }

    private data class VideoFormat(
        val width: Int,
        val height: Int,
        val csd0: ByteArray,
        val csd1: ByteArray,
        val stereoSideBySide: Boolean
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
        sensorManager = getSystemService(SENSOR_SERVICE) as SensorManager
        rotationSensor = sensorManager.getDefaultSensor(Sensor.TYPE_GAME_ROTATION_VECTOR)
            ?: sensorManager.getDefaultSensor(Sensor.TYPE_ROTATION_VECTOR)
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
                    if (selectedPort == null || selectedPort !in 1..65532) {
                        status.text = "Enter a video UDP port from 1 to 65532."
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

    override fun onResume() {
        super.onResume()
        activityResumed = true
        if (!openXrAttempted) {
            openXrAttempted = true
            Thread {
                val xrStatus = QuestOpenXrBridge.initialize(this)
                pendingFormat?.let { QuestOpenXrBridge.setStereoSideBySide(it.stereoSideBySide) }
                runOnUiThread {
                    if (::status.isInitialized) {
                        status.text = xrStatus + " OpenXR compositor is ready; true game stereo still requires the phone-side Windows OpenXR runtime and SBS producer."
                    }
                }
            }.start()
        }
        rotationSensor?.let {
            sensorManager.registerListener(this, it, SensorManager.SENSOR_DELAY_GAME)
        }
        xrInputHandler.removeCallbacks(xrInputPoller)
        xrInputHandler.post(xrInputPoller)
    }

    override fun onPause() {
        activityResumed = false
        sensorManager.unregisterListener(this)
        xrInputHandler.removeCallbacks(xrInputPoller)
        super.onPause()
    }

    override fun onSensorChanged(event: SensorEvent) {
        if (event.sensor.type != Sensor.TYPE_GAME_ROTATION_VECTOR &&
            event.sensor.type != Sensor.TYPE_ROTATION_VECTOR) return
        val quaternion = FloatArray(4)
        SensorManager.getQuaternionFromVector(quaternion, event.values)
        headW = quaternion[0]
        headX = quaternion[1]
        headY = quaternion[2]
        headZ = quaternion[3]
        sendControllerState()
    }

    override fun onAccuracyChanged(sensor: Sensor?, accuracy: Int) = Unit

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
        pendingFormat?.let { configureDecoder(it, xrOutputSurface ?: holder.surface) }
        startReceiver()
    }


    /** Called from the OpenXR render thread when its external-texture decoder Surface is ready. */
    fun onOpenXrVideoSurfaceReady(surface: Surface) {
        runOnUiThread {
            if (isFinishing || isDestroyed) return@runOnUiThread
            xrOutputSurface = surface
            pendingFormat?.let {
                QuestOpenXrBridge.setVideoSurfaceSize(it.width, it.height)
                configureDecoder(it, surface)
            }
            status.text = "OpenXR video surface ready. Mono mirror is supported; side-by-side stereo is split per eye when announced by the phone."
        }
    }

    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) = Unit

    override fun surfaceDestroyed(holder: SurfaceHolder) {
        stopReceiver()
        outputSurface = null
        releaseDecoder()
    }


    override fun onGenericMotionEvent(event: MotionEvent): Boolean {
        if (event.source and android.view.InputDevice.SOURCE_JOYSTICK != 0 &&
            event.action == MotionEvent.ACTION_MOVE) {
            leftX = event.getAxisValue(MotionEvent.AXIS_X)
            leftY = event.getAxisValue(MotionEvent.AXIS_Y)
            rightX = event.getAxisValue(MotionEvent.AXIS_Z)
            rightY = event.getAxisValue(MotionEvent.AXIS_RZ)
            leftTrigger = event.getAxisValue(MotionEvent.AXIS_LTRIGGER)
            rightTrigger = event.getAxisValue(MotionEvent.AXIS_RTRIGGER)
            sendControllerState()
            return true
        }
        return super.onGenericMotionEvent(event)
    }

    override fun onKeyDown(keyCode: Int, event: KeyEvent): Boolean {
        val bit = controllerButtonBit(keyCode) ?: return super.onKeyDown(keyCode, event)
        controllerButtons = controllerButtons or bit
        sendControllerState()
        return true
    }

    override fun onKeyUp(keyCode: Int, event: KeyEvent): Boolean {
        val bit = controllerButtonBit(keyCode) ?: return super.onKeyUp(keyCode, event)
        controllerButtons = controllerButtons and bit.inv()
        sendControllerState()
        return true
    }

    private fun controllerButtonBit(keyCode: Int): Long? = when (keyCode) {
        KeyEvent.KEYCODE_BUTTON_A -> 1L shl 0
        KeyEvent.KEYCODE_BUTTON_B -> 1L shl 1
        KeyEvent.KEYCODE_BUTTON_X -> 1L shl 2
        KeyEvent.KEYCODE_BUTTON_Y -> 1L shl 3
        KeyEvent.KEYCODE_BUTTON_L1 -> 1L shl 4
        KeyEvent.KEYCODE_BUTTON_R1 -> 1L shl 5
        KeyEvent.KEYCODE_BUTTON_START -> 1L shl 6
        KeyEvent.KEYCODE_BUTTON_THUMBL -> 1L shl 7
        KeyEvent.KEYCODE_BUTTON_THUMBR -> 1L shl 8
        KeyEvent.KEYCODE_BUTTON_SELECT -> 1L shl 9
        KeyEvent.KEYCODE_DPAD_UP -> 1L shl 10
        KeyEvent.KEYCODE_DPAD_DOWN -> 1L shl 11
        KeyEvent.KEYCODE_DPAD_LEFT -> 1L shl 12
        KeyEvent.KEYCODE_DPAD_RIGHT -> 1L shl 13
        else -> null
    }

    private fun sendControllerState() {
        QuestControlTransport.sendControllerState(
            controllerButtons, leftX, leftY, rightX, rightY,
            leftTrigger, rightTrigger, headX, headY, headZ, headW,
            headPosX, headPosY, headPosZ,
            leftPosX, leftPosY, leftPosZ, leftQuatX, leftQuatY, leftQuatZ, leftQuatW,
            rightPosX, rightPosY, rightPosZ, rightQuatX, rightQuatY, rightQuatZ, rightQuatW
        )
    }

    private fun startReceiver() {
        if (running) return
        running = true
        QuestAudioReceiver.start(receiverPort + 3)
        receiverThread = Thread({ receiveLoop() }, "APCVR-Quest-UDP").also { it.start() }
    }

    private fun stopReceiver() {
        running = false
        socket?.close()
        socket = null
        phoneAddress = null
        controlStarted = false
        QuestControlTransport.stop()
        QuestAudioReceiver.stop()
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
            QuestAudioReceiver.stop()
            QuestControlTransport.stop()
            controlStarted = false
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
                if (packet.address != phoneAddress || !controlStarted) {
                    phoneAddress = packet.address
                    try {
                        QuestControlTransport.start(this, packet.address, receiverPort)
                        controlStarted = true
                        runOnUiThread { status.text = "Phone connected: ${packet.address.hostAddress}. Video UDP $receiverPort; controller uplink ${receiverPort + 1}." }
                    } catch (error: Exception) {
                        controlStarted = false
                        runOnUiThread { status.text = "Control channel unavailable: " + error.message }
                    }
                }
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
            parseFormat(complete.second, assembly.flags)?.let { format ->
                pendingFormat = format
                QuestOpenXrBridge.setStereoSideBySide(format.stereoSideBySide)
                QuestOpenXrBridge.setVideoSurfaceSize(format.width, format.height)
                (xrOutputSurface ?: outputSurface)?.let { configureDecoder(format, it) }
            }
        } else if (complete.third == TYPE_VIDEO) {
            decodeFrame(complete.second, assembly.ptsUs, assembly.flags)
        }
    }

    private fun parseFormat(bytes: ByteArray, flags: Int): VideoFormat? {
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
            VideoFormat(width, height, csd0, csd1, (flags and FORMAT_FLAG_STEREO_SBS) != 0)
        } catch (_: Exception) {
            null
        }
    }

    @Synchronized
    private fun configureDecoder(format: VideoFormat, surface: Surface) {
        val current = activeVideoFormat
        if (decoder != null && decoderSurface === surface && current != null &&
            current.width == format.width && current.height == format.height &&
            current.stereoSideBySide == format.stereoSideBySide &&
            current.csd0.contentEquals(format.csd0) &&
            current.csd1.contentEquals(format.csd1)) return
        releaseDecoder()
        var candidateDecoder: MediaCodec? = null
        try {
            val mediaFormat = MediaFormat.createVideoFormat(
                MediaFormat.MIMETYPE_VIDEO_AVC, format.width, format.height
            )
            if (format.csd0.isNotEmpty()) mediaFormat.setByteBuffer("csd-0", ByteBuffer.wrap(format.csd0))
            if (format.csd1.isNotEmpty()) mediaFormat.setByteBuffer("csd-1", ByteBuffer.wrap(format.csd1))
            val newDecoder = MediaCodec.createDecoderByType(MediaFormat.MIMETYPE_VIDEO_AVC)
            candidateDecoder = newDecoder
            newDecoder.configure(mediaFormat, surface, null, 0)
            newDecoder.start()
            decoder = newDecoder
            candidateDecoder = null
            decoderSurface = surface
            activeVideoFormat = format
            needsKeyFrame = true
            runOnUiThread {
                status.text = if (format.stereoSideBySide) {
                    "Receiving side-by-side stereo " + format.width + "×" + format.height + " from phone"
                } else {
                    "Receiving mono mirror " + format.width + "×" + format.height + " from phone"
                }
            }
        } catch (error: Exception) {
            try { candidateDecoder?.stop() } catch (_: Exception) {}
            try { candidateDecoder?.release() } catch (_: Exception) {}
            decoderSurface = null
            activeVideoFormat = null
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
        decoderSurface = null
        activeVideoFormat = null
        if (active != null) {
            try { active.stop() } catch (_: Exception) {}
            try { active.release() } catch (_: Exception) {}
        }
    }

    override fun onDestroy() {
        stopReceiver()
        releaseDecoder()
        QuestOpenXrBridge.shutdown()
        xrOutputSurface = null
        super.onDestroy()
    }

    companion object {
        private const val MAGIC = 0x41504356
        private const val VERSION = 1
        private const val TYPE_FORMAT = 1
        private const val TYPE_VIDEO = 2
        private const val FORMAT_FLAG_STEREO_SBS = 1
        private const val HEADER_SIZE = 26
        private const val MAX_VIDEO_DIMENSION = 4096
        private const val MAX_PACKET_BYTES = 1174
        private const val MAX_PACKET_COUNT = 4096
        private const val MAX_FRAME_BYTES = 4 * 1024 * 1024
        private const val MAX_IN_FLIGHT_FRAMES = 12
        private const val ASSEMBLY_TIMEOUT_MS = 1500L
    }
}
