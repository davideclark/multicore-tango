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
import androidx.compose.material3.OutlinedTextField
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
import com.davidclark.retronano.play.Cores
import com.davidclark.retronano.play.PicoSetup
import com.davidclark.retronano.play.Steps
import kotlinx.coroutines.launch

/** A board's first page (the web launcher's): which machine to use, what runs now, and updates from the stick in the board. */
@Composable
fun MachineScreen(app: RetroNanoApp, nav: Nav, systemId: String, onBack: () -> Unit) {
    val session = app.session(systemId)
    val board = session.board
    val system = app.store.system(systemId)
    val now = board.now
    var busy by remember { mutableStateOf(false) }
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
                MachineTile(Color(0xFF6A45C0), R.drawable.logo_c64, "Commodore 64", "Cartridges and disks") { nav.push(Route.C64(systemId)) }
            }
            Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                AmigaButton("WiFi", { nav.push(Route.PicoWifi(systemId)) }, Modifier.weight(1f))
                AmigaButton("Controllers", { nav.push(Route.Pads(systemId)) }, Modifier.weight(1f))
            }
            NamePanel(app, systemId, now?.running)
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

/** The system's name, kept on the board (the screens' Rename): also its address on the network and its Bluetooth name. */
@Composable
private fun NamePanel(app: RetroNanoApp, systemId: String, running: String?) {
    var editing by remember { mutableStateOf(false) }
    var name by remember { mutableStateOf("") }
    var busy by remember { mutableStateOf(false) }
    var said by remember { mutableStateOf<Pair<String, Boolean>?>(null) }          // text, is a problem
    Panel("Name") {
        if (!editing) AmigaButton("Name this system", {
            name = app.store.system(systemId)?.name?.takeIf { PicoSetup.goodName(it) && it != "Unnamed system" } ?: ""
            said = null; editing = true
        }, compact = true, enabled = !busy)
        else {
            OutlinedTextField(name, { name = it }, Modifier.fillMaxWidth(), label = { Text("Letters, digits, spaces and -, up to 20") },
                singleLine = true, colors = searchColors())
            if (running == "atom") Caption("Saving it restarts the Atom.", Theme.star)
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                AmigaButton("Save", {
                    val n = name.trim()
                    busy = true; editing = false
                    app.scope.launch {
                        // `name` again: the store learns the new name and host from its answer
                        val r = app.connector.run(systemId, listOf("name ${PicoSetup.quote(n)}", "name")).result
                        val first = r.replies.firstOrNull()
                        said = when {
                            first == null -> "Could not name it: ${r.failure?.description ?: "no answer"}" to true
                            Steps.failed(first) -> "Could not name it: ${first.lines.joinToString(" ").removePrefix("ERROR: ")}" to true
                            else -> "It is called $n now." to false
                        }
                        busy = false
                    }
                }, primary = true, compact = true, enabled = PicoSetup.goodName(name.trim()))
                AmigaButton("Cancel", { editing = false }, compact = true)
            }
        }
        if (busy) Busy("Saving the name...")
        said?.let { (t, bad) -> Caption(t, if (bad) Theme.warn else Theme.text) }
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
