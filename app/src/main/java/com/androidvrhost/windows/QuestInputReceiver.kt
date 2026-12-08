package com.androidvrhost.windows

import android.util.Log
import android.os.SystemClock
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetSocketAddress
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.concurrent.atomic.AtomicBoolean

data class QuestControllerState(
    val sequence: Int,
    val timestampNanos: Long,
    val receivedAtElapsedRealtimeMs: Long,
    val buttons: Long,
    val leftX: Float,
    val leftY: Float,
    val rightX: Float,
    val rightY: Float,
    val leftTrigger: Float,
    val rightTrigger: Float,
    val headX: Float,
    val headY: Float,
    val headZ: Float,
    val headW: Float,
    val headPosX: Float, val headPosY: Float, val headPosZ: Float,
    val leftPosX: Float, val leftPosY: Float, val leftPosZ: Float,
    val leftQuatX: Float, val leftQuatY: Float, val leftQuatZ: Float, val leftQuatW: Float,
    val rightPosX: Float, val rightPosY: Float, val rightPosZ: Float,
    val rightQuatX: Float, val rightQuatY: Float, val rightQuatZ: Float, val rightQuatW: Float
)

{
    fun toNativeArray(): FloatArray = floatArrayOf(
        buttons.toFloat(),
        leftX, leftY, rightX, rightY, leftTrigger, rightTrigger,
        headX, headY, headZ, headW,
        headPosX, headPosY, headPosZ,
        leftPosX, leftPosY, leftPosZ,
        leftQuatX, leftQuatY, leftQuatZ, leftQuatW,
        rightPosX, rightPosY, rightPosZ,
        rightQuatX, rightQuatY, rightQuatZ, rightQuatW,
        receivedAtElapsedRealtimeMs.toFloat()
    )
}

/** Receives Quest headset/controller telemetry for the JNI bridge and Wine XInput adapter. */
object QuestInputReceiver {
    private const val TAG = "QuestInputReceiver"
    private const val MAGIC = 0x41504349
    private const val VERSION = 1
    private const val TYPE_CONTROLLER = 3
    private const val PACKET_SIZE = 134

    private val running = AtomicBoolean(false)
    @Volatile private var socket: DatagramSocket? = null
    private var receiverThread: Thread? = null
    @Volatile var latestState: QuestControllerState? = null
        private set
    @Volatile var onState: ((QuestControllerState) -> Unit)? = null

    @Synchronized
    fun start(port: Int = 9945): Boolean {
        stop()
        if (port !in 1..65535) return false
        return try {
            val active = DatagramSocket(null).apply {
                reuseAddress = true
                bind(InetSocketAddress(port))
                soTimeout = 1000
            }
            socket = active
            latestState = null
            running.set(true)
            receiverThread = Thread({ receiveLoop(active) }, "APCVR-Quest-Input")
                .also { it.start() }
            true
        } catch (error: Exception) {
            Log.e(TAG, "Could not bind Quest input UDP port $port", error)
            stop()
            false
        }
    }

    @Synchronized
    fun stop() {
        running.set(false)
        socket?.close()
        socket = null
        val worker = receiverThread
        receiverThread = null
        if (worker != null && worker !== Thread.currentThread()) {
            try { worker.join(500) } catch (_: InterruptedException) {
                Thread.currentThread().interrupt()
            }
        }
    }

    private fun receiveLoop(active: DatagramSocket) {
        val bytes = ByteArray(160)
        while (running.get()) {
            try {
                val packet = DatagramPacket(bytes, bytes.size)
                active.receive(packet)
                if (packet.length != PACKET_SIZE) continue
                val input = ByteBuffer.wrap(packet.data, 0, packet.length)
                    .order(ByteOrder.BIG_ENDIAN)
                if (input.int != MAGIC ||
                    (input.get().toInt() and 0xff) != VERSION ||
                    (input.get().toInt() and 0xff) != TYPE_CONTROLLER) continue
                val state = QuestControllerState(
                    sequence = input.int,
                    timestampNanos = input.long,
                    receivedAtElapsedRealtimeMs = SystemClock.elapsedRealtime(),
                    buttons = input.long,
                    leftX = input.float.coerceIn(-1f, 1f),
                    leftY = input.float.coerceIn(-1f, 1f),
                    rightX = input.float.coerceIn(-1f, 1f),
                    rightY = input.float.coerceIn(-1f, 1f),
                    leftTrigger = input.float.coerceIn(0f, 1f),
                    rightTrigger = input.float.coerceIn(0f, 1f),
                    headX = input.float,
                    headY = input.float,
                    headZ = input.float,
                    headW = input.float,
                    headPosX = input.float, headPosY = input.float, headPosZ = input.float,
                    leftPosX = input.float, leftPosY = input.float, leftPosZ = input.float,
                    leftQuatX = input.float, leftQuatY = input.float,
                    leftQuatZ = input.float, leftQuatW = input.float,
                    rightPosX = input.float, rightPosY = input.float, rightPosZ = input.float,
                    rightQuatX = input.float, rightQuatY = input.float,
                    rightQuatZ = input.float, rightQuatW = input.float
                )
                latestState = state
                onState?.invoke(state)
            } catch (_: java.net.SocketTimeoutException) {
                Unit
            } catch (error: Exception) {
                if (running.get()) Log.w(TAG, "Quest input receive failed", error)
            }
        }
    }
}
