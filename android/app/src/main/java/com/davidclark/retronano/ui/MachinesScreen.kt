package com.davidclark.retronano.ui

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.davidclark.retronano.RetroNanoApp
import com.davidclark.retronano.library.TitleListWriter
import com.davidclark.retronano.link.LinkMode
import com.davidclark.retronano.play.ConnectorShell
import com.davidclark.retronano.play.Cores
import com.davidclark.retronano.play.Machines
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.jsonObject
import java.io.File

/** The machines every title plays on (as the web launcher's Machines page): each one's settings from the core's own
 *  choices (the Pico's `menu`), saved into system.json on the card for every launcher; copy one as a new machine,
 *  remove one no title uses. */
@Composable
fun MachinesScreen(app: RetroNanoApp, systemId: String, onBack: () -> Unit) {
    val session = app.session(systemId)
    val library = session.library
    val host = app.store.system(systemId)?.telnetHosts?.firstOrNull()
    val shell = remember { ConnectorShell(app.connector, systemId, on = setOf("amiga")) }
    val writer = remember(host) {
        TitleListWriter(ConnectorShell(app.connector, systemId, if (host == null) LinkMode.AUTO else LinkMode.WIFI), host, session.sync)
    }
    fun readSys(): JsonObject? = File(session.sync.root, "system.json").takeIf { it.isFile }
        ?.let { runCatching { Json.parseToJsonElement(it.readText()).jsonObject }.getOrNull() }
    var sys by remember { mutableStateOf(readSys()) }
    var menu by remember { mutableStateOf<Map<String, Machines.Option>?>(null) }
    var menuError by remember { mutableStateOf<String?>(null) }
    val coreEdits = remember { mutableStateMapOf<String, String>() }            // machine -> core chosen, not saved
    val edits = remember { mutableStateMapOf<String, Map<String, Int>>() }      // machine -> settings changed, not saved
    var busy by remember { mutableStateOf<String?>(null) }
    var message by remember { mutableStateOf<Pair<String, Boolean>?>(null) }
    var copyFrom by remember { mutableStateOf<String?>(null) }
    var armed by remember { mutableStateOf<String?>(null) }

    LaunchedEffect(Unit) {
        busy = "Reading the core's options..."
        session.board.refresh()
        val r = shell.run(listOf("menu"))
        val lines = r.replies.firstOrNull()?.lines
        menu = lines?.let { Machines.parseMenu(it) }
        if (menu == null) menuError = if (lines == null) "Could not read the core's options: ${r.failure?.description ?: "no answer"}"
            else "The Pico's firmware is too old to list the core's options ('menu'): flash ble2b64 or newer."
        busy = null
    }
    // how many titles play on each machine (server.py profile_of)
    val used = remember(library.index) {
        library.index?.sections.orEmpty().flatMap { library.titles(it.id) }.groupingBy { it.machineName }.eachCount()
    }

    fun save(action: String, name: String, values: Map<String, Int>, copyOf: String? = null, core: String? = null) {
        val s = sys ?: return
        val new = try { Machines.edit(s, action, name, values, copyOf, menu, used[name.trim()] ?: 0, core) }
            catch (e: Machines.Refused) { message = (e.message ?: "refused") to true; return }
        busy = "Saving on the card..."; message = null; armed = null
        app.scope.launch {
            try {
                writer.putSystem(new)
                host?.let { session.sync.sync(it) }       // this phone's copy of system.json, as the card has it now
                library.reloadIfChanged()
                sys = withContext(Dispatchers.IO) { readSys() } ?: new
                if (action == "set") { edits.remove(name); coreEdits.remove(name) }
                message = "${action.replaceFirstChar { it.uppercase() }} ${name.trim()}: done (on the card; every launcher takes it from there)" to false
            } catch (e: TitleListWriter.Changed) {
                sys = readSys(); message = "Not saved: the machines were changed on another device. Look again and redo it." to true
            } catch (e: Exception) {
                message = "Not saved: ${e.message}" to true
            } finally {
                busy = null
            }
        }
    }

    AmigaPage("Machines", onBack) { pad ->
        Column(Modifier.fillMaxSize().padding(pad).verticalScroll(rememberScrollState()).padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(14.dp)) {
            Caption("Each title plays on one of these. A change here reaches every launcher (it is kept on the card) and " +
                "takes effect the next time a title using it is played.")
            busy?.let { Busy(it) }
            message?.let { (m, bad) -> Caption(m, if (bad) Theme.warn else Theme.text) }
            menuError?.let { Caption(it, Theme.warn) }
            val s = sys
            if (s == null) { Caption("This phone has no copy of the title list yet.", Theme.warn); return@Column }
            val m = menu ?: return@Column
            val opts = Machines.options(m, Machines.kickstarts(s))
            val defs = Machines.machines(s)
            val cores = Machines.cores(s)
            val exactHere = session.board.now?.onlyAmiga == false       // an Amiga-only board has no second core
            if (exactHere && cores.isEmpty() && "A500" in defs && Machines.EXACT_NAME !in defs) Panel("Exact 68000") {
                Caption("The ${Cores.name(Machines.EXACT)} core has an exact 68000, for demos and games that fail on the normal one. " +
                    "This adds a machine for it, a copy of A500; then choose it on a title's page.")
                AmigaButton("Add ${Machines.EXACT_NAME}", {
                    save("add", Machines.EXACT_NAME, emptyMap(), copyOf = "A500", core = Machines.EXACT)
                }, compact = true, enabled = busy == null)
            }
            for (name in Machines.order(s)) {
                val saved = defs.getValue(name)
                val changed = edits[name] ?: emptyMap()
                val n = used[name] ?: 0
                Panel {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Text(name, color = Theme.text, fontSize = 17.sp, fontWeight = FontWeight.Bold, modifier = Modifier.weight(1f))
                        Caption("$n title(s)")
                    }
                    val coreSaved = cores[name] ?: "amiga"
                    val core = coreEdits[name] ?: coreSaved
                    if (coreSaved != "amiga" || core != "amiga" || exactHere && Machines.notExact(saved + changed, Machines.kickstarts(s)) == null) {
                        Row(verticalAlignment = Alignment.CenterVertically) {
                            Text("Core", color = Theme.dim, fontSize = 13.sp, modifier = Modifier.width(110.dp))
                            AmigaButton(if (core == Machines.EXACT) "${Cores.name(core)} (exact 68000)" else "Amiga (normal)", {
                                val to = if (core == Machines.EXACT) "amiga" else Machines.EXACT
                                if (to == coreSaved) coreEdits.remove(name) else coreEdits[name] = to
                            }, compact = true, on = name in coreEdits, enabled = busy == null)
                        }
                    }
                    for (o in opts) {
                        val cur = changed[o.id] ?: saved[o.id] ?: if (o.id in "ID") -1 else null
                        var open by remember(name, o.id) { mutableStateOf(false) }
                        Row(verticalAlignment = Alignment.CenterVertically) {
                            Text(o.label, color = Theme.dim, fontSize = 13.sp, modifier = Modifier.width(110.dp))
                            Box {
                                AmigaButton((o.values.firstOrNull { it.first == cur }?.second ?: "(not set)") + "  ▾", { open = true },
                                    compact = true, on = o.id in changed, enabled = busy == null)
                                DropdownMenu(open, { open = false }) {
                                    for ((v, label) in o.values) DropdownMenuItem(text = { Text((if (v == cur) "✓ " else "    ") + label) }, onClick = {
                                        open = false
                                        val base = saved[o.id] ?: if (o.id in "ID") -1 else null
                                        edits[name] = if (v == base) changed - o.id else changed + (o.id to v)
                                    })
                                }
                            }
                        }
                    }
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        AmigaButton("Save", { save("set", name, changed, core = coreEdits[name]) }, compact = true,
                            primary = changed.isNotEmpty() || name in coreEdits,
                            enabled = busy == null && (changed.isNotEmpty() || name in coreEdits))
                        AmigaButton("Copy as new...", { copyFrom = name }, compact = true, enabled = busy == null)
                        AmigaButton(if (armed == name) "Sure? Remove" else "Remove", {
                            if (armed != name) armed = name else save("remove", name, emptyMap())
                        }, compact = true, enabled = busy == null && n == 0)
                    }
                    if (changed.isNotEmpty() || name in coreEdits) Caption("Changed here (green): Save puts it on the card.")
                }
            }
            Caption("Floppy drives \"Auto\": one per disk, up to 4 (a hard-disk title gets 2); a title's own choice, on its " +
                "page, overrides its machine's. IDE \"Automatic\": off for floppy titles (it takes chip RAM), on for " +
                "hard-disk ones.")
        }
    }

    copyFrom?.let { from ->
        var newName by remember(from) { mutableStateOf("$from copy") }
        AlertDialog(
            onDismissRequest = { copyFrom = null },
            title = { Text("New machine (a copy of $from)") },
            text = { OutlinedTextField(newName, { newName = it.take(20) }, singleLine = true, label = { Text("Name (1-20 characters)") },
                colors = searchColors()) },
            confirmButton = { TextButton({ copyFrom = null; save("add", newName, edits[from] ?: emptyMap(), copyOf = from, core = coreEdits[from]) }) { Text("Make it") } },
            dismissButton = { TextButton({ copyFrom = null }) { Text("Cancel") } },
            containerColor = Theme.rowA,
        )
    }
}
