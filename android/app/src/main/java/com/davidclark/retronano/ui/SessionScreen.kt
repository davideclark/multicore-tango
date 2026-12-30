package com.davidclark.retronano.ui

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.davidclark.retronano.Nav
import com.davidclark.retronano.RetroNanoApp
import com.davidclark.retronano.link.LinkMode
import com.davidclark.retronano.link.PicoConnector
import com.davidclark.retronano.play.ConnectorShell
import com.davidclark.retronano.play.PlayTitle
import com.davidclark.retronano.play.StepLog
import com.davidclark.retronano.play.Steps
import kotlinx.coroutines.launch

/** Runs `version`, `name` and `wifi status` on one system over the chosen link and shows each reply with its time.
 *  "Repeat 10" runs the batch ten times in a row, to see how the link behaves while a screen or the PC launcher is
 *  busy with the same Pico. Port of ios/RetroNano Views/SessionView.swift. */
@Composable
fun SessionScreen(app: RetroNanoApp, nav: Nav, systemId: String, onBack: () -> Unit) {
    val commands = listOf("version", "name", "wifi status")
    /** The fixed test title (games/1534 in web/esp32-ids.json). */
    val testTitle = PlayTitle(title = "Pang", section = "games", entry = 1534, disks = listOf("Games/P/Pang.adf"))
    val system = app.store.system(systemId)
    var mode by remember { mutableStateOf(LinkMode.AUTO) }
    var outcome by remember { mutableStateOf<PicoConnector.Outcome?>(null) }
    var totalMs by remember { mutableStateOf<Long?>(null) }
    var running by remember { mutableStateOf(false) }
    var repeatLog by remember { mutableStateOf<List<String>>(emptyList()) }
    var repeatTimes by remember { mutableStateOf<List<Long>>(emptyList()) }
    var repeatOk by remember { mutableStateOf(0) }
    var playLog by remember { mutableStateOf<StepLog?>(null) }
    var playMs by remember { mutableStateOf<Long?>(null) }

    fun runOnce() {
        running = true; repeatLog = emptyList()
        app.scope.launch {
            val t = System.currentTimeMillis()
            outcome = app.connector.run(systemId, commands, mode)
            totalMs = System.currentTimeMillis() - t
            running = false
        }
    }

    fun runRepeated(n: Int) {
        running = true; repeatLog = emptyList(); repeatTimes = emptyList(); repeatOk = 0
        app.scope.launch {
            for (i in 1..n) {
                val t = System.currentTimeMillis()
                val o = app.connector.run(systemId, commands, mode)
                val dt = System.currentTimeMillis() - t
                outcome = o; totalMs = dt
                val ok = o.result.failure == null
                if (ok) { repeatOk++; repeatTimes = repeatTimes + dt }
                val note = o.result.failure?.description ?: if (o.attempts.size > 1) o.attempts.dropLast(1).joinToString("; ") else ""
                repeatLog = repeatLog + "%2d %s %-9s %5d ms  %s".format(i, if (ok) "✓" else "✗", o.result.link?.label ?: "-", dt, note)
                // A failure after a command was sent stops the run: nothing is resent.
                if (!ok && o.result.sentAny) break
            }
            running = false
        }
    }

    LaunchedEffect(Unit) { if (outcome == null) runOnce() }

    AmigaPage("Link test", onBack) { pad ->
        Column(Modifier.fillMaxSize().padding(pad).verticalScroll(rememberScrollState()).padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(14.dp)) {
            Panel {
                Segmented(LinkMode.entries.map { it to it.label }, mode, enabled = !running) { mode = it }
                Labeled("WiFi", system?.telnetHosts?.joinToString(", ")?.ifEmpty { null } ?: "not known yet")
                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    AmigaButton("Run", { runOnce() }, compact = true, enabled = !running)
                    AmigaButton("Repeat 10", { runRepeated(10) }, compact = true, enabled = !running)
                }
                if (running) Busy(app.connector.activity ?: "Working...")
            }

            Panel("Play test (fixed title)") {
                AmigaButton("Play ${testTitle.title}", {
                    running = true; playLog = null
                    app.scope.launch {
                        val t = System.currentTimeMillis()
                        playLog = Steps.play(testTitle, ConnectorShell(app.connector, systemId, mode, setOf("amiga")), app.session(systemId).library.system.machines)
                        playMs = System.currentTimeMillis() - t
                        running = false
                    }
                }, compact = true, enabled = !running)
                playLog?.let { log ->
                    Text(if (log.ok) "✓ Started" else "✗ Failed", color = if (log.ok) Theme.green else Theme.warn,
                        fontWeight = FontWeight.SemiBold)
                    if (log.releaseUncertain) Text("The Amiga may still be held in reset.", color = Theme.warn)
                    playMs?.let { Labeled("Took", "$it ms") }
                    ReplyText(log.lines)
                }
                Caption("Changes the Amiga: holds it in reset, sets the machine (${testTitle.profileName(null)}), mounts " +
                    "${testTitle.disks.joinToString(", ")}, ejects the other floppy, releases.")
            }

            if (repeatLog.isNotEmpty()) Panel(
                if (repeatTimes.isEmpty()) "Repeat: $repeatOk/${repeatLog.size} ok" else {
                    val s = repeatTimes.sorted()
                    "Repeat: $repeatOk/${repeatLog.size} ok, min ${s.first()} ms, median ${s[s.size / 2]} ms, max ${s.last()} ms"
                }
            ) {
                Text(repeatLog.joinToString("\n"), fontFamily = FontFamily.Monospace, fontSize = 11.sp, color = Theme.text)
            }

            outcome?.let { o ->
                val r = o.result
                Panel("Last run") {
                    Labeled("Link", r.link?.let { "${it.label} (${r.target ?: "?"})" } ?: "-")
                    r.connectMs?.let { Labeled("Connect", "$it ms") }
                    totalMs?.let { Labeled("Whole batch", "$it ms") }
                    for (a in o.attempts) Caption(a)
                }
                r.failure?.let { f -> Panel("Problem") { Text(f.description, color = Theme.warn) } }
                if (r.banner.isNotEmpty()) Panel("Banner") { ReplyText(r.banner) }
                for (reply in r.replies) {
                    Panel {
                        Row {
                            Text("> ${reply.command}", fontFamily = FontFamily.Monospace, color = Theme.dim,
                                modifier = Modifier.weight(1f))
                            Text("${reply.elapsedMs} ms", color = Theme.dim, fontSize = 12.sp, modifier = Modifier.width(70.dp))
                        }
                        ReplyText(reply.lines)
                    }
                }
            }
        }
    }
}
