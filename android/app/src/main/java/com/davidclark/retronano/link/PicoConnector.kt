package com.davidclark.retronano.link

import android.content.Context
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import com.davidclark.retronano.model.SystemStore
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.withContext

enum class LinkMode(val label: String) { AUTO("Auto"), BLUETOOTH("Bluetooth"), WIFI("WiFi") }

/**
 * Runs a batch on a system over the right link: the screens' "auto" rule (`esp32p4/main/pico.c`).
 * Port of ios/RetroNano Link/PicoConnector.swift.
 *
 * * Bluetooth first, unless it failed for this system in the last 60 s.
 * * A Bluetooth connect that fails before anything was sent is tried again, up to 3 times, 0.5 s apart.
 * * Then WiFi (telnet): the last reported address first, then `<host>.local`; again only while nothing was sent.
 * * Once a command may have reached the Pico, nothing is resent and no other link is tried.
 * * While this phone copies lists or pictures from the board ([copying]), WiFi goes first: the Pico has one radio for both,
 *   and a copy at full speed leaves Bluetooth no answer (2026-12-24: nine tries in a row), while telnet answers in 0.1 s.
 * * No answer at all to a Bluetooth connect, and WiFi known: WiFi next, instead of two more waits.
 * * While the Pico's shell is busy with another client, it waits and tries again for up to 20 s.
 */
class PicoConnector(private val context: Context, val central: BleCentral, val store: SystemStore) {
    /** What the batch in progress is doing, for the screen. */
    var activity by mutableStateOf<String?>(null)
        private set

    /** Set by the app: this phone is copying from that system's card. */
    var copying: (String) -> Boolean = { false }

    private val bleFailedAt = mutableMapOf<String, Long>()

    companion object {
        const val BLE_RETRY_AFTER_MS = 60_000L
        const val BLE_CONNECT_TRIES = 3
        const val BUSY_WAIT_MS = 20_000L
    }

    /** The board restarted on purpose (another machine): a Bluetooth failure meanwhile says nothing about the next try. */
    fun tryBluetoothAgain(systemId: String) { bleFailedAt.remove(systemId) }

    /** Every attempt made, for the screen (the last one is the result). */
    data class Outcome(val result: BatchResult, val attempts: List<String>)

    private class Attempt(val result: BatchResult, val attempts: List<String>, val sawBusy: Boolean = false)

    suspend fun run(systemId: String, commands: List<String>, mode: LinkMode = LinkMode.AUTO, timeoutMs: Long = 8000,
                    stopWhen: ((CommandReply) -> Boolean)? = null): Outcome = withContext(Dispatchers.Main) {
        try {
            val deadline = System.currentTimeMillis() + BUSY_WAIT_MS
            val attempts = mutableListOf<String>()
            var round = 0
            while (true) {
                round++
                val o = attemptOnce(systemId, commands, mode, timeoutMs, stopWhen, round)
                attempts += o.attempts
                if (!(o.sawBusy && o.result.isConnectionFailure)) return@withContext Outcome(o.result, attempts)
                if (System.currentTimeMillis() >= deadline) {
                    attempts += "Gave up: the Pico was busy for ${BUSY_WAIT_MS / 1000} s"
                    o.result.failure = LinkError.PicoBusy((BUSY_WAIT_MS / 1000).toInt())
                    return@withContext Outcome(o.result, attempts)
                }
                activity = "Pico busy with another client, waiting..."
                delay(1000)
            }
            @Suppress("UNREACHABLE_CODE") error("unreachable")
        } finally {
            activity = null
        }
    }

    /** One pass of the auto rule. Nothing is retried here once a command has been written. */
    private suspend fun attemptOnce(systemId: String, commands: List<String>, mode: LinkMode, timeoutMs: Long,
                                    stopWhen: ((CommandReply) -> Boolean)?, round: Int): Attempt {
        val system = store.system(systemId)
            ?: return Attempt(BatchResult(failure = LinkError.ConnectFailed("unknown system")), emptyList())
        val tag = if (round > 1) " (round $round)" else ""
        val attempts = mutableListOf<String>()
        var last: BatchResult? = null

        central.refreshState()
        val bleUsable = system.bleId != null && central.state == BtState.ON
        val bleRecentlyFailed = bleFailedAt[systemId]?.let { System.currentTimeMillis() - it < BLE_RETRY_AFTER_MS } ?: false
        val tryBle = when (mode) {
            LinkMode.BLUETOOTH -> true
            LinkMode.WIFI -> false
            LinkMode.AUTO -> bleUsable && !bleRecentlyFailed
        }
        if (mode == LinkMode.AUTO && bleUsable && bleRecentlyFailed && round == 1) {
            attempts += "Bluetooth skipped: it failed less than ${BLE_RETRY_AFTER_MS / 1000} s ago"
        }

        if (mode == LinkMode.AUTO && copying(systemId)) {
            val r = overWifi(systemId, commands, timeoutMs, stopWhen, round, tag, attempts)
            if (r != null && (!r.result.isConnectionFailure || r.sawBusy || !tryBle)) return r
        }

        if (tryBle) {
            val bleId = system.bleId ?: return Attempt(
                BatchResult(link = LinkKind.BLUETOOTH, failure = LinkError.ConnectFailed("this system has not been seen over Bluetooth")),
                attempts)
            for (attempt in 1..BLE_CONNECT_TRIES) {
                activity = if (round > 1) "Pico busy, trying Bluetooth again..." else "Bluetooth, try $attempt..."
                val r = BleLink(context, central, bleId).run(commands, timeoutMs, stopWhen)
                last = r
                if (!r.isConnectionFailure) {
                    bleFailedAt.remove(systemId)
                    attempts += "Bluetooth$tag: ${if (r.failure == null) "ok" else "failed after sending"}"
                    store.learn(systemId, r)
                    return Attempt(r, attempts)
                }
                if (r.isPicoBusy) {
                    // Bluetooth works; the shell is taken (a telnet client has it). Telnet would be busy too.
                    attempts += "Bluetooth$tag: connected, the Pico is busy with another client"
                    bleFailedAt.remove(systemId)
                    return Attempt(r, attempts, sawBusy = true)
                }
                attempts += "Bluetooth try $attempt$tag: ${r.failure!!.description}"
                if (r.failure is LinkError.BluetoothUnavailable) break
                if (mode == LinkMode.AUTO && r.noAnswer && !store.system(systemId)?.telnetHosts.isNullOrEmpty()) break
                if (attempt < BLE_CONNECT_TRIES) delay(500)
            }
            if (mode == LinkMode.BLUETOOTH) return Attempt(last!!, attempts)
            bleFailedAt[systemId] = System.currentTimeMillis()
        }

        val w = overWifi(systemId, commands, timeoutMs, stopWhen, round, tag, attempts)
        if (w == null) {
            attempts += "WiFi: no address or hostname known yet"
            return Attempt(last ?: BatchResult(link = LinkKind.WIFI, failure = LinkError.NoAddress), attempts)
        }
        // neither answers: the next batch may try Bluetooth again
        if (w.result.isConnectionFailure && !w.sawBusy) bleFailedAt.remove(systemId)
        return w
    }

    /** Null: no address known. */
    private suspend fun overWifi(systemId: String, commands: List<String>, timeoutMs: Long, stopWhen: ((CommandReply) -> Boolean)?,
                                 round: Int, tag: String, attempts: MutableList<String>): Attempt? {
        val hosts = store.system(systemId)?.telnetHosts ?: emptyList()
        if (hosts.isEmpty()) return null
        var last: BatchResult? = null
        var sawBusy = false
        for (host in hosts) {
            activity = if (round > 1) "Pico busy, trying WiFi again..." else "WiFi, $host..."
            val r = TelnetLink(host).run(commands, timeoutMs, stopWhen)
            last = r
            if (!r.isConnectionFailure) {
                attempts += "WiFi $host$tag: ${if (r.failure == null) "ok" else "failed after sending"}"
                store.learn(systemId, r)
                return Attempt(r, attempts)
            }
            attempts += "WiFi $host$tag: ${r.failure!!.description}"
            // Accepted but no banner, or refused: another client has the Pico's one telnet session.
            if (r.isPicoBusy || TelnetLink.isRefused(r.failure)) { sawBusy = true; break }
        }
        return Attempt(last!!, attempts, sawBusy)
    }
}
