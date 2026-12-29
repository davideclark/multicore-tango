package com.davidclark.retronano.ui

import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.davidclark.retronano.RetroNanoApp
import com.davidclark.retronano.link.BatchResult
import com.davidclark.retronano.link.LinkMode
import com.davidclark.retronano.play.PicoSetup
import com.davidclark.retronano.play.Steps
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

/** Runs [commands] on the system (Bluetooth first: a WiFi change would cut a WiFi link); the reply lines, or why not. */
private suspend fun RetroNanoApp.shellLines(systemId: String, commands: List<String>, timeoutMs: Long = 10_000): Pair<List<List<String>>?, String?> {
    val r: BatchResult = connector.run(systemId, commands, LinkMode.AUTO, timeoutMs = timeoutMs).result
    if (r.failure != null && r.replies.size < commands.size) return null to (r.failure?.description ?: "no answer")
    r.replies.firstOrNull { Steps.failed(it) }?.let { return null to it.lines.joinToString(" ") }
    return r.replies.map { it.lines } to null
}

/** The Pico's own WiFi (as the web launcher's WiFi page): what it is on, its saved networks (connect, forget), and
 *  a scan to join a new one. Changes go Bluetooth first, as they may cut the Pico off the WiFi for a moment. */
@Composable
fun PicoWifiScreen(app: RetroNanoApp, systemId: String, onBack: () -> Unit) {
    var status by remember { mutableStateOf<PicoSetup.WifiStatus?>(null) }
    var saved by remember { mutableStateOf<List<PicoSetup.Saved>>(emptyList()) }
    var found by remember { mutableStateOf<List<PicoSetup.Found>?>(null) }
    var selected by remember { mutableStateOf<String?>(null) }
    var busy by remember { mutableStateOf<String?>(null) }
    var message by remember { mutableStateOf<Pair<String, Boolean>?>(null) }      // text, is a problem
    var joinSsid by remember { mutableStateOf<String?>(null) }                     // asking for a password
    var password by remember { mutableStateOf("") }
    var armed by remember { mutableStateOf<String?>(null) }                        // Forget pressed once

    suspend fun read() {
        val (r, why) = app.shellLines(systemId, listOf("wifi status", "wifi list"))
        if (r == null) { message = "Could not read the Pico's WiFi: $why" to true; return }
        status = PicoSetup.status(r[0]); saved = PicoSetup.saved(r[1])
    }
    fun act(what: String, cmd: String, shown: String = cmd) {
        busy = what; message = null; armed = null
        app.scope.launch {
            // a join tries a network that does not answer three times, 25 s each, then goes back to the old one
            val (r, why) = app.shellLines(systemId, listOf(cmd), timeoutMs = 130_000)
            message = if (r == null) "$what: ${why?.replace(cmd, shown)}" to true
                else "$what: ${r[0].joinToString(" ").replace(cmd, shown).ifEmpty { "done" }}" to false
            delay(1500)
            read()
            busy = null
        }
    }
    LaunchedEffect(Unit) { busy = "Reading the Pico's WiFi..."; read(); busy = null }

    AmigaPage("Pico WiFi", onBack) { pad ->
        Column(Modifier.fillMaxSize().padding(pad).verticalScroll(rememberScrollState()).padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(14.dp)) {
            Panel("Now") {
                val s = status
                Text(when {
                    s == null -> "..."
                    s.connected -> "On ${s.ssid}" + (if (s.ip.isNotEmpty()) "  ·  ${s.ip}" else "") + (s.rssi?.let { "  ·  $it dBm" } ?: "")
                    else -> s.text.ifEmpty { "Not connected" }
                }, color = Theme.text, fontWeight = FontWeight.SemiBold)
            }
            busy?.let { Busy(it) }
            message?.let { (m, bad) -> Caption(m, if (bad) Theme.warn else Theme.text) }
            Panel("Saved networks") {
                if (saved.isEmpty()) Caption("None.")
                for (n in saved) {
                    Text((if (n.connected) "✓ " else "    ") + n.ssid + if (n.noPassword) "  (no password)" else "",
                        color = if (selected == n.ssid) Theme.accent else Theme.text, fontSize = 16.sp,
                        modifier = Modifier.fillMaxWidth().clickable { selected = if (selected == n.ssid) null else n.ssid; armed = null }
                            .padding(vertical = 8.dp))
                }
                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    val sel = selected
                    AmigaButton(if (sel != null) "Connect $sel" else "Connect the strongest", {
                        act(if (sel != null) "Connect $sel" else "Connect", "wifi connect" + (sel?.let { " " + PicoSetup.quote(it) } ?: ""))
                    }, compact = true, enabled = busy == null)
                    if (sel != null) AmigaButton(if (armed == sel) "Sure? Forget" else "Forget", {
                        if (armed != sel) armed = sel else act("Forget $sel", "wifi forget ${PicoSetup.quote(sel)}")
                    }, compact = true, enabled = busy == null)
                }
                Caption("Tap a network to choose it. The Pico moves to it; the phone may lose it for a moment.")
            }
            Panel("Other networks") {
                AmigaButton(if (found == null) "Scan" else "Scan again", {
                    busy = "Scanning (up to 25 s)..."; message = null
                    app.scope.launch {
                        val (r, why) = app.shellLines(systemId, listOf("wifi scan"), timeoutMs = 30_000)
                        if (r == null) message = "Scan failed: $why" to true else found = PicoSetup.scan(r[0])
                        busy = null
                    }
                }, compact = true, enabled = busy == null)
                found?.let { list ->
                    if (list.isEmpty()) Caption("Nothing found.")
                    for (f in list) {
                        Text("${f.ssid}   ${f.rssi} dBm  ·  ${f.security}" + if (f.saved) "  ·  saved" else "",
                            color = Theme.text, fontSize = 15.sp,
                            modifier = Modifier.fillMaxWidth().clickable {
                                if (f.saved) act("Connect ${f.ssid}", "wifi connect ${PicoSetup.quote(f.ssid)}")
                                else { joinSsid = f.ssid; password = "" }
                            }.padding(vertical = 8.dp))
                    }
                }
                AmigaButton("Other network...", { joinSsid = ""; password = "" }, compact = true, enabled = busy == null)
                joinSsid?.let { j ->
                    var ssid by remember(j) { mutableStateOf(j) }
                    OutlinedTextField(ssid, { ssid = it }, Modifier.fillMaxWidth(), label = { Text("Network name") },
                        singleLine = true, colors = searchColors())
                    OutlinedTextField(password, { password = it }, Modifier.fillMaxWidth(), label = { Text("Password (8-63 characters)") },
                        singleLine = true, colors = searchColors(), visualTransformation = PasswordVisualTransformation(),
                        keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Password))
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        AmigaButton("Join", {
                            val n = ssid.trim()
                            if (n.isEmpty()) message = "The network's name" to true
                            else if (!PicoSetup.goodPassword(password)) message = "Password: 8 to 63 characters" to true
                            else {
                                val cmd = "wifi join ${PicoSetup.quote(n)} ${PicoSetup.quote(password)}"
                                joinSsid = null
                                act("Join $n", cmd, shown = "wifi join ${PicoSetup.quote(n)} \"********\"")   // never show it
                                password = ""
                            }
                        }, primary = true, compact = true, enabled = busy == null)
                        AmigaButton("Cancel", { joinSsid = null; password = "" }, compact = true)
                    }
                    Caption("The Pico tries it (up to about a minute); if it does not answer, it goes back to the one before.")
                }
            }
        }
    }
}

/** The controllers on the Pico (as the web launcher's Controllers page): USB and Bluetooth pads, Scan to pair a new
 *  Bluetooth one (put it in pairing mode first), Disconnect. The button mapping per game is on each title's Controls. */
@Composable
fun PadsScreen(app: RetroNanoApp, systemId: String, onBack: () -> Unit) {
    var pads by remember { mutableStateOf<List<PicoSetup.Pad>?>(null) }
    var scanning by remember { mutableStateOf(false) }
    var busy by remember { mutableStateOf<String?>(null) }
    var message by remember { mutableStateOf<Pair<String, Boolean>?>(null) }
    var armed by remember { mutableStateOf<String?>(null) }

    suspend fun read() {
        val (r, why) = app.shellLines(systemId, listOf("bt list"))
        if (r == null) { message = "Could not read the controllers: $why" to true; return }
        if (message?.first?.startsWith("Could not read") == true) message = null
        val (p, s) = PicoSetup.pads(r[0]); pads = p; scanning = s
    }
    LaunchedEffect(Unit) {
        busy = "Reading the controllers..."; read(); busy = null
        while (true) { delay(if (scanning) 3000 else 5000); if (busy == null) read() }     // a pad comes, goes or charges, as on the screens
    }

    AmigaPage("Controllers", onBack) { pad ->
        Column(Modifier.fillMaxSize().padding(pad).verticalScroll(rememberScrollState()).padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(14.dp)) {
            busy?.let { Busy(it) }
            message?.let { (m, bad) -> Caption(m, if (bad) Theme.warn else Theme.text) }
            Panel("On the Pico") {
                val list = pads
                if (list != null && list.isEmpty()) Caption("None.")
                for (p in list.orEmpty()) {
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        Column(Modifier.weight(1f)) {
                            Text(p.name.ifEmpty { p.id }, color = Theme.text, fontWeight = FontWeight.SemiBold)
                            Caption(listOfNotNull(if (p.bluetooth) "Bluetooth" else "USB", p.address,
                                p.battery?.let { "battery $it%" }, p.battery?.let { PicoSetup.power(p.power) }, if (p.connected) "connected" else "not connected").joinToString("  ·  "))
                        }
                        if (p.bluetooth) AmigaButton(if (armed == p.id) "Sure?" else "Disconnect", {
                            if (armed != p.id) armed = p.id
                            else {
                                armed = null; busy = "Disconnecting ${p.name}..."
                                app.scope.launch {
                                    val (r, why) = app.shellLines(systemId, listOf("bt disconnect ${p.id}"))
                                    message = if (r == null) "Disconnect failed: $why" to true else "Disconnected ${p.name}" to false
                                    read(); busy = null
                                }
                            }
                        }, compact = true, enabled = busy == null)
                    }
                }
            }
            if (scanning) Busy("Looking for a Bluetooth controller in pairing mode...")
            AmigaButton("Scan for a Bluetooth controller", {
                busy = "Starting the scan..."; message = null
                app.scope.launch {
                    val (r, why) = app.shellLines(systemId, listOf("bt scan"))
                    if (r == null) message = "Scan failed: $why" to true
                    read(); busy = null
                }
            }, Modifier.fillMaxWidth(), compact = true, enabled = busy == null && !scanning)
            Caption("Put the controller in pairing mode first (a PS4 pad: hold Share and PS until the light flashes). " +
                "USB controllers and the mouse are plugged into the Pico and need nothing here.")
        }
    }
}
