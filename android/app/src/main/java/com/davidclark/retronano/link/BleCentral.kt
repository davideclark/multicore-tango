package com.davidclark.retronano.link

import android.Manifest
import android.annotation.SuppressLint
import android.bluetooth.BluetoothAdapter
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothManager
import android.bluetooth.le.ScanCallback
import android.bluetooth.le.ScanFilter
import android.bluetooth.le.ScanResult
import android.bluetooth.le.ScanSettings
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.pm.PackageManager
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.os.ParcelUuid
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import java.util.UUID

/** The Pico's Bluetooth shell service (Nordic UART style), as in the Pico's `rp2040/ble_link.c`. */
object PicoBle {
    val service: UUID = UUID.fromString("6E400001-B5A3-F393-E0A9-E50E24DCCA9E")
    /** Phone -> Pico, write without response. */
    val rx: UUID = UUID.fromString("6E400002-B5A3-F393-E0A9-E50E24DCCA9E")
    /** Pico -> phone, notify. */
    val tx: UUID = UUID.fromString("6E400003-B5A3-F393-E0A9-E50E24DCCA9E")
    val cccd: UUID = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb")

    /** `FF FF 'T' <flags>`: company 0xFFFF, the byte 'T', then flags (bit 0 = named). */
    fun namedFlag(data: ByteArray?): Boolean? {
        if (data == null || data.size < 4) return null
        if (data[0] != 0xFF.toByte() || data[1] != 0xFF.toByte() || data[2] != 'T'.code.toByte()) return null
        return data[3].toInt() and 1 != 0
    }
}

/** A Pico seen in a scan. Android shows Bluetooth addresses, so [id] is the Pico's address (stable). */
data class DiscoveredPico(
    val id: String,
    val name: String?,
    /** Bit 0 of the manufacturer data flags; null when no such data was seen. */
    val isNamed: Boolean?,
    val rssi: Int,
    val lastSeen: Long,
)

enum class BtState { UNKNOWN, OFF, ON, NO_PERMISSION, UNSUPPORTED }

/**
 * Scans for Picos and hands out devices for [BleLink]. Port of ios/RetroNano Link/BLECentral.swift.
 *
 * Unlike iOS the scan keeps running during a session: Android blocks an app that starts scans more than five times in
 * 30 s, which pausing for each batch (a Repeat 10) would do.
 */
@SuppressLint("MissingPermission")
class BleCentral(private val context: Context) {
    var state by mutableStateOf(BtState.UNKNOWN)
        private set
    val picos = mutableStateMapOf<String, DiscoveredPico>()
    var isScanning by mutableStateOf(false)
        private set
    var scanError by mutableStateOf<String?>(null)
        private set

    private val manager = context.getSystemService(Context.BLUETOOTH_SERVICE) as BluetoothManager?
    val adapter: BluetoothAdapter? get() = manager?.adapter
    private val main = Handler(Looper.getMainLooper())
    private var wantScan = false

    companion object {
        /** Picos not heard from for this long drop out of the list. */
        const val FORGET_AFTER_MS = 10_000L

        fun permissions(): Array<String> =
            if (Build.VERSION.SDK_INT >= 31) arrayOf(Manifest.permission.BLUETOOTH_SCAN, Manifest.permission.BLUETOOTH_CONNECT)
            else arrayOf(Manifest.permission.ACCESS_FINE_LOCATION)
    }

    fun hasPermissions() = permissions().all {
        context.checkSelfPermission(it) == PackageManager.PERMISSION_GRANTED
    }

    init {
        context.registerReceiver(object : BroadcastReceiver() {
            override fun onReceive(c: Context, i: Intent) { refreshState(); if (state == BtState.ON) resumeScan() else stopRadio() }
        }, IntentFilter(BluetoothAdapter.ACTION_STATE_CHANGED))
        refreshState()
    }

    fun refreshState() {
        state = when {
            adapter == null || !context.packageManager.hasSystemFeature(PackageManager.FEATURE_BLUETOOTH_LE) -> BtState.UNSUPPORTED
            !hasPermissions() -> BtState.NO_PERMISSION
            adapter?.isEnabled != true -> BtState.OFF
            else -> BtState.ON
        }
    }

    val sortedPicos: List<DiscoveredPico>
        get() = picos.values.sortedWith(compareBy(String.CASE_INSENSITIVE_ORDER) { it.name ?: "~" })

    fun device(address: String): BluetoothDevice? =
        try { adapter?.getRemoteDevice(address) } catch (_: IllegalArgumentException) { null }

    fun startScan() {
        wantScan = true
        resumeScan()
    }

    fun stopScan() {
        wantScan = false
        stopRadio()
    }

    private fun resumeScan() {
        refreshState()
        if (!wantScan || isScanning || state != BtState.ON) return
        val scanner = adapter?.bluetoothLeScanner ?: return
        val filter = ScanFilter.Builder().setServiceUuid(ParcelUuid(PicoBle.service)).build()
        val settings = ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY).build()
        try {
            scanner.startScan(listOf(filter), settings, callback)
            isScanning = true
            scanError = null
            main.postDelayed(pruner, 2000)
        } catch (e: SecurityException) {
            state = BtState.NO_PERMISSION
        }
    }

    private fun stopRadio() {
        if (isScanning) {
            try { adapter?.bluetoothLeScanner?.stopScan(callback) } catch (_: Exception) {}
        }
        isScanning = false
        main.removeCallbacks(pruner)
    }

    private val pruner = object : Runnable {
        override fun run() {
            val cutoff = System.currentTimeMillis() - FORGET_AFTER_MS
            picos.values.filter { it.lastSeen < cutoff }.forEach { picos.remove(it.id) }
            if (isScanning) main.postDelayed(this, 2000)
        }
    }

    private val callback = object : ScanCallback() {
        override fun onScanResult(callbackType: Int, r: ScanResult) {
            main.post { seen(r) }
        }

        override fun onBatchScanResults(results: MutableList<ScanResult>) {
            main.post { results.forEach { seen(it) } }
        }

        override fun onScanFailed(errorCode: Int) {
            main.post {
                isScanning = false
                scanError = when (errorCode) {
                    SCAN_FAILED_APPLICATION_REGISTRATION_FAILED -> "Bluetooth scan refused (scanning too often?): try again in 30 s"
                    else -> "Bluetooth scan failed (code $errorCode)"
                }
            }
        }
    }

    private fun seen(r: ScanResult) {
        val id = r.device.address
        val old = picos[id]
        val rec = r.scanRecord
        var name = rec?.deviceName?.takeIf { it.isNotEmpty() } ?: old?.name
        if (name == null) name = try { r.device.name?.takeIf { it.isNotEmpty() } } catch (_: SecurityException) { null }
        val mfr = rec?.getManufacturerSpecificData(0xFFFF)?.let { byteArrayOf(0xFF.toByte(), 0xFF.toByte()) + it }
        val named = PicoBle.namedFlag(mfr) ?: old?.isNamed
        val now = System.currentTimeMillis()
        // a scan result comes many times a second: redraw only for a change worth showing
        if (old != null && old.name == name && old.isNamed == named && kotlin.math.abs(old.rssi - r.rssi) < 3 &&
            now - old.lastSeen < 1000) return
        picos[id] = DiscoveredPico(id, name, named, r.rssi, now)
    }
}
