package com.davidclark.retronano.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.davidclark.retronano.RetroNanoApp
import com.davidclark.retronano.play.ConnectorShell
import com.davidclark.retronano.play.StepLog
import com.davidclark.retronano.play.Steps
import kotlinx.coroutines.launch

/** My disks: the user's writable disks on the card (Saved/), put one in a drive, make a new one, eject. */
@Composable
fun MyDisksScreen(app: RetroNanoApp, systemId: String, onBack: () -> Unit) {
    val drives = app.session(systemId).drives
    val shell = remember { ConnectorShell(app.connector, systemId) }
    var running by remember { mutableStateOf<String?>(null) }
    var lastLog by remember { mutableStateOf<StepLog?>(null) }
    var lastAction by remember { mutableStateOf("") }
    var askName by remember { mutableStateOf(false) }
    var newName by remember { mutableStateOf("") }

    LaunchedEffect(Unit) { drives.refresh(shell) }

    fun act(name: String, body: suspend () -> StepLog) {
        running = name; lastAction = name; lastLog = null
        app.scope.launch {
            lastLog = body()
            drives.refresh(shell)
            running = null
        }
    }

    AmigaPage("My disks", onBack) { pad ->
        Column(Modifier.fillMaxSize().padding(pad).verticalScroll(rememberScrollState()).padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(14.dp)) {
            Panel {
                if (drives.selected >= drives.count) drives.selected = 0     // the drives the Amiga has now
                Segmented((0 until drives.count).map { it to "DF$it" }, drives.selected) { drives.selected = it }
                Labeled("DF${drives.selected} now", if (drives.loaded) drives.describe(drives.selected) else "...")
                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    AmigaButton("New disk in DF${drives.selected}...", { newName = ""; askName = true }, compact = true,
                        enabled = running == null)
                    AmigaButton("Eject", {
                        val d = drives.selected
                        act("Eject") { Steps.myDisk(new = false, eject = true, drive = d, name = "", shell = shell) }
                    }, compact = true, enabled = running == null && drives.drives[drives.selected].isNotEmpty())
                }
                running?.let { Busy(app.connector.activity ?: it) }
                lastLog?.let { ResultView(lastAction, it) }
                Caption("Putting one of your disks in a drive also enables writing, so games can save to it.")
            }
            SectionHeader("My disks")
            if (drives.myDisks.isEmpty()) Caption(if (drives.loaded) "No disks yet." else "Reading...")
            drives.myDisks.forEachIndexed { i, n ->
                val here = drives.drives[drives.selected] == "${Steps.SAVED_DIR}/$n.adf"
                val enabled = running == null && !here
                Row(Modifier.fillMaxWidth().background(if (i % 2 == 0) Theme.rowA else Theme.rowB, RoundedCornerShape(8.dp))
                    .clickable(enabled) {
                        val d = drives.selected
                        act("Insert $n") { Steps.myDisk(new = false, eject = false, drive = d, name = n, shell = shell) }
                    }.padding(12.dp).alpha(if (enabled || here) 1f else 0.5f)) {
                    Text(n, color = Theme.text, modifier = Modifier.weight(1f))
                    if (here) Text("in DF${drives.selected}", color = Theme.accent, fontSize = 12.sp)
                }
            }
            if (drives.moreDisks) Caption("More on the card than the Pico lists.")
            drives.error?.let { Caption(it, Theme.warn) }
        }
    }

    if (askName) AlertDialog(
        onDismissRequest = { askName = false },
        title = { Text("New disk in DF${drives.selected}") },
        text = {
            Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Text("A blank formatted disk, kept on the card. 1-30 characters.")
                OutlinedTextField(newName, { newName = it }, singleLine = true, placeholder = { Text("Name") },
                    colors = searchColors())
            }
        },
        confirmButton = {
            TextButton({
                askName = false
                val n = newName; val d = drives.selected
                act("New disk $n") { Steps.myDisk(new = true, eject = false, drive = d, name = n, shell = shell) }
            }) { Text("Make it") }
        },
        dismissButton = { TextButton({ askName = false }) { Text("Cancel") } },
        containerColor = Theme.rowA,
    )
}
