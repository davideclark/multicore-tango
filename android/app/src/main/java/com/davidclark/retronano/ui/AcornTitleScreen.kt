package com.davidclark.retronano.ui

import android.content.ActivityNotFoundException
import android.content.Intent
import android.net.Uri
import android.widget.Toast
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.PickVisualMediaRequest
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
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
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.davidclark.retronano.Nav
import com.davidclark.retronano.RetroNanoApp
import com.davidclark.retronano.Route
import com.davidclark.retronano.library.AcornChanges
import com.davidclark.retronano.library.AcornEditor
import com.davidclark.retronano.library.AcornTitles
import com.davidclark.retronano.library.CatalogTitle
import com.davidclark.retronano.library.Pictures
import com.davidclark.retronano.play.AcornPads
import com.davidclark.retronano.play.AcornPlay
import com.davidclark.retronano.play.Cores
import com.davidclark.retronano.play.PadMap
import com.davidclark.retronano.play.StepsError
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import java.time.LocalDate

/** An Acorn title: what the web launcher's page has, in the order of the Amiga's. */
@OptIn(ExperimentalLayoutApi::class)
@Composable
fun AcornTitleScreen(app: RetroNanoApp, nav: Nav, systemId: String, opened: CatalogTitle, onBack: () -> Unit) {
    val session = app.session(systemId)
    val library = session.acornLibrary
    val changes = session.acornChanges
    val jobs = remember { AcornJobs(app, session) }
    val context = LocalContext.current
    KeepAcornFresh(app, session)
    // the title as the list has it now, with this phone's changes on top
    val now = library.current(opened)
    val t = changes.view(now ?: opened)
    val gone = now == null && library.isLoaded
    val rec = t.record ?: JsonObject(emptyMap())
    val machine = AcornPlay.machineOf(rec)
    val number = AcornTitles.disk(t)
    val disk = number?.let { library.acornDisks[it]?.record }
    val start = remember(rec, machine) { try { AcornPlay.startOf(rec, machine) } catch (_: StepsError) { null } }
    val diskStart = remember(disk, machine) { disk?.let { try { AcornPlay.startOf(it, machine) } catch (_: StepsError) { null } } }
    val lists = start != null && AcornPlay.onlyLists(start)
    val shot = rememberPicture(library, t.shot)
    val fav = AcornTitles.id(t) in changes.favourites
    val tested = AcornTitles.tested(rec)
    fun toast(s: String) = Toast.makeText(context, s, Toast.LENGTH_SHORT).show()

    AmigaPage(t.title, onBack, actions = {
        TextButton({
            changes.change(t, "fav", if (fav) null else AcornChanges.ON)
            toast(if (!fav) "Added to favourites" else "Taken out of favourites")
        }) { Text(if (fav) "★" else "☆", color = Theme.star, fontSize = 24.sp) }
    }) { pad ->
        Column(Modifier.fillMaxSize().padding(pad).verticalScroll(rememberScrollState()).padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(16.dp)) {
            UnsavedLine(app, session)
            if (shot != null) Image(shot, "Screenshot", contentScale = ContentScale.Fit, modifier = Modifier.fillMaxWidth().heightIn(max = 260.dp)
                .clip(RoundedCornerShape(8.dp)).border(1.dp, Theme.button, RoundedCornerShape(8.dp)))
            Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
                Text(t.title, fontSize = 22.sp, fontWeight = FontWeight.Bold, color = Theme.text)
                if (t.section != "disks") t.publisher?.let { Labeled("Publisher", it) }
                AcornTitles.genre(rec)?.let { Labeled("Kind", it) }
                AcornTitles.collections(rec)?.takeIf { it.isNotEmpty() }?.let { Labeled("Collection", it) }
                number?.let { n -> Labeled("Disk", "$n" + (disk?.let { AcornTitles.name(it) }?.let { " ($it)" } ?: "")) }
                disk?.let { AcornTitles.second(it) }?.let { Labeled("Second side", "disk $it, in drive 2") }
                disk?.let { AcornTitles.first(it) }?.let { Labeled("First side", "disk $it, in drive 0") }
                Labeled("Machine", Cores.name(machine))
            }
            PictureButtons(jobs, t, rec, enabled = !gone)
            if (gone) Text("This title has been removed from the list (on another launcher).", color = Theme.warn, fontWeight = FontWeight.SemiBold)
            if (lists) Text("This disk doesn't start by itself: pick a program below.", color = Theme.accent)

            Column(Modifier.fillMaxWidth().background(Theme.head, RoundedCornerShape(14.dp)).padding(14.dp),
                verticalArrangement = Arrangement.spacedBy(12.dp)) {
                val ready = jobs.running == null && library.acornSystem != null && !gone
                AmigaButton(if (lists) "INSERT AND LIST" else "PLAY", { jobs.play("Play ${t.title}", t, machine) { start!! } },
                    Modifier.fillMaxWidth(), primary = true, big = true, enabled = ready && start != null)
                if (t.section != "disks" && diskStart != null && diskStart != start && !AcornPlay.onlyLists(diskStart))
                    AmigaButton("Disk's own menu", { jobs.play("Start the disk", t, machine) { diskStart } }, Modifier.fillMaxWidth(), enabled = ready)
                JobView(session, jobs, app)
            }

            val mapped = AcornPlay.controls(rec).values.sumOf { it.size }
            AmigaButton("🎮  Controls: " + if (mapped > 0) "$mapped mapped" else "map the controller's buttons",
                { nav.push(Route.AcornControls(systemId, t)) }, Modifier.fillMaxWidth())
            AmigaButton(if (tested != null) "✓ Tested on $tested" else "Mark as tested", {
                changes.change(t, "tested", if (tested != null) null else LocalDate.now().toString())
                toast(if (tested == null) "Marked as tested" else "No longer marked as tested")
            }, Modifier.fillMaxWidth(), on = tested != null)

            EditablePanel("How to start and play", AcornTitles.notes(rec), "note", 2000, "For example: press Space, then J, then fire") {
                changes.change(t, "notes", it)
            }
            EditablePanel("About", AcornTitles.about(rec), "description", 4000, "What kind of game is it?", below = {
                val url = AcornTitles.wikiUrl(rec)
                if (AcornTitles.ownAbout(rec) == null && url != null) Text("From \"${AcornTitles.wikiTitle(rec)}\" on Wikipedia (CC BY-SA 4.0)",
                    color = Theme.accent, fontSize = 12.sp, modifier = Modifier.clickable {
                        try { context.startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(url))) }
                        catch (_: ActivityNotFoundException) { toast("No app on this phone opens web links") }
                    })
            }) { changes.change(t, "about", it.takeIf { x -> x != AcornTitles.wikiText(rec) }) }

            if (number != null) Panel("Machine") {
                FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    for (m in listOf("beeb", "master", "electron")) AmigaButton(Cores.name(m), {
                        if (m != machine) changes.change(t, "machine", m.takeIf { it != AcornTitles.profile(rec) })
                    }, on = m == machine, compact = true)
                }
                if (machine != AcornTitles.profile(rec)) Caption("Chosen for it, on every launcher (its own: ${Cores.name(AcornTitles.profile(rec))}).")
            }
            disk?.let { d ->
                val files = remember(d) { AcornPlay.files(d).filter { it.runs } }
                Panel("Programs on the disk") {
                    if (files.isEmpty()) Caption("None.")
                    FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                        for (f in files) AmigaButton(f.name.removePrefix("$."), {
                            jobs.play("Run ${f.name}", t, machine) { AcornPlay.Start(listOf(AcornPlay.fileLine(d, f)), false) }
                        }, compact = true, enabled = jobs.running == null)
                    }
                }
                val others = remember(library.sections, number) {
                    library.sections.values.flatten().filter { AcornTitles.disk(it) == number && it.section != "atom" }
                }.filter { AcornTitles.id(it) != AcornTitles.id(t) }
                if (others.isNotEmpty()) Panel("Also on this disk") {
                    for (o in others.sortedBy { it.title.lowercase() }) Text("${o.title}  ›", color = Theme.accent,
                        modifier = Modifier.fillMaxWidth().clickable { nav.push(Route.AcornTitle(systemId, o)) }.padding(vertical = 6.dp))
                }
            }
            AcornTitles.instructions(rec)?.let { text ->
                var open by rememberSaveable { mutableStateOf(false) }
                Panel("Instructions from the disk") {
                    Text(if (open) text else text.lines().take(6).joinToString("\n"), color = Theme.text, fontFamily = FontFamily.Monospace, fontSize = 12.sp)
                    AmigaButton(if (open) "Less" else "Read all", { open = !open }, compact = true)
                }
            }
            Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                AmigaButton("Break", { jobs.reset(false) }, Modifier.weight(1f), enabled = jobs.running == null)
                AmigaButton("Reset", { jobs.reset(true) }, Modifier.weight(1f), enabled = jobs.running == null)
            }
        }
    }
}

/** Change, Remove, Original picture: on the card, for every launcher. */
@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun PictureButtons(jobs: AcornJobs, t: CatalogTitle, rec: JsonObject, enabled: Boolean) {
    val context = LocalContext.current
    val pick = rememberLauncherForActivityResult(ActivityResultContracts.PickVisualMedia()) { uri ->
        if (uri != null) jobs.edit("Change the picture", restarts = false) { editor, _, say ->
            say("Making the picture's sizes")
            val b = withContext(Dispatchers.IO) { Pictures.load(context, uri) }
            editor.setPicture(t, AcornEditor.Picture.New(b), say)
        }
    }
    val on = enabled && jobs.running == null
    FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
        AmigaButton(if (t.shot == null) "Add picture" else "Change picture",
            { pick.launch(PickVisualMediaRequest(ActivityResultContracts.PickVisualMedia.ImageOnly)) }, compact = true, enabled = on)
        if (t.shot != null) AmigaButton("Remove picture", {
            jobs.edit("Remove the picture", restarts = false) { editor, _, say -> editor.setPicture(t, AcornEditor.Picture.None, say) }
        }, compact = true, enabled = on)
        if (AcornEditor.hasOriginal(rec)) AmigaButton("Original picture", {
            jobs.edit("Original picture", restarts = false) { editor, _, say -> editor.setPicture(t, AcornEditor.Picture.Original, say) }
        }, compact = true, enabled = on)
    }
}

/** A text of the title with its own Edit; saved in the title list for every launcher. */
@Composable
private fun EditablePanel(name: String, text: String?, what: String, max: Int, hint: String, below: @Composable () -> Unit = {},
                          save: (String) -> Unit) {
    var draft by rememberSaveable { mutableStateOf<String?>(null) }
    Panel(name) {
        val d = draft
        if (d == null) {
            if (text != null) Text(text, color = Theme.text)
            below()
            AmigaButton((if (text == null) "Add " else "Edit ") + what, { draft = text ?: "" }, compact = true)
        } else {
            OutlinedTextField(d, { if (it.length <= max) draft = it }, Modifier.fillMaxWidth(), minLines = 4, placeholder = { Text(hint) },
                colors = searchColors())
            Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                AmigaButton("Save $what", { save(d.trim()); draft = null }, compact = true, primary = true)
                AmigaButton("Cancel", { draft = null }, compact = true)
            }
        }
    }
}

/** What the controller's buttons do in this title: kept in its record, sent to the Pico with every Play. */
@OptIn(ExperimentalLayoutApi::class)
@Composable
fun AcornControlsScreen(app: RetroNanoApp, systemId: String, opened: CatalogTitle, onBack: () -> Unit) {
    val session = app.session(systemId)
    val changes = session.acornChanges
    val jobs = remember { AcornJobs(app, session) }
    KeepAcornFresh(app, session)
    val t = changes.view(session.acornLibrary.current(opened) ?: opened)
    val rec = t.record ?: JsonObject(emptyMap())
    val machine = AcornPlay.machineOf(rec)
    val all = AcornPlay.controls(rec)
    var player by rememberSaveable { mutableStateOf("1") }
    var picking by remember { mutableStateOf<PadMap.Input?>(null) }
    val map = all[player] ?: emptyMap()
    val live = session.board.live == AcornTitles.id(t)

    fun save(maps: Map<String, Map<String, String>>) {
        val value = JsonObject(maps.filterValues { it.isNotEmpty() }.toSortedMap().mapValues { (_, m) -> JsonObject(m.mapValues { JsonPrimitive(it.value) }) })
        changes.change(t, "controls", value)
        if (live) jobs.sendControls(changes.view(session.acornLibrary.current(opened) ?: opened), quiet = true)
    }

    AmigaPage("Controls: ${t.title}", onBack) { pad ->
        Column(Modifier.fillMaxSize().padding(pad).verticalScroll(rememberScrollState()).padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(14.dp)) {
            UnsavedLine(app, session)
            Segmented(listOf("1" to "Controller 1", "2" to "Controller 2"), player) { player = it }
            Text(if (live) "This game was started last: changes work straight away." else "Saved for this game: they work the next time you Play it.",
                color = Theme.text)
            Caption("Until a left-stick direction is mapped, the D-pad's mappings work from the stick too.")
            FlowRow(horizontalArrangement = Arrangement.spacedBy(10.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                for (input in PadMap.shownInputs(true)) {
                    val v = map[input.id]
                    val shape = RoundedCornerShape(12.dp)
                    Column(Modifier.widthIn(min = 150.dp).background(Theme.button, shape)
                        .border(if (v == null) 1.dp else 2.dp, if (v == null) Theme.text.copy(alpha = 0.5f) else Theme.accent, shape)
                        .clickable { picking = input }.padding(10.dp), verticalArrangement = Arrangement.spacedBy(4.dp)) {
                        Text(PadMap.label(input, true), fontWeight = FontWeight.SemiBold, color = Theme.text)
                        Text(v?.let { AcornPads.target(machine, it) } ?: AcornPads.unmapped(input.id, map),
                            color = if (v == null) Theme.dim else Theme.accent, fontSize = 12.sp, maxLines = 1, overflow = TextOverflow.Ellipsis)
                    }
                }
            }
            Caption("Tap a button to map it to a key of the ${Cores.name(machine)} or a joystick action.")
            JobView(session, jobs, app)
            AmigaButton("Send to the controller now", { jobs.sendControls(t) }, compact = true, enabled = jobs.running == null)
            AmigaButton("Clear all (both controllers)", { save(emptyMap()) }, compact = true, enabled = all.isNotEmpty())
        }
    }

    picking?.let { input ->
        KeyPicker(PadMap.label(input, true), player, map[input.id], AcornPads.unmapped(input.id, map - input.id), onDismiss = { picking = null },
            actions = AcornPads.actions, keysOf = "${Cores.name(machine)} keys", rows = AcornPads.keys(machine), where = "on controller $player") { target ->
            picking = null
            save(all + (player to (if (target == null) map - input.id else map + (input.id to target))))
        }
    }
}
