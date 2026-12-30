package com.davidclark.retronano.ui

import android.net.Uri
import android.provider.OpenableColumns
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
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
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.davidclark.retronano.KeepScreenOnWhile
import com.davidclark.retronano.Nav
import com.davidclark.retronano.RetroNanoApp
import com.davidclark.retronano.Route
import com.davidclark.retronano.library.CatalogTitle
import com.davidclark.retronano.library.TitleListWriter
import com.davidclark.retronano.library.whd.WhdPack
import com.davidclark.retronano.library.whd.WhdPackJob
import com.davidclark.retronano.link.LinkMode
import com.davidclark.retronano.play.ConnectorShell
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/** New WHDLoad game ([opened] null) or Add WHDLoad version (as the web launcher's page of the same name): find a
 *  ready-made pack on grandis (or choose a .lha on the phone), read it, then Install: the Amiga boots the Networking
 *  Workbench, fetches the pack from the Pico over the network and unpacks it onto games.hdf. */
@Composable
fun WhdAddScreen(app: RetroNanoApp, nav: Nav, systemId: String, opened: CatalogTitle?, onBack: () -> Unit) {
    val session = app.session(systemId)
    val library = session.library
    val job = session.whdPack
    val host = app.store.system(systemId)?.telnetHosts?.firstOrNull()
    val shell = remember { ConnectorShell(app.connector, systemId, on = setOf("amiga")) }
    val writer = remember(host) {
        TitleListWriter(ConnectorShell(app.connector, systemId, if (host == null) LinkMode.AUTO else LinkMode.WIFI), host, session.sync)
    }
    val context = LocalContext.current
    var newName by rememberSaveable { mutableStateOf(if (opened == null && job.title == null) job.newName ?: "" else "") }
    var search by rememberSaveable { mutableStateOf(opened?.title ?: "") }
    var found by remember { mutableStateOf<List<WhdPack.Found>?>(null) }
    var searching by remember { mutableStateOf(false) }
    var searchError by remember { mutableStateOf<String?>(null) }
    var now by remember { mutableLongStateOf(System.currentTimeMillis()) }
    LaunchedEffect(Unit) { job.forTitle(opened, if (opened == null) newName.ifBlank { null } else null) }
    LaunchedEffect(job.phase) { while (job.phase == WhdPackJob.Phase.RUNNING) { now = System.currentTimeMillis(); delay(1000) } }
    val locked = job.busy && (job.title?.id != opened?.id || (opened == null && job.title != null))

    fun findPacks() {
        val text = search.trim()
        if (text.isEmpty()) return
        searching = true; searchError = null; found = null
        app.scope.launch {
            try {
                found = withContext(Dispatchers.IO) { WhdPack.grandisFind(text) }
            } catch (e: Exception) {
                searchError = "Could not search grandis: ${e.message}"
            } finally {
                searching = false
            }
        }
    }
    fun readPack(path: String?, bytes: ByteArray?, name: String?) {
        job.forTitle(opened, if (opened == null) newName.trim() else null)
        app.scope.launch { job.prepare(library, path, bytes, name) }
    }
    val pickFile = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri: Uri? ->
        if (uri == null) return@rememberLauncherForActivityResult
        val name = runCatching {
            context.contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use { c ->
                if (c.moveToFirst()) c.getString(0) else null
            }
        }.getOrNull() ?: uri.lastPathSegment ?: "pack.lha"
        val bytes = runCatching { context.contentResolver.openInputStream(uri)?.use { it.readBytes() } }.getOrNull()
        if (bytes == null) { searchError = "Could not read $name"; return@rememberLauncherForActivityResult }
        readPack(null, bytes, name)
    }

    KeepScreenOnWhile(job.phase == WhdPackJob.Phase.READING || job.phase == WhdPackJob.Phase.INSTALLING)
    AmigaPage(if (opened == null) "New WHDLoad game" else "Add WHDLoad version", onBack) { pad ->
        Column(Modifier.fillMaxSize().padding(pad).verticalScroll(rememberScrollState()).padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(12.dp)) {
            if (locked) {
                Caption("Another WHDLoad install is running on this system (${job.name}): wait for it to finish.", Theme.warn)
                return@Column
            }
            if (host == null) Caption("This needs the system's WiFi address (the pack goes to the card by FTP).", Theme.warn)
            if (opened != null) Text(opened.title, fontSize = 20.sp, fontWeight = FontWeight.Bold, color = Theme.text)
            else OutlinedTextField(newName, { newName = it; if (search.isBlank() || search == newName.dropLast(1)) search = it },
                Modifier.fillMaxWidth(), label = { Text("Name in the list") }, placeholder = { Text("e.g. Bubble Ghost") },
                singleLine = true, colors = searchColors(), enabled = !job.busy)
            Caption("A ready-made WHDLoad pack (Retroplay's, from ftp.grandis.nu): the whole game already installed. " +
                "Installing it boots the Amiga into ${WhdPack.NET_WORKBENCH}; whatever runs now stops.")

            if (job.phase == WhdPackJob.Phase.IDLE || job.phase == WhdPackJob.Phase.READY || job.phase == WhdPackJob.Phase.FAILED) {
                Panel("Find the pack") {
                    OutlinedTextField(search, { search = it }, Modifier.fillMaxWidth(), label = { Text("Search grandis") },
                        singleLine = true, colors = searchColors())
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        AmigaButton(if (searching) "Searching..." else "Search", { findPacks() }, compact = true,
                            enabled = !searching && search.isNotBlank())
                        AmigaButton("Choose a .lha on the phone", { pickFile.launch(arrayOf("*/*")) }, compact = true)
                    }
                    if (searching) Busy("Searching ftp.grandis.nu...")
                    searchError?.let { Caption(it, Theme.warn) }
                    found?.let { list ->
                        if (list.isEmpty()) Caption("No pack on grandis has all of those words in its name (it searches " +
                            "the folder of the first letter).")
                        for (f in list) {
                            Text("${f.name}   ${f.size / 1024} KB", color = Theme.text, fontSize = 15.sp,
                                modifier = Modifier.fillMaxWidth().clickable { readPack(f.path, null, null) }.padding(vertical = 8.dp))
                        }
                    }
                }
            }

            when (job.phase) {
                WhdPackJob.Phase.READING, WhdPackJob.Phase.INSTALLING -> Busy(job.status.ifEmpty { "Working..." })
                WhdPackJob.Phase.READY -> job.pack?.let { p ->
                    Panel("The pack") {
                        Caption("${p.name}: drawer ${p.drawer}, ${p.files.size} files, ${p.dataSize / 1024} KB unpacked " +
                            "(pack ${p.size / 1024} KB)")
                        Caption("Goes to DH1:${job.dir}")
                        for ((n, s) in p.slaves) Caption("Slave $n: ${s.release.ifEmpty { "(no version line)" }}")
                        for (x in p.launch) Caption("Start: ${x.label}" + if (x.args.isNotEmpty()) "  ${x.args.joinToString(" ")}" else "")
                        Caption("About ${job.minutes} min over the network, plus the boot. The game starts when it is done.")
                        AmigaButton("Install on the Amiga", {
                            val h = host ?: return@AmigaButton
                            app.scope.launch { job.install(app, library, shell, writer, h, library.system.machines) }
                        }, Modifier.fillMaxWidth(), primary = true, enabled = host != null)
                    }
                }
                WhdPackJob.Phase.RUNNING -> {
                    Busy("Installing on the Amiga: ${(now - job.startedAt) / 1000} s")
                    Caption(job.status)
                }
                WhdPackJob.Phase.DONE -> {
                    Text("✓ ${job.status}", color = Theme.green, fontWeight = FontWeight.SemiBold)
                    job.doneKey?.let { key ->
                        library.titles("games").firstOrNull { it.key == key }?.let { t ->
                            AmigaButton("Open ${t.title}", { job.reset(); nav.pop(); if (opened == null) nav.push(Route.Title(systemId, t)) },
                                Modifier.fillMaxWidth())
                        }
                    }
                }
                WhdPackJob.Phase.FAILED -> Text("✗ ${job.status}", color = Theme.warn, fontWeight = FontWeight.SemiBold)
                WhdPackJob.Phase.IDLE -> {}
            }
        }
    }
}
