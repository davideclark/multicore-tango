package com.davidclark.retronano.ui

import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.davidclark.retronano.Nav
import com.davidclark.retronano.R
import com.davidclark.retronano.RetroNanoApp
import com.davidclark.retronano.Route
import com.davidclark.retronano.play.AcornPlay
import com.davidclark.retronano.play.Cores
import com.davidclark.retronano.play.StepLog
import kotlinx.coroutines.launch

/** A board's first page (the web launcher's): which machine to use, what runs now, and updates from the stick in the board. */
@Composable
fun MachineScreen(app: RetroNanoApp, nav: Nav, systemId: String, onBack: () -> Unit) {
    val session = app.session(systemId)
    val board = session.board
    val system = app.store.system(systemId)
    val now = board.now
    var busy by remember { mutableStateOf(false) }
    var log by remember { mutableStateOf<StepLog?>(null) }
    var update by remember { mutableStateOf<UpdateInfo?>(null) }

    // every time the page opens: the board's address may have changed, and another launcher may have changed the machine
    LaunchedEffect(systemId) {
        val r = app.connector.run(systemId, listOf("name", "wifi status", "machine", "update")).result
        r.replies.firstOrNull { it.command == "machine" }?.let { board.learn(Cores.parse(it.lines)) } ?: board.refresh()
        r.replies.firstOrNull { it.command == "update" }?.let { update = UpdateInfo.parse(it.lines) }
    }

    AmigaPage(system?.name ?: "System", onBack) { pad ->
        Column(Modifier.fillMaxSize().padding(pad).verticalScroll(rememberScrollState()).padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(14.dp)) {
            when {
                board.step != null -> Busy(board.step!!)
                now?.running != null -> Text("Running now: ${Cores.name(now.running)}", color = Theme.dim, fontSize = 16.sp)
                now?.error != null -> Text(now.error, color = Theme.warn)
                else -> Busy(app.connector.activity ?: "Asking the board...")
            }
            MachineTile(Color(0xFF0055AA), R.drawable.logo_amiga, "Amiga", "Games, demos, Workbench") { nav.push(Route.Amiga(systemId)) }
            if (now?.onlyAmiga != true) {
                MachineTile(Color(0xFF1F8F50), acornLogo(), "Acorn", "BBC Micro, Master, Electron, Atom") { nav.push(Route.Acorn(systemId)) }
                MachineTile(Color(0xFF6A45C0), R.drawable.logo_c64, "Commodore 64", "Its games come to this app next. Tap: start it",
                    enabled = !busy) {
                    busy = true; log = null
                    app.scope.launch {
                        log = AcornPlay.act(board) { l ->
                            if (session.acornChanges.pending.isNotEmpty()) session.acornChanges.flush(force = true)
                            l.lines += if (board.switchTo("c64") { board.step = it }) "running: Commodore 64" else "already running"
                        }
                        busy = false
                    }
                }
            }
            log?.let { ResultView("Start the Commodore 64", it) }
            update?.let { u ->
                Panel("Updates") {
                    Caption(u.text)
                    if (u.offered != null) AmigaButton("Start update ${u.offered}", {
                        busy = true
                        val n = u.offered
                        app.scope.launch {
                            val r = board.run(listOf("update start $n"))
                            val said = r.replies.firstOrNull()?.lines?.joinToString(" ")
                            update = UpdateInfo(when {
                                said == null || "OK: installing" in said -> "Update $n is being installed: the board's own screen shows how far it is. Leave the stick in and the power on."
                                else -> said.removePrefix("ERROR: ")
                            }, null)
                            busy = false
                        }
                    }, compact = true, enabled = !busy)
                }
            }
        }
    }
}

/** What `update` says: the installed number, and a newer or other one on the stick. */
data class UpdateInfo(val text: String, val offered: Int?) {
    companion object {
        fun parse(lines: List<String>): UpdateInfo? {
            fun after(word: String) = lines.firstOrNull { it.startsWith("$word ") }?.substringAfter(' ')?.trim()
            val installed = after("installed")?.toIntOrNull() ?: return null
            val release = after("release")?.toIntOrNull()
            val have = if (installed > 0) "Update $installed is installed." else "No update installed yet."
            val stick = lines.firstOrNull { it.startsWith("ERROR:") && "no stick" !in it && "no update file" !in it }?.removePrefix("ERROR:")?.trim()
            return when {
                release != null && release != installed -> UpdateInfo("$have On the stick: update $release" + (after("text")?.let { ", $it" } ?: ""), release)
                stick != null -> UpdateInfo("$have The stick: $stick", null)
                else -> UpdateInfo(have, null)
            }
        }
    }
}

/** The private Acorn logo if this build has it, else the public one. */
@Composable
private fun acornLogo(): Int {
    val c = LocalContext.current
    return remember { c.resources.getIdentifier("logo_acorn_own", "drawable", "com.davidclark.retronano").takeIf { it != 0 }
        ?: c.resources.getIdentifier("logo_acorn_own", "drawable", c.packageName).takeIf { it != 0 } ?: R.drawable.logo_acorn }
}

@Composable
private fun MachineTile(color: Color, logo: Int, name: String, about: String, enabled: Boolean = true, onClick: () -> Unit) {
    val shape = RoundedCornerShape(18.dp)
    Column(Modifier.fillMaxWidth().background(color, shape).border(3.dp, Theme.text, shape).clickable(enabled = enabled, onClick = onClick)
        .padding(14.dp), horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(8.dp)) {
        Image(painterResource(logo), name, Modifier.fillMaxWidth().height(92.dp), contentScale = ContentScale.Fit)
        Row { Text(about, color = Theme.text, fontSize = 15.sp, fontWeight = FontWeight.Medium) }
    }
}
