package com.davidclark.retronano.ui

import android.net.Uri
import android.provider.OpenableColumns
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import com.davidclark.retronano.Nav
import com.davidclark.retronano.RetroNanoApp
import com.davidclark.retronano.Route
import com.davidclark.retronano.library.AcornDisk
import com.davidclark.retronano.library.AcornDiskAdder
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

/** Puts an .ssd or .dsd into the card's disk collection and the title list. The card alone counts: no PC needed. */
@Composable
fun AcornAddDiskScreen(app: RetroNanoApp, nav: Nav, systemId: String, onBack: () -> Unit) {
    val session = app.session(systemId)
    val library = session.acornLibrary
    val jobs = remember { AcornJobs(app, session) }
    val context = LocalContext.current
    KeepAcornFresh(app, session)
    var uri by rememberSaveable { mutableStateOf<String?>(null) }
    var file by rememberSaveable { mutableStateOf("") }
    var name by rememberSaveable { mutableStateOf("") }
    var electron by rememberSaveable { mutableStateOf(false) }
    var added by rememberSaveable { mutableStateOf<String?>(null) }
    var data by remember { mutableStateOf<ByteArray?>(null) }
    var problem by remember { mutableStateOf<String?>(null) }

    val pick = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { u ->
        if (u != null) { uri = u.toString(); name = ""; added = null }
    }
    LaunchedEffect(uri) {
        val u = uri?.let { Uri.parse(it) } ?: return@LaunchedEffect
        data = null; problem = null
        try {
            val (n, bytes) = withContext(Dispatchers.IO) {
                val n = context.contentResolver.query(u, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use { c ->
                    if (c.moveToFirst()) c.getString(0) else null
                } ?: u.lastPathSegment ?: "disk"
                // no more than an image can be, and one byte to see that it is too big
                val b = context.contentResolver.openInputStream(u)!!.use { s ->
                    val most = 2 * AcornDisk.DISK + 1
                    val buf = ByteArray(most)
                    var at = 0
                    while (at < most) { val k = s.read(buf, at, most - at); if (k < 0) break; at += k }
                    buf.copyOf(at)
                }
                n to b
            }
            file = n
            val sides = AcornDisk.sides(n, bytes)
            data = bytes
            if (name.isEmpty()) name = AcornDisk.defaultName(n, sides[0])
        } catch (e: Exception) {
            problem = e.message ?: "the file could not be read"
        }
    }

    AmigaPage("Add disk", onBack) { pad ->
        Column(Modifier.fillMaxSize().padding(pad).verticalScroll(rememberScrollState()).padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(14.dp)) {
            for (d in AcornDiskAdder.unfinished(library.acornAdding.mapValues { it.value.record!! })) Panel("Not finished") {
                Text("Adding disk ${d.joinToString(" and ")} was cut off, or another launcher is adding it now.", color = Theme.star)
                Caption("Only if no other launcher is busy with it: finish it here. If the disk isn't whole on the card, its place is given back.")
                AmigaButton("Finish it", {
                    jobs.edit("Finish disk ${d[0]}", restarts = true) { editor, log, say ->
                        val id = editor.finishDisk(d, say)
                        log.lines += if (id != null) "it is in the list" else "it wasn't whole: its place is free again, add it once more"
                        added = id
                    }
                }, compact = true, enabled = jobs.running == null)
            }
            Text("Choose a disk image on this phone: .ssd, or .dsd with two sides.", color = Theme.text)
            AmigaButton(if (data == null) "Choose a file" else "Choose another file", { pick.launch(arrayOf("*/*")) }, enabled = jobs.running == null)
            problem?.let { Caption(it, Theme.warn) }
            data?.let { bytes ->
                Text(file, color = Theme.text, fontWeight = FontWeight.SemiBold)
                Segmented(listOf("beeb" to "BBC Micro / Master", "electron" to "Electron"), if (electron) "electron" else "beeb") { electron = it == "electron" }
                OutlinedTextField(name, { if (it.length <= 12) name = it }, Modifier.fillMaxWidth(), label = { Text("Name (up to 12 characters)") },
                    singleLine = true, colors = searchColors())
                Caption("It goes into a free place in the disk collection on the card, and into the title list of every launcher. A running Acorn restarts.")
                AmigaButton("Add it", {
                    added = null
                    val e = electron
                    val nm = name
                    jobs.edit("Add $nm", restarts = true) { editor, log, say ->
                        say("Looking for a free place on the card")
                        val id = editor.addDisk(file, bytes, e, nm, say)
                        log.lines += "it is in the list as $id"
                        added = id
                        data = null; uri = null
                    }
                }, Modifier.fillMaxWidth(), primary = true, enabled = jobs.running == null && AcornDisk.clean(name).isNotEmpty())
            }
            JobView(session, jobs, app)
            added?.let { id ->
                library.titles(id.substringBefore('/')).firstOrNull { it.entry == id.substringAfter('/').toInt() }?.let { t ->
                    AmigaButton("Open ${t.title}", { nav.push(Route.AcornTitle(systemId, t)) }, Modifier.fillMaxWidth())
                }
            }
        }
    }
}
