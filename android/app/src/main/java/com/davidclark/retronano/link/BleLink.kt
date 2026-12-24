package com.davidclark.retronano.link

import android.annotation.SuppressLint
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothGatt
import android.bluetooth.BluetoothGattCallback
import android.bluetooth.BluetoothGattCharacteristic
import android.bluetooth.BluetoothGattDescriptor
import android.bluetooth.BluetoothProfile
import android.content.Context
import android.os.Build
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.delay
import kotlinx.coroutines.withTimeoutOrNull

/**
 * The Pico's shell over Bluetooth LE. Port of ios/RetroNano Link/BLELink.swift.
 *
 * One run = connect, ask for a bigger MTU, discover, subscribe to TX, wait for the banner's prompt, then for each
 * command write `command\r\n` to RX (without response, chunked to the MTU) and read TX up to the first prompt, then
 * disconnect and close. A command is never resent.
 */
@SuppressLint("MissingPermission")
class BleLink(private val context: Context, private val central: BleCentral, val address: String) : PicoLink {
    companion object {
        /** A normal connect takes about 0.5 s. While another client holds the Pico's one Bluetooth link it does not
         *  advertise and the connect waits; this bounds that wait. */
        const val CONNECT_TIMEOUT_MS = 4000L
        const val SETUP_TIMEOUT_MS = 5000L
        const val BANNER_TIMEOUT_MS = 3000L   // the screens' value
        const val DISCONNECT_TIMEOUT_MS = 3000L

        fun describe(s: BtState) = when (s) {
            BtState.OFF -> "Bluetooth is off"
            BtState.NO_PERMISSION -> "Multicore is not allowed to use Bluetooth (Settings > Apps > Multicore > Permissions)"
            BtState.UNSUPPORTED -> "this device has no Bluetooth LE"
            BtState.ON -> "on"
            BtState.UNKNOWN -> "not ready yet"
        }
    }

    private sealed class Ev {
        data class Conn(val connected: Boolean, val status: Int) : Ev()
        data class Mtu(val mtu: Int, val status: Int) : Ev()
        data class Services(val status: Int) : Ev()
        data class DescWritten(val status: Int) : Ev()
        data class CharWritten(val status: Int) : Ev()
        data object Data : Ev()
    }

    private val events = Channel<Ev>(Channel.UNLIMITED)
    private val buffer = ByteBuffer()
    private var running = false
    @Volatile private var connected = false
    @Volatile private var disconnecting = false

    private val callback = object : BluetoothGattCallback() {
        override fun onConnectionStateChange(g: BluetoothGatt, status: Int, newState: Int) {
            connected = newState == BluetoothProfile.STATE_CONNECTED
            events.trySend(Ev.Conn(newState == BluetoothProfile.STATE_CONNECTED, status))
        }
        override fun onMtuChanged(g: BluetoothGatt, mtu: Int, status: Int) { events.trySend(Ev.Mtu(mtu, status)) }
        override fun onServicesDiscovered(g: BluetoothGatt, status: Int) { events.trySend(Ev.Services(status)) }
        override fun onDescriptorWrite(g: BluetoothGatt, d: BluetoothGattDescriptor, status: Int) {
            events.trySend(Ev.DescWritten(status))
        }
        override fun onCharacteristicWrite(g: BluetoothGatt, c: BluetoothGattCharacteristic, status: Int) {
            events.trySend(Ev.CharWritten(status))
        }
        override fun onCharacteristicChanged(g: BluetoothGatt, c: BluetoothGattCharacteristic, value: ByteArray) {
            if (c.uuid == PicoBle.tx) { buffer.append(value); events.trySend(Ev.Data) }
        }
        @Deprecated("Android 12 and older")
        override fun onCharacteristicChanged(g: BluetoothGatt, c: BluetoothGattCharacteristic) {
            @Suppress("DEPRECATION") val v = c.value ?: return
            if (c.uuid == PicoBle.tx) { buffer.append(v); events.trySend(Ev.Data) }
        }
    }

    /** Waits for the event [pick] accepts; a dropped link fails it (unless we are disconnecting). */
    private suspend fun <T> await(timeoutMs: Long, onTimeout: () -> LinkError, pick: (Ev) -> T?): T {
        return withTimeoutOrNull(timeoutMs) {
            while (true) {
                val e = events.receive()
                if (e is Ev.Conn && !e.connected && !disconnecting) {
                    throw LinkFail(LinkError.Disconnected("disconnected (status ${e.status})"))
                }
                pick(e)?.let { return@withTimeoutOrNull it }
            }
            @Suppress("UNREACHABLE_CODE") null
        } ?: throw LinkFail(onTimeout())
    }

    private suspend fun readToPrompt(timeoutMs: Long, prompts: Int = 1, onTimeout: () -> LinkError): String {
        buffer.beforePrompt(prompts)?.let { return it }
        return await(timeoutMs, onTimeout) { e -> if (e is Ev.Data) buffer.beforePrompt(prompts) else null }
    }

    override suspend fun run(commands: List<String>, timeoutMs: Long, stopWhen: ((CommandReply) -> Boolean)?): BatchResult {
        val result = BatchResult(link = LinkKind.BLUETOOTH)
        if (running) { result.failure = LinkError.Busy; return result }
        central.refreshState()
        if (central.state != BtState.ON) {
            result.failure = LinkError.BluetoothUnavailable(describe(central.state)); return result
        }
        val device: BluetoothDevice = central.device(address)
            ?: run { result.failure = LinkError.ConnectFailed("not a Bluetooth address: $address"); return result }
        running = true
        result.target = central.picos[address]?.name ?: address
        buffer.clear()
        var gatt: BluetoothGatt? = null
        try {
            // Connect and set up. Failures up to here are connection failures (safe to retry).
            var mtu = 23
            val t0 = System.currentTimeMillis()
            try {
                gatt = device.connectGatt(context, false, callback, BluetoothDevice.TRANSPORT_LE)
                    ?: throw LinkFail(LinkError.ConnectFailed("Android refused the connection"))
                await(CONNECT_TIMEOUT_MS, {
                    LinkError.ConnectFailed("no answer within ${CONNECT_TIMEOUT_MS / 1000} s (out of range, or another client has the link)", noAnswer = true)
                }) { e ->
                    if (e is Ev.Conn && e.connected) {
                        if (e.status != BluetoothGatt.GATT_SUCCESS) throw LinkFail(LinkError.ConnectFailed("status ${e.status}"))
                        true
                    } else null
                }
                result.connectMs = System.currentTimeMillis() - t0
                if (gatt.requestMtu(185)) {
                    // a Pico that does not answer keeps the default
                    mtu = try {
                        await(SETUP_TIMEOUT_MS, { LinkError.ServiceNotFound }) { e ->
                            if (e is Ev.Mtu) (if (e.status == BluetoothGatt.GATT_SUCCESS) e.mtu else 23) else null
                        }
                    } catch (f: LinkFail) {
                        if (f.error is LinkError.Disconnected) throw f
                        23
                    }
                }
                if (!gatt.discoverServices()) throw LinkFail(LinkError.ServiceNotFound)
                await(SETUP_TIMEOUT_MS, { LinkError.ServiceNotFound }) { e -> if (e is Ev.Services) e else null }
                val service = gatt.getService(PicoBle.service) ?: throw LinkFail(LinkError.ServiceNotFound)
                val rx = service.getCharacteristic(PicoBle.rx) ?: throw LinkFail(LinkError.ServiceNotFound)
                val tx = service.getCharacteristic(PicoBle.tx) ?: throw LinkFail(LinkError.ServiceNotFound)
                gatt.setCharacteristicNotification(tx, true)
                val cccd = tx.getDescriptor(PicoBle.cccd) ?: throw LinkFail(LinkError.ServiceNotFound)
                writeDescriptor(gatt, cccd, BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE)
                await(SETUP_TIMEOUT_MS, { LinkError.ServiceNotFound }) { e ->
                    if (e is Ev.DescWritten) {
                        if (e.status != BluetoothGatt.GATT_SUCCESS) throw LinkFail(LinkError.ConnectFailed("subscribe failed (status ${e.status})"))
                        true
                    } else null
                }
                val banner = readToPrompt(BANNER_TIMEOUT_MS) { LinkError.NoBanner }
                result.banner = ShellReply.lines(banner, null)

                // Commands: each written once.
                for (command in commands) {
                    val pause = pauseMillis(command)
                    if (pause != null) { delay(pause); continue }
                    val started = System.currentTimeMillis()
                    buffer.clear()   // debug-log lines that came after the last prompt
                    write(gatt, rx, (command + "\r\n").toByteArray(Charsets.UTF_8), mtu - 3) { result.sentAny = true }
                    val text = readToPrompt(timeoutMs, groupSize(command)) {
                        LinkError.NoPrompt(command, ShellReply.lines(buffer.text(), command).joinToString(" | "))
                    }
                    val reply = CommandReply(command, ShellReply.lines(text, command), System.currentTimeMillis() - started)
                    result.replies.add(reply)
                    if (stopWhen?.invoke(reply) == true) break
                }
            } catch (f: LinkFail) {
                result.failure = f.error
            } catch (e: SecurityException) {
                result.failure = LinkError.BluetoothUnavailable(describe(BtState.NO_PERMISSION))
            }
            return result
        } finally {
            gatt?.let { disconnect(it) }
            running = false
        }
    }

    /** Writes in chunks of the MTU; Android allows one write in flight, so each waits for its callback. */
    private suspend fun write(gatt: BluetoothGatt, rx: BluetoothGattCharacteristic, data: ByteArray, chunk: Int,
                              sent: () -> Unit) {
        val size = chunk.coerceAtLeast(20)
        var i = 0
        while (i < data.size) {
            val part = data.copyOfRange(i, minOf(i + size, data.size))
            var ok = false
            for (attempt in 0 until 20) {   // the stack can be busy with the last chunk for a moment
                ok = if (Build.VERSION.SDK_INT >= 33) {
                    gatt.writeCharacteristic(rx, part, BluetoothGattCharacteristic.WRITE_TYPE_NO_RESPONSE) == 0
                } else {
                    @Suppress("DEPRECATION")
                    run { rx.writeType = BluetoothGattCharacteristic.WRITE_TYPE_NO_RESPONSE; rx.value = part; gatt.writeCharacteristic(rx) }
                }
                if (ok) break
                delay(10)
            }
            if (!ok) throw LinkFail(LinkError.Disconnected("could not write to the Pico"))
            sent()
            await(SETUP_TIMEOUT_MS, { LinkError.Disconnected("write not confirmed") }) { e -> if (e is Ev.CharWritten) true else null }
            i += part.size
        }
    }

    private fun writeDescriptor(gatt: BluetoothGatt, d: BluetoothGattDescriptor, value: ByteArray) {
        val ok = if (Build.VERSION.SDK_INT >= 33) gatt.writeDescriptor(d, value) == 0
        else @Suppress("DEPRECATION") run { d.value = value; gatt.writeDescriptor(d) }
        if (!ok) throw LinkFail(LinkError.ServiceNotFound)
    }

    private suspend fun disconnect(gatt: BluetoothGatt) {
        disconnecting = true
        try {
            gatt.disconnect()
            // a connect that never came up gets no "disconnected" either: waiting for it cost 3 s a try
            if (connected) withTimeoutOrNull(DISCONNECT_TIMEOUT_MS) {
                while (true) { val e = events.receive(); if (e is Ev.Conn && !e.connected) break }
            }
        } catch (_: Exception) {
        } finally {
            try { gatt.close() } catch (_: Exception) {}
            disconnecting = false
        }
    }
}
