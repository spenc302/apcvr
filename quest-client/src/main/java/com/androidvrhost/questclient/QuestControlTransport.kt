package com.androidvrhost.questclient

import android.content.Context
import android.os.Build
import android.os.VibrationEffect
import android.os.Vibrator
import android.os.VibratorManager
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetAddress
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.concurrent.atomic.AtomicInteger

/**
 * Quest -> phone controller telemetry and phone -> Quest haptic commands.
 *
 * Packet format is deliberately separate from the video-fragment protocol:
 * magic, version, type, sequence, monotonic timestamp, button mask,
 * four normalized stick/trigger axes, head orientation and position, and left/right controller poses.
 * The phone listens on video-port + 1; haptics arrive on video-port + 2.
 */
object QuestControlTransport {
    private const val MAGIC = 0x41504349 // APCI
    private const val VERSION = 1
    private const val TYPE_CONTROLLER = 3
    private const val TYPE_HAPTIC = 4
    private const val CONTROL_PACKET_SIZE = 134

    private val sequence = AtomicInteger()
    @Volatile private var target: InetAddress? = null
    @Volatile private var phoneControlPort = 9945
    @Volatile private var running = false
    @Volatile private var hapticSocket: DatagramSocket? = null
    private var hapticThread: Thread? = null
    private var sender: DatagramSocket? = null

    @Synchronized
    fun start(context: Context, phone: InetAddress, videoPort: Int) {
        stop()
        require(videoPort in 1..65533)
        val newSender = DatagramSocket()
        var newHapticSocket: DatagramSocket? = null
        try {
            val active = DatagramSocket(videoPort + 2)
            newHapticSocket = active
            target = phone
            phoneControlPort = videoPort + 1
            sender = newSender
            hapticSocket = active
            running = true
            hapticThread = Thread({
                val bytes = ByteArray(64)
                while (running) {
                    try {
                        val packet = DatagramPacket(bytes, bytes.size)
                        active.receive(packet)
                        if (packet.length < 15) continue
                        val input = ByteBuffer.wrap(packet.data, 0, packet.length)
                            .order(ByteOrder.BIG_ENDIAN)
                        if (input.int != MAGIC || input.get().toInt() != VERSION ||
                            input.get().toInt() != TYPE_HAPTIC) continue
                        val controller = input.get().toInt() and 0xff
                        val amplitude = input.float.coerceIn(0f, 1f)
                        val duration = input.int.coerceIn(1, 1000)
                        if (!QuestOpenXrBridge.queueHaptic(controller, amplitude, duration.toLong())) {
                            vibrate(context, controller, amplitude, duration)
                        }
                    } catch (_: Exception) {
                        if (running) continue
                    }
                }
            }, "APCVR-Quest-Haptics").also { it.start() }
        } catch (error: Exception) {
            running = false
            target = null
            sender = null
            hapticSocket = null
            hapticThread = null
            newSender.close()
            try { newHapticSocket?.close() } catch (_: Exception) {}
            throw error
        }
    }

    @Synchronized
    fun stop() {
        running = false
        hapticSocket?.close()
        hapticSocket = null
        sender?.close()
        sender = null
        hapticThread?.join(250)
        hapticThread = null
        target = null
    }

    fun sendControllerState(
        buttons: Long,
        leftX: Float, leftY: Float,
        rightX: Float, rightY: Float,
        leftTrigger: Float = 0f, rightTrigger: Float = 0f,
        headX: Float = 0f, headY: Float = 0f,
        headZ: Float = 0f, headW: Float = 1f,
        headPosX: Float = 0f, headPosY: Float = 0f, headPosZ: Float = 0f,
        leftPosX: Float = 0f, leftPosY: Float = 0f, leftPosZ: Float = 0f,
        leftQuatX: Float = 0f, leftQuatY: Float = 0f,
        leftQuatZ: Float = 0f, leftQuatW: Float = 1f,
        rightPosX: Float = 0f, rightPosY: Float = 0f, rightPosZ: Float = 0f,
        rightQuatX: Float = 0f, rightQuatY: Float = 0f,
        rightQuatZ: Float = 0f, rightQuatW: Float = 1f
    ) {
        val address = target ?: return
        val socket = sender ?: return
        val packet = ByteBuffer.allocate(CONTROL_PACKET_SIZE)
            .order(ByteOrder.BIG_ENDIAN)
            .putInt(MAGIC)
            .put(VERSION.toByte())
            .put(TYPE_CONTROLLER.toByte())
            .putInt(sequence.getAndIncrement())
            .putLong(android.os.SystemClock.elapsedRealtimeNanos())
            .putLong(buttons)
            .putFloat(leftX.coerceIn(-1f, 1f))
            .putFloat(leftY.coerceIn(-1f, 1f))
            .putFloat(rightX.coerceIn(-1f, 1f))
            .putFloat(rightY.coerceIn(-1f, 1f))
            .putFloat(leftTrigger.coerceIn(0f, 1f))
            .putFloat(rightTrigger.coerceIn(0f, 1f))
            .putFloat(headX).putFloat(headY).putFloat(headZ).putFloat(headW)
            .putFloat(headPosX).putFloat(headPosY).putFloat(headPosZ)
            .putFloat(leftPosX).putFloat(leftPosY).putFloat(leftPosZ)
            .putFloat(leftQuatX).putFloat(leftQuatY).putFloat(leftQuatZ).putFloat(leftQuatW)
            .putFloat(rightPosX).putFloat(rightPosY).putFloat(rightPosZ)
            .putFloat(rightQuatX).putFloat(rightQuatY).putFloat(rightQuatZ).putFloat(rightQuatW)
            .array()
        try {
            socket.send(DatagramPacket(packet, packet.size, address, phoneControlPort))
        } catch (_: Exception) {
            // Controller telemetry is best-effort; the next event sends a fresh state.
        }
    }

    private fun vibrate(context: Context, controller: Int, amplitude: Float, durationMs: Int) {
        val vibrator = if (Build.VERSION.SDK_INT >= 31) {
            context.getSystemService(VibratorManager::class.java)
                ?.defaultVibrator
        } else {
            @Suppress("DEPRECATION")
            context.getSystemService(Context.VIBRATOR_SERVICE) as? Vibrator
        } ?: return
        if (!vibrator.hasVibrator()) return
        val effect = if (Build.VERSION.SDK_INT >= 26) {
            VibrationEffect.createOneShot(
                durationMs.toLong(),
                (amplitude * 255f).toInt().coerceIn(1, 255)
            )
        } else {
            null
        }
        if (effect != null) vibrator.vibrate(effect)
        else {
            @Suppress("DEPRECATION")
            vibrator.vibrate(durationMs.toLong())
        }
    }
}
