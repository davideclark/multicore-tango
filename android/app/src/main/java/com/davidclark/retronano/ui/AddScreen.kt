package com.davidclark.retronano.ui

import android.graphics.Bitmap
import android.net.Uri
import android.provider.OpenableColumns
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.PickVisualMediaRequest
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Checkbox
import androidx.compose.material3.CheckboxDefaults
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.unit.dp
import com.davidclark.retronano.Nav
import com.davidclark.retronano.RetroNanoApp
import com.davidclark.retronano.Route
import com.davidclark.retronano.library.Pictures
import com.davidclark.retronano.library.lookup.Lookup
import androidx.compose.foundation.Image
import androidx.compose.foundation.layout.size
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.layout.ContentScale
import com.davidclark.retronano.library.TitleListWriter
import com.davidclark.retronano.play.ConnectorShell
import com.davidclark.retronano.KeepScreenOnWhile
import com.davidclark.retronano.link.LinkMode
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/** Add a title (as the web launcher's Add, without its look-ups and program archives): its disks from the phone
 *  (.adf, .adz, or a .zip of them), name and details, machine, pictures. The disks go onto the card, the title into
 *  the list for every device. */
@Composable
fun AddScreen(app: RetroNanoApp, nav: Nav, systemId: String, sectionId: String, onBack: () -> Unit) {
    val session = app.session(systemId)
    val library = session.library
    val host = app.store.system(systemId)?.telnetHosts?.firstOrNull()
    // list changes, disks and pictures go over WiFi when the system has an address: no Bluetooth tries first
    val listShell = remember(host) { ConnectorShell(app.connector, systemId, if (host == null) LinkMode.AUTO else LinkMode.WIFI) }
    val writer = remember(host) { TitleListWriter(listShell, host, session.sync) }
    val context = app.applicationContext
    val sectionName = when (sectionId) { "games" -> "game"; "demos" -> "demo"; else -> "utility" }

    var title by rememberSaveable { mutableStateOf("") }
    var developer by rememberSaveable { mutableStateOf("") }
    var publisher by rememberSaveable { mutableStateOf("") }
    var year by rememberSaveable { mutableStateOf("") }
    var description by rememberSaveable { mutableStateOf("") }
    var aga by rememberSaveable { mutableStateOf(false) }
    var machine by rememberSaveable { mutableStateOf<String?>(null) }
    var diskUris by rememberSaveable { mutableStateOf(listOf<String>()) }
    var coverUri by rememberSaveable { mutableStateOf<String?>(null) }
    var shotUri by rememberSaveable { mutableStateOf<String?>(null) }
    var busy by remember { mutableStateOf<String?>(null) }
    var message by remember { mutableStateOf<String?>(null) }
    var machineMenu by remember { mutableStateOf(false) }
    // found by Look up (OpenRetro, the Internet Archive's manuals): used unless a picture is chosen on the phone
    var foundCover by remember { mutableStateOf<ByteArray?>(null) }
    var foundShot by remember { mutableStateOf<ByteArray?>(null) }
    var foundManual by remember { mutableStateOf<Pair<String, String>?>(null) }
    var lookupNote by remember { mutableStateOf<String?>(null) }

    /** Fills the empty fields, the pictures not chosen and the manual from the look-up (as the web launcher's). */
    fun lookUp() {
        val t = title.trim()
        if (t.isEmpty()) { message = "Type its title first."; return }
        message = null; lookupNote = null; busy = "Looking up..."
        app.scope.launch {
            try {
                val f = Lookup.game(t, TitleListWriter.folderOf(t), aga) { busy = it }
                if (developer.isBlank()) f.developer?.let { developer = it }
                if (publisher.isBlank()) f.publisher?.let { publisher = it }
                if (year.isBlank()) f.year?.takeIf { Regex("^\\d{4}$").matches(it) }?.let { year = it }
                if (description.isBlank()) f.description?.let { description = it }
                foundCover = f.cover; foundShot = f.shot
                foundManual = f.manualUrl?.let { it to (f.manualLabel ?: "Manual") }
                lookupNote = when {
                    f.nothing -> "Nothing found for $t on OpenRetro or in the manuals collection."
                    else -> listOfNotNull(
                        f.match?.let { if (it == "exact") "Found on OpenRetro." else "Found on OpenRetro as ${it.removePrefix("approximate: ")}: check it is the same game." }
                            ?: "Not on OpenRetro.",
                        if (f.cover != null || f.shot != null) "Pictures: " + listOfNotNull(f.cover?.let { "cover" }, f.shot?.let { "screenshot" }).joinToString(", ") + "." else null,
                        foundManual?.let { "Manual: ${it.second}." }).joinToString(" ")
                }
            } catch (e: Exception) {
                lookupNote = "Look up failed: ${e.message}"
            } finally {
                busy = null
            }
        }
    }

    fun nameOf(u: String): String = runCatching {
        context.contentResolver.query(Uri.parse(u), arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use { c ->
            if (c.moveToFirst()) c.getString(0) else null
        }
    }.getOrNull() ?: Uri.parse(u).lastPathSegment ?: u

    val pickDisks = rememberLauncherForActivityResult(ActivityResultContracts.OpenMultipleDocuments()) { uris ->
        if (uris.isNotEmpty()) {
            diskUris = uris.map { it.toString() }
            // the name from the first file, when none is typed yet ("Lure_Disk1.adf" -> "Lure")
            if (title.isBlank()) title = nameOf(diskUris.first()).substringBeforeLast('.')
                .replace(Regex("(?i)[ _-]*(disk|disc)[ _-]*\\d+$"), "").trim()
        }
    }

    fun add() {
        val (d, why) = TitleListWriter.check(TitleListWriter.Details(title, developer, publisher, year, description, aga))
        if (d == null) { message = why; return }
        if (diskUris.isEmpty()) { message = "Choose its disks."; return }
        message = null; busy = "Reading the disks..."
        app.scope.launch {
            try {
                val disks = withContext(Dispatchers.IO) {
                    diskUris.map { u -> nameOf(u) to context.contentResolver.openInputStream(Uri.parse(u))!!.use { it.readBytes() } }
                        .sortedBy { it.first.lowercase() }
                        .flatMap { (n, b) -> TitleListWriter.disksIn(n, b) }
                }
                busy = "Making the pictures..."
                val pictures = withContext(Dispatchers.Default) {
                    fun pic(u: String?, found: ByteArray?): Bitmap? = u?.let { Pictures.load(context, Uri.parse(it)) }
                        ?: found?.let { android.graphics.BitmapFactory.decodeByteArray(it, 0, it.size) }
                    Pictures.files(sectionId, pic(coverUri, foundCover), pic(shotUri, foundShot))
                }
                val t = writer.add(sectionId, d, machine, disks.map { it.second }, pictures,
                    library.titles(sectionId), { busy = it }, manual = foundManual)
                // open its page once this phone's copy of the list has it (else the page has nothing to show)
                busy = "Waiting for the title list on this phone to show it..."
                val waitUntil = System.currentTimeMillis() + 30_000
                while (true) {
                    library.reloadIfChanged()
                    if (library.current(t) != null || System.currentTimeMillis() >= waitUntil) break
                    if (host != null && !session.sync.isActive) session.sync.syncSoon(host)
                    delay(1000)
                }
                busy = null
                nav.pop()
                nav.push(Route.Title(systemId, library.current(t) ?: t))
            } catch (e: TitleListWriter.Changed) {
                message = "Not added: the list changed on another device meanwhile. Try again."
            } catch (e: Exception) {
                message = "Not added: ${e.message}"
            } finally {
                busy = null
            }
        }
    }

    KeepScreenOnWhile(busy != null)    // the phone asleep stops its WiFi: the copy would fail
    AmigaPage("Add a $sectionName", onBack) { pad ->
        Column(Modifier.fillMaxSize().padding(pad).verticalScroll(rememberScrollState()).padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(12.dp)) {
            Panel("Disks") {
                if (diskUris.isEmpty()) Caption("One .adf per disk (880K), .adz, or a .zip of them; in name order.")
                else diskUris.forEachIndexed { i, u -> Caption("${i + 1}. ${nameOf(u)}") }
                AmigaButton(if (diskUris.isEmpty()) "Choose disks" else "Choose again", { pickDisks.launch(arrayOf("*/*")) },
                    Modifier.fillMaxWidth())
            }
            AddField("Title", title) { title = it }
            if (sectionId == "games") {
                AmigaButton("🔍  Look up cover, screenshot, details, manual", { lookUp() }, Modifier.fillMaxWidth(),
                    compact = true, enabled = busy == null && title.isNotBlank())
                lookupNote?.let { Caption(it) }
            }
            AddField("Developer", developer) { developer = it }
            AddField("Publisher", publisher) { publisher = it }
            AddField("Year", year, number = true) { year = it }
            AddField("Description", description, lines = 5) { description = it }
            Row(verticalAlignment = Alignment.CenterVertically) {
                Checkbox(aga, { aga = it }, colors = CheckboxDefaults.colors(checkedColor = Theme.accent, uncheckedColor = Theme.text))
                Text("AGA (needs an A1200)", color = Theme.text)
            }
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                Text("Machine", color = Theme.text)
                Column {
                    AmigaButton(machine ?: "Default (A500; A1200 for AGA)", { machineMenu = true })
                    DropdownMenu(machineMenu, { machineMenu = false }) {
                        DropdownMenuItem({ Text("Default (A500; A1200 for AGA)") }, { machine = null; machineMenu = false })
                        for (p in library.system.profiles) DropdownMenuItem({ Text(p) }, { machine = p; machineMenu = false })
                    }
                }
            }
            if (sectionId == "games") {
                AddPicture("Cover", coverUri, foundCover) { coverUri = it; if (it == null) foundCover = null }
                AddPicture("Screenshot", shotUri, foundShot) { shotUri = it; if (it == null) foundShot = null }
                foundManual?.let { (_, label) ->
                    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                        Text("Manual: $label (found)", color = Theme.text, modifier = Modifier.weight(1f))
                        AmigaButton("Clear", { foundManual = null })
                    }
                }
            } else {
                AddPicture("Picture", shotUri, null) { shotUri = it }
            }
            Caption("The disks go onto the Tang's card and the $sectionName into the title list: every screen, phone and " +
                "the web launcher shows it within seconds. LHA archives or program files: use the web launcher.")
            message?.let { Caption(it, Theme.warn) }
            busy?.let { Busy(it) }
            Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                AmigaButton("Add", { add() }, Modifier.weight(1f), primary = true, enabled = busy == null)
                AmigaButton("Cancel", onBack, Modifier.weight(1f), enabled = busy == null)
            }
        }
    }
}

@Composable
private fun AddPicture(label: String, chosen: String?, found: ByteArray?, onChoose: (String?) -> Unit) {
    val pick = rememberLauncherForActivityResult(ActivityResultContracts.PickVisualMedia()) { uri ->
        if (uri != null) onChoose(uri.toString())
    }
    // the picture that will be used: the one chosen on the phone, else the one the look-up found
    val shown = remember(found) { found?.let { runCatching { android.graphics.BitmapFactory.decodeByteArray(it, 0, it.size)?.asImageBitmap() }.getOrNull() } }
    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
        if (chosen == null && shown != null) Image(shown, label, Modifier.size(64.dp), contentScale = ContentScale.Fit)
        Text("$label: ${if (chosen != null) "chosen" else if (found != null) "found" else "none"}", color = Theme.text, modifier = Modifier.weight(1f))
        AmigaButton("Choose", { pick.launch(PickVisualMediaRequest(ActivityResultContracts.PickVisualMedia.ImageOnly)) })
        if (chosen != null || found != null) AmigaButton("Clear", { onChoose(null) })
    }
}

@Composable
private fun AddField(label: String, value: String, number: Boolean = false, lines: Int = 1, onChange: (String) -> Unit) {
    OutlinedTextField(value, onChange, Modifier.fillMaxWidth(), label = { Text(label) }, singleLine = lines == 1,
        minLines = lines, colors = searchColors(),
        keyboardOptions = if (number) KeyboardOptions(keyboardType = KeyboardType.Number) else KeyboardOptions.Default)
}
