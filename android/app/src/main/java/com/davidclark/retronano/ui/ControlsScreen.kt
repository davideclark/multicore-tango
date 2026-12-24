package com.davidclark.retronano.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import com.davidclark.retronano.RetroNanoApp
import com.davidclark.retronano.library.CatalogTitle
import com.davidclark.retronano.play.ConnectorShell
import com.davidclark.retronano.play.PadMap
import kotlinx.coroutines.launch

/** A game's controller mapping (the 10" screen's and the web launcher's Controls page): each PS4 button on each
 *  Amiga port can be an Amiga key or a joystick action. Every change is saved on the Pico at once. */
@OptIn(ExperimentalLayoutApi::class)
@Composable
fun ControlsScreen(app: RetroNanoApp, systemId: String, title: CatalogTitle, onBack: () -> Unit) {
    val shell = remember { ConnectorShell(app.connector, systemId) }
    val ref = PadMap.titleRef(title.section, title.entry)
    var state by remember { mutableStateOf<PadMap.State?>(null) }
    var port by rememberSaveable { mutableStateOf("2") }
    var picking by remember { mutableStateOf<PadMap.Input?>(null) }
    var busy by remember { mutableStateOf<String?>(null) }
    var problem by remember { mutableStateOf<String?>(null) }
    var confirmClearAll by remember { mutableStateOf(false) }

    LaunchedEffect(Unit) { if (ref != null) state = PadMap.show(ref, shell) }

    fun change(label: String, action: suspend () -> String?) {
        if (ref == null) return
        busy = label
        app.scope.launch {
            problem = action()
            state = PadMap.show(ref, shell)   // what the Pico now has
            busy = null
        }
    }

    AmigaPage("Controls: ${title.title}", onBack) { pad ->
        Column(Modifier.fillMaxSize().padding(pad).verticalScroll(rememberScrollState()).padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(14.dp)) {
            Segmented(listOf("2" to "Port 2 (joystick)", "1" to "Port 1 (mouse port)"), port) { port = it }
            val s = state
            when {
                ref == null -> Caption("This title has no card entry number, so it cannot have a mapping.")
                s == null -> Busy("Reading the mapping...")
                !s.supported -> Caption("This system's Pico has no pad mappings yet: it needs firmware ble2b36 or later.")
                s.error != null -> Caption("Cannot read the mapping: ${s.error}", Theme.warn)
                else -> {
                    Text(if (s.live) "This game is the one running: changes work straight away."
                    else "Saved for this game on the Amiga's card: they work the next time you Play it.", color = Theme.text)
                    Caption("Options opens the menu and the right stick is the mouse: those two stay as they are." +
                        if (s.stick) " Until a left-stick direction is mapped, the D-pad's mappings work from the stick too." else "")
                    val map = s.map[port] ?: emptyMap()
                    FlowRow(horizontalArrangement = Arrangement.spacedBy(10.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                        for (input in PadMap.shownInputs(s.stick)) {
                            val v = map[input.id]
                            val shape = RoundedCornerShape(12.dp)
                            Column(Modifier.widthIn(min = 150.dp).background(Theme.button, shape)
                                .border(if (v == null) 1.dp else 2.dp, if (v == null) Theme.text.copy(alpha = 0.5f) else Theme.accent, shape)
                                .clickable(enabled = busy == null) { picking = input }.padding(10.dp),
                                verticalArrangement = Arrangement.spacedBy(4.dp)) {
                                Text(PadMap.label(input, s.stick), fontWeight = FontWeight.SemiBold, color = Theme.text)
                                Text(v?.let { PadMap.targetName(it) } ?: (PadMap.defaults[input.id] ?: "nothing"),
                                    color = if (v == null) Theme.dim else Theme.accent, fontSize = 12.sp, maxLines = 1,
                                    overflow = TextOverflow.Ellipsis)
                            }
                        }
                    }
                    Caption("Tap a button to map it to a key or a joystick action.")
                    busy?.let { Busy(it) }
                    problem?.let { Caption(it, Theme.warn) }
                    AmigaButton("Clear all (both ports)", { confirmClearAll = true }, compact = true,
                        enabled = busy == null && s.count > 0)
                }
            }
        }
    }

    picking?.let { input ->
        val s = state
        KeyPicker(
            inputName = PadMap.label(input, s?.stick == true), port = port, current = s?.map?.get(port)?.get(input.id),
            unmapped = PadMap.defaults[input.id] ?: "nothing", onDismiss = { picking = null },
        ) { target ->
            picking = null
            change("Saving...") { PadMap.set(ref!!, port, input.id, target, shell) }
        }
    }

    if (confirmClearAll) AlertDialog(
        onDismissRequest = { confirmClearAll = false },
        title = { Text("Clear this game's whole mapping (both ports)?") },
        confirmButton = {
            TextButton({ confirmClearAll = false; change("Clearing...") { PadMap.clearAll(ref!!, shell) } }) {
                Text("Clear all", color = Theme.warn)
            }
        },
        dismissButton = { TextButton({ confirmClearAll = false }) { Text("Cancel") } },
        containerColor = Theme.rowA,
    )
}

/** Choosing what one button does: a joystick action, an Amiga key (laid out as the keyboard), or nothing.
 *  `choose(null)` clears the mapping; dismissing changes nothing. */
@OptIn(ExperimentalLayoutApi::class)
@Composable
internal fun KeyPicker(inputName: String, port: String, current: String?, unmapped: String, onDismiss: () -> Unit,
                      actions: List<Pair<String, String>> = PadMap.joyActions, keysOf: String = "Amiga keys",
                      rows: List<List<PadMap.Key>> = PadMap.keyRows, where: String = "on port $port",
                      choose: (String?) -> Unit) {
    Dialog(onDismissRequest = onDismiss, properties = DialogProperties(usePlatformDefaultWidth = false)) {
        AmigaPage("$inputName $where", onBack = onDismiss) { pad ->
            Column(Modifier.fillMaxSize().padding(pad).verticalScroll(rememberScrollState()).padding(16.dp),
                verticalArrangement = Arrangement.spacedBy(14.dp)) {
                SectionHeader("Joystick")
                FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    for ((id, name) in actions) {
                        AmigaButton(name, { choose(id) }, primary = current == id, compact = true)
                    }
                }
                AmigaButton(if (current == null) "Not mapped ($unmapped)" else "Clear (back to $unmapped)", { choose(null) },
                    compact = true, enabled = current != null)
                SectionHeader(keysOf)
                for (row in rows) {
                    // each row scrolls sideways on a narrow phone, as a keyboard row
                    Row(Modifier.horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                        for (k in row) {
                            val sel = current == k.usage
                            val shape = RoundedCornerShape(8.dp)
                            Box(Modifier.widthIn(min = (34 * k.width + 6 * (k.width - 1)).dp).heightIn(min = 40.dp)
                                .background(if (sel) Theme.accent else Theme.button, shape)
                                .border(1.dp, if (sel) Theme.accent else Theme.text.copy(alpha = 0.7f), shape)
                                .clickable { choose(k.usage) }.padding(horizontal = 6.dp),
                                contentAlignment = Alignment.Center) {
                                Text(k.name, color = if (sel) Theme.bg else Theme.text, fontWeight = FontWeight.SemiBold,
                                    fontSize = 14.sp, maxLines = 1)
                            }
                        }
                    }
                }
            }
        }
    }
}
