package com.example.xlightbox

import java.io.ByteArrayOutputStream
import java.io.IOException
import java.util.UUID

/** Pure codec; no Bluetooth or Android dependencies. Never split a UTF-8 String by characters. */
object XlightboxBleProtocol {
    val SERVICE: UUID = UUID.fromString("67d4c100-8c7a-4b75-9f55-23d61482a001")
    val COMMAND: UUID = UUID.fromString("67d4c101-8c7a-4b75-9f55-23d61482a001")
    val RESPONSE: UUID = UUID.fromString("67d4c102-8c7a-4b75-9f55-23d61482a001")
    val CCCD: UUID = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb")

    fun frames(body: ByteArray, id: Int, mtu: Int): List<ByteArray> {
        require(body.size in 1..2048 && id in 1..65535 && mtu >= 23)
        val payload = minOf(mtu - 3, 244) - 6
        return body.asList().chunked(payload).mapIndexed { sequence, chunk ->
            val last = (sequence + 1) * payload >= body.size
            val flags = (if (sequence == 0) 1 else 0) or (if (last) 2 else 0)
            byteArrayOf(1, flags.toByte(), id.toByte(), (id shr 8).toByte(),
                sequence.toByte(), (sequence shr 8).toByte()) + chunk.toByteArray()
        }
    }

    class Receiver(private val id: Int) {
        private val bytes = ByteArrayOutputStream()
        private var sequence = 0
        private var complete = false
        fun accept(frame: ByteArray): ByteArray? {
            fun u16(offset: Int) = (frame[offset].toInt() and 255) or
                ((frame[offset + 1].toInt() and 255) shl 8)
            if (complete || frame.size !in 7..244 || frame[0].toInt() != 1)
                throw IOException("Invalid BLE frame")
            val flags = frame[1].toInt() and 255
            if (flags and 252 != 0 || u16(2) != id || u16(4) != sequence ||
                (flags and 1 != 0) != (sequence == 0) || bytes.size() + frame.size - 6 > 2048)
                throw IOException("BLE response ID/order/length mismatch")
            bytes.write(frame, 6, frame.size - 6)
            sequence++
            complete = flags and 2 != 0
            return if (complete) bytes.toByteArray() else null
        }
    }
}
