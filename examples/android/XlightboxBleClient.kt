package com.example.xlightbox

import android.annotation.SuppressLint
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothGatt
import android.bluetooth.BluetoothGattCallback
import android.bluetooth.BluetoothGattCharacteristic
import android.bluetooth.BluetoothGattDescriptor
import android.bluetooth.BluetoothProfile
import android.bluetooth.BluetoothStatusCodes
import android.content.Context
import android.os.Build
import java.io.IOException
import java.util.concurrent.atomic.AtomicBoolean
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.delay
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withTimeout
import org.json.JSONObject

class XlightboxBleException(val status: Int, val response: JSONObject) :
    IOException("Xlightbox BLE $status: ${response.optJSONObject("error")?.optString("message")}")

/** Android API 23+, compileSdk 33+. Caller obtains permissions before connecting.
 * One request at a time. Timeout/cancellation closes the session: reconnect and GET state.
 * Does not automatically replay mutations. Call close() when the control session ends.
 */
@SuppressLint("MissingPermission")
class XlightboxBleClient private constructor() : AutoCloseable {
    private data class Event(val kind: String, val status: Int, val value: Int = 0)
    private val events = Channel<Event>(16)
    private val incoming = Channel<ByteArray>(256)
    private val closed = AtomicBoolean(false)
    private val mutex = Mutex()
    private var gatt: BluetoothGatt? = null
    private lateinit var command: BluetoothGattCharacteristic
    private var mtu = 23
    private var nextId = 1

    companion object {
        suspend fun connect(context: Context, device: BluetoothDevice): XlightboxBleClient {
            val client = XlightboxBleClient()
            try {
                withTimeout(60000) { client.initialize(context.applicationContext, device) }
                return client
            } catch (error: Throwable) {
                client.close()
                throw error
            }
        }
    }

    private fun event(kind: String, status: Int, value: Int = 0) {
        if (!events.trySend(Event(kind, status, value)).isSuccess) close()
    }

    private val callbacks = object : BluetoothGattCallback() {
        override fun onConnectionStateChange(g: BluetoothGatt, status: Int, newState: Int) {
            if (status == BluetoothGatt.GATT_SUCCESS && newState == BluetoothProfile.STATE_CONNECTED)
                event("connected", status)
            else if (newState == BluetoothProfile.STATE_DISCONNECTED || status != BluetoothGatt.GATT_SUCCESS)
                close()
        }
        override fun onServicesDiscovered(g: BluetoothGatt, status: Int) { event("services", status) }
        override fun onMtuChanged(g: BluetoothGatt, value: Int, status: Int) { event("mtu", status, value) }
        override fun onDescriptorWrite(g: BluetoothGatt, d: BluetoothGattDescriptor, status: Int) {
            if (d.uuid == XlightboxBleProtocol.CCCD) event("descriptor", status)
        }
        override fun onCharacteristicWrite(g: BluetoothGatt, c: BluetoothGattCharacteristic, status: Int) {
            if (c.uuid == XlightboxBleProtocol.COMMAND) event("write", status)
        }
        override fun onCharacteristicChanged(g: BluetoothGatt, c: BluetoothGattCharacteristic, value: ByteArray) {
            if (c.uuid == XlightboxBleProtocol.RESPONSE && !incoming.trySend(value.copyOf()).isSuccess) close()
        }
        @Suppress("DEPRECATION")
        override fun onCharacteristicChanged(g: BluetoothGatt, c: BluetoothGattCharacteristic) {
            // Android 13+ invokes the overload with its immutable value argument.
            if (Build.VERSION.SDK_INT < 33) onCharacteristicChanged(g, c, c.value ?: byteArrayOf())
        }
    }

    private suspend fun await(kind: String): Event = withTimeout(15000) {
        val result = events.receive()
        if (result.kind != kind || result.status != BluetoothGatt.GATT_SUCCESS)
            throw IOException("GATT $kind failed: ${result.kind}/${result.status}")
        result
    }

    private suspend fun initialize(context: Context, device: BluetoothDevice) {
        gatt = device.connectGatt(context, false, callbacks, BluetoothDevice.TRANSPORT_LE)
            ?: throw IOException("connectGatt failed")
        // A callback can arrive before connectGatt returns.
        if (closed.get()) { gatt?.close(); throw IOException("Connection closed") }
        await("connected")
        if (device.bondState == BluetoothDevice.BOND_NONE) device.createBond()
        var bondingSeen = device.bondState == BluetoothDevice.BOND_BONDING
        withTimeout(45000) {
            while (device.bondState != BluetoothDevice.BOND_BONDED) {
                if (closed.get()) throw IOException("Disconnected during pairing")
                val state = device.bondState
                if (bondingSeen && state == BluetoothDevice.BOND_NONE) throw IOException("Pairing denied or failed")
                bondingSeen = bondingSeen || state == BluetoothDevice.BOND_BONDING
                delay(100)
            }
        }
        val connection = checkNotNull(gatt)
        if (!connection.discoverServices()) throw IOException("discoverServices failed")
        await("services")
        val service = connection.getService(XlightboxBleProtocol.SERVICE)
            ?: throw IOException("Xlightbox service missing; firmware 2.1.0+ required")
        command = service.getCharacteristic(XlightboxBleProtocol.COMMAND)
            ?: throw IOException("Command characteristic missing")
        val response = service.getCharacteristic(XlightboxBleProtocol.RESPONSE)
            ?: throw IOException("Response characteristic missing")
        // Optional negotiation. The protocol also works with the default MTU of 23.
        if (connection.requestMtu(247)) {
            val result = withTimeout(15000) { events.receive() }
            if (result.kind != "mtu") throw IOException("Unexpected GATT event")
            if (result.status == BluetoothGatt.GATT_SUCCESS) mtu = result.value.coerceAtLeast(23)
        }
        if (!connection.setCharacteristicNotification(response, true)) throw IOException("Subscription setup failed")
        val cccd = response.getDescriptor(XlightboxBleProtocol.CCCD)
            ?: throw IOException("Response CCCD missing")
        val enabled = BluetoothGattDescriptor.ENABLE_INDICATION_VALUE
        val accepted = if (Build.VERSION.SDK_INT >= 33) {
            connection.writeDescriptor(cccd, enabled) == BluetoothStatusCodes.SUCCESS
        } else {
            @Suppress("DEPRECATION")
            cccd.value = enabled
            @Suppress("DEPRECATION")
            connection.writeDescriptor(cccd)
        }
        if (!accepted) throw IOException("CCCD write rejected")
        await("descriptor")
        // A secured GATT write plus a valid response verifies encryption is ready.
        info()
    }

    suspend fun info(): JSONObject = request(JSONObject().put("op", "info"))
    suspend fun state(): JSONObject = request(JSONObject().put("op", "get"))
    suspend fun save(): JSONObject = request(JSONObject().put("op", "save"))
    /** fields uses exactly the same schema as POST /api/v1/state. */
    suspend fun update(fields: JSONObject): JSONObject = request(JSONObject().put("op", "set").put("state", fields))

    private suspend fun request(body: JSONObject): JSONObject = mutex.withLock {
        if (closed.get()) throw IOException("BLE session closed; reconnect")
        if (nextId > 65535) { close(); throw IOException("Reconnect before request ID wraps") }
        val id = nextId++
        // Validate locally before touching the link. Complete envelope limit is 2048 bytes.
        val packets = XlightboxBleProtocol.frames(body.toString().toByteArray(Charsets.UTF_8), id, mtu)
        try {
            val reply = withTimeout(30000) {
                val connection = gatt ?: throw IOException("Disconnected")
                for (packet in packets) {
                    val accepted = if (Build.VERSION.SDK_INT >= 33) {
                        connection.writeCharacteristic(command, packet, BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT) ==
                            BluetoothStatusCodes.SUCCESS
                    } else {
                        command.writeType = BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT
                        @Suppress("DEPRECATION")
                        command.value = packet
                        @Suppress("DEPRECATION")
                        connection.writeCharacteristic(command)
                    }
                    if (!accepted) throw IOException("Command write rejected")
                    await("write") // ATT acknowledgment is not the application result.
                }
                val receiver = XlightboxBleProtocol.Receiver(id)
                var message: ByteArray? = null
                while (message == null) message = receiver.accept(incoming.receive())
                JSONObject(String(message, Charsets.UTF_8))
            }
            val status = reply.getInt("status")
            val result = reply.getJSONObject("body")
            if (status != 200) throw XlightboxBleException(status, result)
            result
        } catch (error: XlightboxBleException) {
            throw error // Valid application errors leave the transport synchronized.
        } catch (error: Throwable) {
            close() // Prevent a late callback/fragment satisfying a later operation.
            throw error
        }
    }

    override fun close() {
        if (!closed.compareAndSet(false, true)) return
        val error = IOException("BLE session closed")
        events.close(error); incoming.close(error)
        val connection = gatt
        try { connection?.disconnect() } catch (_: SecurityException) { }
        try { connection?.close() } catch (_: SecurityException) { }
    }
}
