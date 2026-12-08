package com.androidvrhost.questclient

import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioTrack
import android.media.MediaCodec
import android.media.MediaFormat
import android.os.SystemClock
import android.util.Log
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetSocketAddress
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.LinkedHashMap
import kotlin.concurrent.thread

/** Receives AAC audio packets and plays decoded PCM through AudioTrack. */
object QuestAudioReceiver {
    private const val TAG = "QuestAudioReceiver"
    private const val MAGIC = 0x41504356
    private const val VERSION = 1
    private const val TYPE_FORMAT = 1
    private const val TYPE_AUDIO = 2
    private const val HEADER_SIZE = 26
    private const val MAX_PACKET_BYTES = 1174
    private const val MAX_PACKET_COUNT = 256
    private const val MAX_FRAME_BYTES = 256 * 1024
    private const val MAX_IN_FLIGHT = 24
    private const val STALE_MS = 1000L

    private data class AudioFormatData(
        val sampleRate: Int,
        val channels: Int,
        val csd0: ByteArray
    )

    private class Assembly(val type: Int, val ptsUs: Long, val count: Int) {
        val parts = arrayOfNulls<ByteArray>(count)
        var total = 0
        var received = 0
        var updated = SystemClock.elapsedRealtime()

        fun add(index: Int, bytes: ByteArray): ByteArray? {
            if (index !in parts.indices || parts[index] != null ||
                bytes.size > MAX_FRAME_BYTES - total) return null
            parts[index] = bytes
            total += bytes.size
            received++
            updated = SystemClock.elapsedRealtime()
            if (received != count) return null
            val result = ByteArray(total)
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
    @Volatile private var running = false
    @Volatile private var socket: DatagramSocket? = null
    @Volatile private var decoder: MediaCodec? = null
    @Volatile private var audioTrack: AudioTrack? = null
    private var receiverThread: Thread? = null

    @Synchronized
    fun start(port: Int = 9947): Boolean {
        stop()
        if (port !in 1..65535) return false
        return try {
            val active = DatagramSocket(null).apply {
                reuseAddress = true
                bind(InetSocketAddress(port))
                soTimeout = 1000
            }
            socket = active
            running = true
            receiverThread = thread(name = "APCVR-Quest-Audio", isDaemon = true) {
                receiveLoop(active)
            }
            true
        } catch (error: Exception) {
            Log.e(TAG, "Could not bind Quest audio port $port", error)
            stop()
            false
        }
    }

    @Synchronized
    fun stop() {
        running = false
        socket?.close()
        socket = null
        receiverThread?.let { if (it !== Thread.currentThread()) it.join(500) }
        receiverThread = null
        synchronized(assemblies) { assemblies.clear() }
        releaseAudio()
    }

    private fun receiveLoop(active: DatagramSocket) {
        val buffer = ByteArray(1200)
        while (running) {
            try {
                val packet = DatagramPacket(buffer, buffer.size)
                active.receive(packet)
                handlePacket(packet.data, packet.length)
            } catch (_: java.net.SocketTimeoutException) {
                expireAssemblies()
            } catch (error: Exception) {
                if (running) Log.w(TAG, "Audio receive error", error)
            }
        }
        active.close()
    }

    private fun handlePacket(data: ByteArray, length: Int) {
        if (length < HEADER_SIZE) return
        val header = ByteBuffer.wrap(data, 0, length).order(ByteOrder.BIG_ENDIAN)
        if (header.int != MAGIC ||
            (header.get().toInt() and 0xff) != VERSION) return
        val type = header.get().toInt() and 0xff
        header.get()
        header.get()
        val frameId = header.int
        val ptsUs = header.long
        val index = header.short.toInt() and 0xffff
        val count = header.short.toInt() and 0xffff
        val payloadSize = header.short.toInt() and 0xffff
        if ((type != TYPE_FORMAT && type != TYPE_AUDIO) ||
            count !in 1..MAX_PACKET_COUNT || index >= count ||
            payloadSize != length - HEADER_SIZE || payloadSize > MAX_PACKET_BYTES) return

        val payload = data.copyOfRange(HEADER_SIZE, HEADER_SIZE + payloadSize)
        val complete = synchronized(assemblies) {
            val assembly = assemblies.getOrPut(frameId) { Assembly(type, ptsUs, count) }
            if (assembly.type != type || assembly.count != count || assembly.ptsUs != ptsUs) {
                assemblies.remove(frameId)
                return
            }
            val assembled = assembly.add(index, payload)
            if (assembled != null) assemblies.remove(frameId)
            while (assemblies.size > MAX_IN_FLIGHT) {
                val iterator = assemblies.entries.iterator()
                if (iterator.hasNext()) { iterator.next(); iterator.remove() }
            }
            assembled
        } ?: return

        if (type == TYPE_FORMAT) {
            parseFormat(complete)?.let(::configureDecoder)
        } else {
            decode(complete, ptsUs)
        }
    }

    private fun parseFormat(payload: ByteArray): AudioFormatData? {
        return try {
            val input = ByteBuffer.wrap(payload).order(ByteOrder.BIG_ENDIAN)
            val rate = input.int
            val channels = input.int
            val csdSize = input.int
            if (rate !in 8000..192000 || channels !in 1..2 ||
                csdSize < 0 || csdSize > input.remaining()) return null
            val csd = ByteArray(csdSize).also { input.get(it) }
            AudioFormatData(rate, channels, csd)
        } catch (_: Exception) {
            null
        }
    }

    @Synchronized
    private fun configureDecoder(format: AudioFormatData) {
        releaseAudio()
        try {
            val mediaFormat = MediaFormat.createAudioFormat(
                MediaFormat.MIMETYPE_AUDIO_AAC, format.sampleRate, format.channels
            )
            if (format.csd0.isNotEmpty()) {
                mediaFormat.setByteBuffer("csd-0", ByteBuffer.wrap(format.csd0))
            }
            val newDecoder = MediaCodec.createDecoderByType(MediaFormat.MIMETYPE_AUDIO_AAC)
            decoder = newDecoder
            newDecoder.configure(mediaFormat, null, null, 0)
            newDecoder.start()
            val channelMask = if (format.channels == 1) {
                AudioFormat.CHANNEL_OUT_MONO
            } else {
                AudioFormat.CHANNEL_OUT_STEREO
            }
            val minimum = AudioTrack.getMinBufferSize(
                format.sampleRate, channelMask, AudioFormat.ENCODING_PCM_16BIT
            )
            require(minimum > 0) { "AudioTrack rejected the decoded audio format" }
            val track = AudioTrack.Builder()
                .setAudioAttributes(
                    AudioAttributes.Builder()
                        .setUsage(AudioAttributes.USAGE_GAME)
                        .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                        .build()
                )
                .setAudioFormat(
                    AudioFormat.Builder()
                        .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                        .setSampleRate(format.sampleRate)
                        .setChannelMask(channelMask)
                        .build()
                )
                .setBufferSizeInBytes(minimum * 3)
                .setTransferMode(AudioTrack.MODE_STREAM)
                .build()
            audioTrack = track
            track.play()
        } catch (error: Exception) {
            Log.e(TAG, "AAC decoder setup failed", error)
            releaseAudio()
        }
    }

    @Synchronized
    private fun decode(bytes: ByteArray, ptsUs: Long) {
        val active = decoder ?: return
        try {
            val inputIndex = active.dequeueInputBuffer(5000)
            if (inputIndex >= 0) {
                val input = active.getInputBuffer(inputIndex)
                if (input != null && bytes.size <= input.remaining()) {
                    input.clear()
                    input.put(bytes)
                    active.queueInputBuffer(inputIndex, 0, bytes.size, ptsUs, 0)
                } else {
                    active.queueInputBuffer(inputIndex, 0, 0, ptsUs, 0)
                }
            }
            val info = MediaCodec.BufferInfo()
            while (true) {
                val outputIndex = active.dequeueOutputBuffer(info, 0)
                if (outputIndex < 0) break
                try {
                    val output = active.getOutputBuffer(outputIndex)
                    if (output != null && info.size > 0) {
                        val pcm = ByteArray(info.size)
                        output.position(info.offset)
                        output.limit(info.offset + info.size)
                        output.get(pcm)
                        audioTrack?.write(pcm, 0, pcm.size, AudioTrack.WRITE_NON_BLOCKING)
                    }
                } finally {
                    active.releaseOutputBuffer(outputIndex, false)
                }
            }
        } catch (error: Exception) {
            Log.w(TAG, "Dropping an AAC access unit", error)
        }
    }

    private fun expireAssemblies() {
        synchronized(assemblies) {
            val iterator = assemblies.entries.iterator()
            val now = SystemClock.elapsedRealtime()
            while (iterator.hasNext()) {
                if (now - iterator.next().value.updated > STALE_MS) iterator.remove()
            }
        }
    }

    @Synchronized
    private fun releaseAudio() {
        val activeDecoder = decoder
        decoder = null
        if (activeDecoder != null) {
            try { activeDecoder.stop() } catch (_: Exception) {}
            try { activeDecoder.release() } catch (_: Exception) {}
        }
        val track = audioTrack
        audioTrack = null
        if (track != null) {
            try { track.pause() } catch (_: Exception) {}
            try { track.flush() } catch (_: Exception) {}
            try { track.stop() } catch (_: Exception) {}
            track.release()
        }
    }
}
