package com.davidclark.retronano.ui

import com.davidclark.retronano.KeepScreenOnWhile
import com.davidclark.retronano.link.LinkMode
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
import com.davidclark.retronano.RetroNanoApp
import com.davidclark.retronano.library.CatalogTitle
import com.davidclark.retronano.library.TitleListWriter
import com.davidclark.retronano.play.ConnectorShell
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlinx.coroutines.Dispatchers
import android.graphics.Bitmap
import android.net.Uri
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.PickVisualMediaRequest
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.Image
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.width
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import com.davidclark.retronano.library.Pictures

/** Edit a title (as the web launcher's Edit): name, developer, publisher, year, description, AGA, and its pictures (a
 *  game's cover and screenshot; a demo's or utility's one picture), made on the phone in every size the screens use.
 *  Saved into the title list through the Pico, for every device; refused if another device changed it first. */
@Composable
fun EditScreen(app: RetroNanoApp, systemId: String, opened: CatalogTitle, onBack: () -> Unit) {
    val session = app.session(systemId)
    val library = session.library
    val host = app.store.system(systemId)?.telnetHosts?.firstOrNull()
    // list changes, disks and pictures go over WiFi when the system has an address: no Bluetooth tries first
    val listShell = remember(host) { ConnectorShell(app.connector, systemId, if (host == null) LinkMode.AUTO else LinkMode.WIFI) }
    val writer = remember(host) { TitleListWriter(listShell, host, session.sync) }
    // the details as the list has them when the page opens; saved at the rev read then
    val start = remember { library.current(opened) ?: opened }
    var title by rememberSaveable { mutableStateOf(start.title) }
    var developer by rememberSaveable { mutableStateOf(start.developer ?: "") }
    var publisher by rememberSaveable { mutableStateOf(start.publisher ?: "") }
    var year by rememberSaveable { mutableStateOf(start.year ?: "") }
    var description by rememberSaveable { mutableStateOf(start.description ?: start.about ?: "") }
    var aga by rememberSaveable { mutableStateOf(start.aga == true) }
    // its own disks' names (a Workbench it boots first, "WB", is not one); blank: its number ("Disk N")
    val diskNames = remember {
        androidx.compose.runtime.mutableStateListOf(*start.disks.orEmpty().filter { it.label != "WB" }
            .mapIndexed { i, d -> if (d.label.trim() == "${i + 1}") "" else d.label }.toTypedArray())
    }
    val games = start.section == "games"
    var coverUri by rememberSaveable { mutableStateOf<String?>(null) }
    var shotUri by rememberSaveable { mutableStateOf<String?>(null) }
    var saving by remember { mutableStateOf(false) }
    var step by remember { mutableStateOf<String?>(null) }     // what saving is doing now
    var message by remember { mutableStateOf<Pair<String, Boolean>?>(null) }   // text, is a problem

    val canRevert = remember { writer.canRevert(start) }

    /** The pictures as they were before this phone first changed them (kept on the phone), back on the card. */
    fun revert() {
        val rec = start.record ?: return
        saving = true; message = null
        app.scope.launch {
            try {
                writer.revertPictures(start, rec)
                library.reloadIfChanged()
                saving = false
                onBack()
            } catch (e: TitleListWriter.Changed) {
                message = "Not reverted: ${start.title} was changed on another device meanwhile. Go back, open it again and try again." to true
            } catch (e: Exception) {
                message = "Not reverted: ${e.message}" to true
            } finally {
                saving = false
            }
        }
    }

    fun save() {
        val (d, why) = TitleListWriter.check(TitleListWriter.Details(title, developer, publisher, year, description, aga,
            diskNames = diskNames.toList().takeIf { it.isNotEmpty() }))
        if (d == null) { message = (why ?: "Not saved") to true; return }
        val rec = start.record ?: run { message = "This title has no record in the list." to true; return }
        saving = true; message = null
        val context = app.applicationContext
        app.scope.launch {
            try {
                step = "Making the pictures..."
                val files = withContext(Dispatchers.Default) {
                    fun pic(u: String?): Bitmap? = u?.let { Pictures.load(context, Uri.parse(it)) }
                    Pictures.files(start.section, pic(coverUri), pic(shotUri))
                }
                val withText = TitleListWriter.withDetails(rec, d)
                if (files.isEmpty()) {
                    step = "Putting it in the title list..."
                    writer.put(start, withText)
                } else writer.putPictures(start, withText, files) { step = it }
                library.reloadIfChanged()
                saving = false
                onBack()
            } catch (e: TitleListWriter.Changed) {
                message = "Not saved: ${start.title} was changed on another device meanwhile. Go back, open it again and redo the edit." to true
            } catch (e: Exception) {
                message = "Not saved: ${e.message}" to true
            } finally {
                saving = false; step = null
            }
        }
    }

    KeepScreenOnWhile(saving)          // the phone asleep stops its WiFi: the pictures would fail
    AmigaPage("Edit ${start.title}", onBack) { pad ->
        Column(Modifier.fillMaxSize().padding(pad).verticalScroll(rememberScrollState()).padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(12.dp)) {
            Field("Title", title) { title = it }
            Field("Developer", developer) { developer = it }
            Field("Publisher", publisher) { publisher = it }
            Field("Year", year, number = true) { year = it }
            Field("Description", description, lines = 6) { description = it }
            Row(verticalAlignment = Alignment.CenterVertically) {
                Checkbox(aga, { aga = it }, colors = CheckboxDefaults.colors(checkedColor = Theme.accent, uncheckedColor = Theme.text))
                Text("AGA (needs an A1200)", color = Theme.text)
            }
            if (diskNames.isNotEmpty()) {
                Text("Disk names", color = Theme.text)
                diskNames.forEachIndexed { i, v ->
                    OutlinedTextField(v, { if (it.length <= TitleListWriter.DISK_LABEL_MAX) diskNames[i] = it }, Modifier.fillMaxWidth(),
                        label = { Text("Disk ${i + 1}") }, placeholder = { Text("Disk ${i + 1}") }, singleLine = true,
                        colors = searchColors())
                }
                Caption("Up to ${TitleListWriter.DISK_LABEL_MAX} characters; blank: Disk 1, Disk 2... (e.g. Workbench, Fonts, Save)")
            }
            if (games) {
                PictureChoice(library, "Cover", start.cover, coverUri) { coverUri = it }
                PictureChoice(library, "Screenshot", start.shot, shotUri) { shotUri = it }
            } else {
                PictureChoice(library, "Picture", start.shot ?: start.cover, shotUri) { shotUri = it }
            }
            Caption("Saved in the title list on the Tang's card: every screen, phone and the web launcher shows it within " +
                "seconds. The disks and machine stay as they are; a picture not chosen again stays too.")
            if (canRevert) {
                AmigaButton("↶  Revert pictures", { revert() }, Modifier.fillMaxWidth(), enabled = !saving && start.record != null)
                Caption("Puts back the pictures ${start.title} had before this phone first changed them (kept on this " +
                    "phone). The other changes on this page are not saved by it.")
            }
            message?.let { (m, bad) -> Caption(m, if (bad) Theme.warn else Theme.text) }
            if (saving) Busy(step ?: app.connector.activity ?: "Saving...")
            Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                AmigaButton("Save", { save() }, Modifier.weight(1f), primary = true, enabled = !saving && start.record != null)
                AmigaButton("Cancel", onBack, Modifier.weight(1f), enabled = !saving)
            }
        }
    }
}

/** A picture: the one it has (or the one chosen, not saved yet) and a button to choose another from the phone. */
@Composable
private fun PictureChoice(library: com.davidclark.retronano.library.Library, label: String, current: String?, chosen: String?, onChoose: (String?) -> Unit) {
    val context = LocalContext.current
    val pick = rememberLauncherForActivityResult(ActivityResultContracts.PickVisualMedia()) { uri ->
        if (uri != null) onChoose(uri.toString())
    }
    var shown by remember { mutableStateOf<ImageBitmap?>(null) }
    LaunchedEffect(chosen, current) {
        shown = if (chosen != null) {
            withContext(Dispatchers.Default) {
                runCatching { Pictures.fit(Pictures.load(context, Uri.parse(chosen)), 480, 480).asImageBitmap() }.getOrNull()
            }
        } else library.image(current, 480)
    }
    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
        shown?.let { Image(it, label, Modifier.width(96.dp).height(96.dp), contentScale = ContentScale.Fit) }
            ?: Text("none", color = Theme.text, modifier = Modifier.width(96.dp))
        Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(6.dp)) {
            Text(label + if (chosen != null) " (new: saved with Save)" else "", color = Theme.text)
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                AmigaButton("Choose", { pick.launch(PickVisualMediaRequest(ActivityResultContracts.PickVisualMedia.ImageOnly)) })
                if (chosen != null) AmigaButton("Undo", { onChoose(null) })
            }
        }
    }
}

@Composable
private fun Field(label: String, value: String, number: Boolean = false, lines: Int = 1, onChange: (String) -> Unit) {
    OutlinedTextField(value, onChange, Modifier.fillMaxWidth(), label = { Text(label) }, singleLine = lines == 1,
        minLines = lines, colors = searchColors(),
        keyboardOptions = if (number) KeyboardOptions(keyboardType = KeyboardType.Number) else KeyboardOptions.Default)
}
