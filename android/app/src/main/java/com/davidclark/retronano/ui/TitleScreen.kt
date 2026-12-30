package com.davidclark.retronano.ui

import com.davidclark.retronano.link.LinkMode
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.davidclark.retronano.Nav
import com.davidclark.retronano.RetroNanoApp
import com.davidclark.retronano.Route
import com.davidclark.retronano.library.CatalogIndex
import com.davidclark.retronano.library.CatalogTitle
import com.davidclark.retronano.play.ConnectorShell
import com.davidclark.retronano.play.Cores
import com.davidclark.retronano.play.Machines
import com.davidclark.retronano.play.DrivePlan
import com.davidclark.retronano.play.Slot
import androidx.compose.foundation.layout.FlowRow
import com.davidclark.retronano.library.TitleListWriter
import com.davidclark.retronano.play.StepLog
import com.davidclark.retronano.play.Steps
import com.davidclark.retronano.library.UpdateFloppy
import androidx.compose.runtime.rememberCoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

/** A title: pictures, details, Play (Boot for a Workbench), the machine, Disks (DF0/DF1: insert, eject, write
 *  protection, My disks) and Reset. Port of ios/RetroNano Views/TitleView.swift. */
@OptIn(androidx.compose.foundation.layout.ExperimentalLayoutApi::class)
@Composable
fun TitleScreen(app: RetroNanoApp, nav: Nav, systemId: String, opened: CatalogTitle, onBack: () -> Unit) {
    val session = app.session(systemId)
    val library = session.library
    val drives = session.drives
    val shell = remember { ConnectorShell(app.connector, systemId) }
    KeepListFresh(app, systemId)
    // the title as the list has it now: a change made on any device shows here within seconds
    val now = library.current(opened)
    val title = now ?: opened
    val gone = now == null && library.isLoaded
    val machines = library.system.machines
    val host = app.store.system(systemId)?.telnetHosts?.firstOrNull()
    // changes to the list over WiFi when it has an address (Remove and pictures need it anyway; no Bluetooth tries)
    val writer = remember(host) {
        TitleListWriter(ConnectorShell(app.connector, systemId, if (host == null) LinkMode.AUTO else LinkMode.WIFI), host, session.sync)
    }
    /** A machine chosen here, shown at once until the list has it (or the Pico refused it). */
    var machinePending by remember { mutableStateOf<String?>(null) }
    var running by remember { mutableStateOf<String?>(null) }
    var lastLog by remember { mutableStateOf<StepLog?>(null) }
    var lastAction by remember { mutableStateOf("") }
    var confirmReset by remember { mutableStateOf(false) }
    var confirmRemove by remember { mutableStateOf(false) }
    var removing by remember { mutableStateOf(false) }
    var removeMessage by remember { mutableStateOf<String?>(null) }
    var machineMenu by remember { mutableStateOf(false) }
    /** Update slave sent just now, on this visit: the Amiga is (probably) doing it. */
    var updateJustSent by remember { mutableStateOf(false) }
    /** What the update floppy on the card says (the Amiga writes "done" on it when the copy worked). */
    var updateDone by remember { mutableStateOf(UpdateFloppy.Done.UNKNOWN) }
    val pageScope = rememberCoroutineScope()   // the watch stops when the page goes
    var updateWatch by remember { mutableStateOf<Job?>(null) }
    val context = androidx.compose.ui.platform.LocalContext.current
    fun toast(text: String) = android.widget.Toast.makeText(context, text, android.widget.Toast.LENGTH_LONG).show()

    /** The Amiga finished the update: recorded in the list ("whd.update" -> "whd.updated"), so no device offers it
     *  again (as the screens do). Refused (changed elsewhere first): the page asks again at its next look. */
    suspend fun recordUpdateDone() {
        val t = library.current(opened) ?: return
        val rec = t.record?.let { TitleListWriter.withSlaveUpdated(it) } ?: return
        try {
            writer.put(t, rec)
            library.reloadIfChanged()
            toast("Slave update of ${t.title} recorded")
        } catch (e: TitleListWriter.Changed) {
        } catch (e: Exception) {
            toast("Slave update of ${t.title} not recorded: ${e.message}")
        }
    }

    suspend fun checkUpdateDone() {
        val adf = library.current(opened)?.whd?.update?.adf ?: return
        updateDone = UpdateFloppy.check(host ?: return, adf)
        if (updateDone == UpdateFloppy.Done.DONE) recordUpdateDone()
    }
    LaunchedEffect(Unit) { checkUpdateDone() }
    LaunchedEffect(title.machine) { machinePending = null }
    val profileNow = machinePending ?: title.machineName

    /** The machine for this title, for every device: into the list (lib put). [p] null: its own again. */
    fun chooseMachine(p: String?) {
        val t = title
        val rec = t.record ?: return
        machinePending = p ?: t.profile ?: if (t.aga == true) "A1200" else "A500"
        app.scope.launch {
            try {
                writer.put(t, TitleListWriter.withMachine(rec, p))
                library.reloadIfChanged()
            } catch (e: TitleListWriter.Changed) {
                machinePending = null
                library.reloadIfChanged()
                toast("Machine change for ${t.title} failed: it was changed on another device")
            } catch (e: Exception) {
                machinePending = null
                toast("Machine change for ${t.title} failed: ${e.message}")
            }
        }
    }

    LaunchedEffect(Unit) { if (!drives.loaded) drives.refresh(shell) }

    /** Runs in the app's scope: leaving the page never cuts a Play off between its hold and its release. */
    fun perform(name: String, body: suspend () -> StepLog) {
        running = name; lastAction = name; lastLog = null
        app.scope.launch {
            val log = body()
            lastLog = log
            drives.refresh(shell)
            running = null
        }
    }

    /** Play on the Amiga; a board that runs another machine changes to it first. A machine on the exact-68000 core goes to
     *  that one, except on a board that has only its Amiga. */
    suspend fun playHere(t: com.davidclark.retronano.play.PlayTitle): StepLog {
        val board = session.board
        var core = Machines.coreFor(t.profileName(null), t.options, machines, library.system.cores, library.system.kickstarts)
        val up = com.davidclark.retronano.play.AcornPlay.act(board) { log ->
            if (core != "amiga" && board.refresh().onlyAmiga) core = "amiga"
            if (board.switchTo(core) { board.step = it; log.lines += it }) log.lines += "running: ${Cores.name(core)}"
        }
        if (!up.ok) return up
        val log = Steps.play(t, ConnectorShell(app.connector, systemId, on = setOf(core)), machines)
        log.lines.addAll(0, up.lines)
        return log
    }

    /** Update slave: marked sent only once the Pico took it (as the iPhone), then the floppy is looked at every 5 s
     *  for up to 3 minutes until the Amiga has marked it done. */
    fun updateSlave(m: CatalogIndex.WhdMachine) {
        val t = title.whdUpdatePlayTitle(m) ?: return
        updateJustSent = false
        updateWatch?.cancel()
        perform("Update slave") {
            val log = playHere(t)
            if (log.ok) {
                updateJustSent = true
                updateWatch = pageScope.launch {
                    repeat(36) {
                        delay(5_000)
                        checkUpdateDone()
                        if (updateDone == UpdateFloppy.Done.DONE) { updateJustSent = false; return@launch }
                    }
                }
            }
            log
        }
    }

    // Floppy drives and the disk plan (DrivePlan, as the web launcher's Disks page and the screens): before Play the
    // panel shows and changes which disk Play puts in each drive (saved in the title list for every device); while
    // the game runs (one of its disks in a drive) a tap puts a disk in now and is not saved.
    var drivesPending by remember { mutableStateOf<Int?>(null) }        // chosen here, shown until the list has it
    var planPending by remember { mutableStateOf<List<Slot>?>(null) }
    var savingDisks by remember { mutableStateOf(false) }
    LaunchedEffect(title.libRev) { drivesPending = null; planPending = null }
    val gameDisks = title.disks.orEmpty()
    val defaultDrives = DrivePlan.count(title, machines, useOwn = false)
    val nDrives = drivesPending ?: DrivePlan.count(title, machines)
    val ownDrives = drivesPending?.let { it != defaultDrives } ?: (DrivePlan.own(title) != null)
    val plan = planPending ?: DrivePlan.plan(title, machines, n = nDrives)
    val planOwn = planPending?.let { it != DrivePlan.plan(title, machines, useOwn = false, n = nDrives) } ?: DrivePlan.hasOwnPlan(title)
    val live = drives.loaded && gameDisks.any { it.path in drives.drives }
    if (drives.selected >= nDrives) drives.selected = 0
    val sel = drives.selected
    /** What is in drive [d]: the drives as they are while it runs, else the plan. */
    fun inDrive(d: Int): Slot? = if (live) {
        val p = drives.drives.getOrNull(d).orEmpty()
        val k = gameDisks.indexOfFirst { it.path == p }
        when {
            k >= 0 -> Slot.Disk(k)
            p.isEmpty() -> Slot.Empty
            p.startsWith("${Steps.SAVED_DIR}/") && p.endsWith(".adf") -> Slot.Mine(p.removePrefix("${Steps.SAVED_DIR}/").removeSuffix(".adf"))
            else -> null
        }
    } else plan.getOrNull(d)

    /** A change to the record's "drives" or "plan", for every device (lib put); put back if it is refused. */
    fun saveDisks(what: String, change: (kotlinx.serialization.json.JsonObject) -> kotlinx.serialization.json.JsonObject) {
        val t = title
        val rec = t.record ?: run { drivesPending = null; planPending = null; return }
        savingDisks = true
        app.scope.launch {
            try {
                writer.put(t, change(rec))
                library.reloadIfChanged()
            } catch (e: TitleListWriter.Changed) {
                drivesPending = null; planPending = null
                library.reloadIfChanged()
                toast("$what for ${t.title} failed: it was changed on another device")
            } catch (e: Exception) {
                drivesPending = null; planPending = null
                toast("$what for ${t.title} failed: ${e.message}")
            } finally {
                savingDisks = false
            }
        }
    }
    fun setDrives(n: Int) {
        if (n == nDrives) return
        drivesPending = n
        saveDisks("Drives") { DrivePlan.withDrives(it, title, machines, n) }
    }
    /** [p] null: back to the default plan. */
    fun choosePlan(p: List<Slot>?) {
        if (p == plan) return
        planPending = p ?: DrivePlan.plan(title, machines, useOwn = false, n = nDrives)
        saveDisks("Disk plan") { DrivePlan.withPlan(it, title, machines, p) }
    }

    val cover = rememberPicture(library, title.cover)
    val shot = rememberPicture(library, title.shot)

    val favs = session.favourites
    AmigaPage(title.title, onBack, actions = {
        if (title.entry != null) {   // shown at once, saved on the Pico in the background (put back if it says no)
            val on = favs.isFav(title)
            androidx.compose.material3.TextButton({
                app.scope.launch {
                    val why = favs.set(title, !on, shell)
                    android.widget.Toast.makeText(context, why?.let { "Favourite not saved: $it" }
                        ?: if (!on) "Added to favourites" else "Taken out of favourites", android.widget.Toast.LENGTH_SHORT).show()
                }
            }) { Text(if (on) "★" else "☆", color = Theme.star, fontSize = 24.sp) }
        }
    }) { pad ->
        Column(Modifier.fillMaxSize().padding(pad).verticalScroll(rememberScrollState()).padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(16.dp)) {
            // The cover (or the screenshot, or initials) beside the title and its details.
            Row(horizontalArrangement = Arrangement.spacedBy(14.dp)) {
                Box(Modifier.size(120.dp, 160.dp).clip(RoundedCornerShape(8.dp)).border(2.dp, Theme.text, RoundedCornerShape(8.dp))) {
                    TitlePicture(cover ?: shot, title, Modifier.fillMaxSize())
                }
                Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                    Text(title.title, fontSize = 22.sp, fontWeight = FontWeight.Bold, color = Theme.text)
                    Detail("Developer", title.developer)
                    Detail("Publisher", title.publisher)
                    Detail("Year", title.year)
                    Detail("Machine", if (title.isWorkbench) title.profile else profileNow)
                    if (title.isWorkbench) Detail("Kickstart", title.kickstart)
                    val n = title.disks?.size ?: 0
                    if (n > 0 || title.aga == true) Detail("Disks", "$n" + if (title.aga == true) "  (AGA)" else "")
                    Badges(title)
                }
            }
            if (gone) Text("This title has been removed from the list (on another device).", color = Theme.warn,
                fontWeight = FontWeight.SemiBold)
            title.unsupported?.let { Text("UNSUPPORTED: $it", color = Theme.warn, fontWeight = FontWeight.SemiBold) }
            title.warn?.let { Text("Note: $it", color = Theme.accent, fontWeight = FontWeight.SemiBold) }
            (title.description ?: title.about)?.takeIf { it.isNotEmpty() }?.let { Text(it, color = Theme.text) }
            if (shot != null && cover != null) {
                Image(shot, contentDescription = "Screenshot", contentScale = ContentScale.FillWidth,
                    modifier = Modifier.fillMaxWidth().clip(RoundedCornerShape(8.dp)).border(1.dp, Theme.button, RoundedCornerShape(8.dp)))
            }

            // PLAY in orange, and the WHDLoad strip, on the screens' blue bar.
            Column(Modifier.fillMaxWidth().background(Theme.head, RoundedCornerShape(14.dp)).padding(14.dp),
                verticalArrangement = Arrangement.spacedBy(12.dp)) {
                if (title.canPlay) AmigaButton(if (title.unsupported != null) "Can't play" else if (title.isWorkbench) "BOOT" else "PLAY", {
                    // its drives and disk plan (DrivePlan): the disks the Disks panel shows go in
                    val t = DrivePlan.playTitle(title, machines).copy(profile = profileNow.takeIf { !title.isWorkbench } ?: title.profile)
                    perform(if (title.isWorkbench) "Boot" else "Play") { playHere(t) }
                }, Modifier.fillMaxWidth(), primary = true, big = true, enabled = running == null && title.unsupported == null)
                val m: CatalogIndex.WhdMachine? = library.whdMachine
                val starts = title.whd?.let { w -> w.launch?.filter { w.command(it) != null } } ?: emptyList()
                if (m != null && starts.isNotEmpty()) {
                    Text("From the hard disk:", color = Theme.text.copy(alpha = 0.85f), fontSize = 13.sp)
                    for (x in starts) {
                        AmigaButton(if (starts.size > 1) "Play WHDLoad: ${x.label ?: x.slave ?: "?"}" else "Play WHDLoad", {
                            title.whdPlayTitle(x, m)?.let { t -> perform("Play WHDLoad") { playHere(t) } }
                        }, Modifier.fillMaxWidth(), primary = true, enabled = running == null)
                    }
                    // A newer slave (as the screens): the update floppy boots, the Amiga copies the slave and starts the game.
                    // The Amiga writes "done" on the update floppy when the copy worked: read from the card when the page
                    // opens and watched after sending; then recorded in the list, and the strip goes on every device.
                    title.whd?.update?.let { u ->
                        Text(when {
                                updateDone == UpdateFloppy.Done.DONE -> "Done on the Amiga: recording it in the title list. ${u.text}"
                                updateJustSent -> "Update in progress: see the Amiga for the patch progress. ${u.text}"
                                updateDone == UpdateFloppy.Done.NOT_DONE -> "Newer WHDLoad slave (not finished on the Amiga yet): ${u.text}"
                                else -> "Newer WHDLoad slave: ${u.text}"
                            }, color = Theme.accent, fontSize = 13.sp)
                        if (updateDone != UpdateFloppy.Done.DONE) {
                            AmigaButton("Update slave", { updateSlave(m) }, Modifier.fillMaxWidth(), enabled = running == null)
                        }
                    }
                }
                running?.let { Busy(session.board.step ?: app.connector.activity ?: it) }
                lastLog?.let { ResultView(lastAction, it) }
            }

            if (!title.isWorkbench) Panel("Machine") {
                Box {
                    AmigaButton("Machine: $profileNow  ▾", { machineMenu = true }, compact = true)
                    DropdownMenu(machineMenu, { machineMenu = false }) {
                        for (p in library.system.profiles) {
                            DropdownMenuItem(text = { Text((if (p == profileNow) "✓ " else "    ") + p) }, onClick = {
                                machineMenu = false
                                if (p != profileNow) chooseMachine(if (p == title.profile) null else p)
                            })
                        }
                    }
                }
                Caption(when {
                    machinePending != null -> "Saving in the title list..."
                    title.machine == null -> "The machine this title is set to."
                    else -> "Chosen for it, on every device (its own: ${title.profile ?: if (title.aga == true) "A1200" else "A500"})."
                })
                if (machines.isEmpty()) Caption("No machines are defined in the title list (system.json): Play refuses.", Theme.warn)
            }

            if (title.entry != null) {
                AmigaButton("🎮  Controls: map the controller's buttons", { nav.push(Route.Controls(systemId, title)) },
                    Modifier.fillMaxWidth())
            }
            // a game without a WHDLoad version: install a ready-made pack on games.hdf (WhdAddScreen)
            if (title.section == "games" && title.whd == null && title.record != null && !gone) {
                AmigaButton("Add WHDLoad version", { nav.push(Route.WhdAdd(systemId, title)) }, Modifier.fillMaxWidth())
            }
            // its manual (the list's "manual": a PDF on archive.org), opened in the phone's browser / PDF viewer
            title.manualUrl?.let { url ->
                AmigaButton("📖  ${title.manualLabel ?: "Manual"}", {
                    try {
                        context.startActivity(android.content.Intent(android.content.Intent.ACTION_VIEW, android.net.Uri.parse(url)))
                    } catch (e: android.content.ActivityNotFoundException) {
                        toast("No app on this phone opens web links")
                    }
                }, Modifier.fillMaxWidth())
            }
            if (!title.isWorkbench && title.record != null && !gone) {
                AmigaButton("✎  Edit details", { nav.push(Route.Edit(systemId, title)) }, Modifier.fillMaxWidth())
                AmigaButton("🗑  Remove", { confirmRemove = true }, Modifier.fillMaxWidth(), enabled = !removing && running == null)
                if (removing) Busy(app.connector.activity ?: "Removing...")
                removeMessage?.let { Caption(it, Theme.warn) }
            }

            if (!(title.section == "games" && gameDisks.isEmpty())) Panel("Disks") {
                // its disks are in the drives (it is running): a disk chosen now goes in now, and is not saved
                if (live) Caption("As the game is running: changes are not saved.", Theme.warn)
                if (title.section != "workbench") {
                    RowLabel("Number of Floppy Drives")
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        for (n in 1..4) AmigaButton("$n", { setDrives(n) }, on = n == nDrives, compact = true,
                            enabled = !savingDisks && running == null)
                    }
                    if (ownDrives) Caption("Its default is $defaultDrives: choose it to go back.")
                }
                RowLabel("Configure Drive")
                FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    for (d in 0 until nDrives) AmigaButton("DF$d", { drives.selected = d }, on = d == sel, compact = true)
                }
                RowLabel("Game Disks")
                if (gameDisks.isEmpty()) Caption("No floppy disks in this entry.")
                FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    gameDisks.forEachIndexed { k, d ->
                        val other = (0 until nDrives).firstOrNull { it != sel && inDrive(it) == Slot.Disk(k) }
                        AmigaButton(DrivePlan.diskName(d.label) + (other?.let { "\nin DF$it" } ?: ""), {
                            if (!live) choosePlan(DrivePlan.choose(plan, sel, Slot.Disk(k)))
                            else if (other != null) toast("${DrivePlan.diskName(d.label)} is in DF$other: eject it there first")
                            else {
                                // a game disk going back after saving to one of My disks: write-protect again first
                                val protectFirst = drives.writable && drives.drives.withIndex().none { (i, x) -> i != sel && x.startsWith("${Steps.SAVED_DIR}/") }
                                val drive = sel
                                perform("Insert ${DrivePlan.diskName(d.label)}") { Steps.insert(title.playTitle(), k, drive, protectFirst, shell) }
                            }
                        }, on = inDrive(sel) == Slot.Disk(k), compact = true, enabled = running == null && !savingDisks)
                    }
                    if (!live && gameDisks.isNotEmpty()) AmigaButton("Empty", { choosePlan(DrivePlan.choose(plan, sel, Slot.Empty)) },
                        on = inDrive(sel) == Slot.Empty, compact = true, enabled = running == null && !savingDisks)
                }
                // before Play one of My disks can go in the plan (Play puts it in with writing on); while it runs a tap
                // puts it in now, writing on
                RowLabel("My Disks")
                if (drives.loaded && drives.myDisks.isEmpty()) Caption("None yet (My disks... below makes one).")
                FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    for (nm in drives.myDisks) {
                        val other = (0 until nDrives).firstOrNull { it != sel && inDrive(it) == Slot.Mine(nm) }
                        AmigaButton(nm + (other?.let { "\nin DF$it" } ?: ""), {
                            if (!live) choosePlan(DrivePlan.choose(plan, sel, Slot.Mine(nm)))
                            else if (other != null) toast("\"$nm\" is in DF$other: eject it there first")
                            else {
                                val drive = sel
                                perform("Insert \"$nm\"") { Steps.myDisk(new = false, eject = false, drive = drive, name = nm, shell = shell) }
                            }
                        }, on = inDrive(sel) == Slot.Mine(nm), compact = true, enabled = running == null && !savingDisks)
                    }
                }
                if (live) {
                    Caption("DF$sel now: ${drives.describe(sel)}")
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        AmigaButton("Eject DF$sel", {
                            val drive = sel
                            perform("Eject") { Steps.myDisk(new = false, eject = true, drive = drive, name = "", shell = shell) }
                        }, compact = true, enabled = running == null && drives.drives[sel].isNotEmpty())
                        AmigaButton(if (drives.writable) "Writing: ENABLED" else "Writing: protected", {
                            val w = !drives.writable
                            perform(if (w) "Enable writing" else "Write-protect") { Steps.protect(w, shell) }
                        }, on = drives.writable, compact = true, enabled = running == null && drives.loaded)
                    }
                } else {
                    Caption(if (savingDisks) "Saving in the title list..." else
                        "Play puts these disks in the drives." + if (planOwn) "" else " (the default)")
                    if (planOwn) AmigaButton("Reset to default", { choosePlan(null) }, compact = true,
                        enabled = running == null && !savingDisks)
                }
                AmigaButton("My disks...", { nav.push(Route.MyDisks(systemId)) }, compact = true)
                drives.error?.let { Caption(it, Theme.warn) }
            }

            AmigaButton("Reset the Amiga", { confirmReset = true }, enabled = running == null)
        }
    }

    if (confirmRemove) {
        val disks = TitleListWriter.ownDisks(title)
        AlertDialog(
            onDismissRequest = { confirmRemove = false },
            title = { Text("Remove ${title.title}?") },
            text = {
                Text("It comes out of the title list on every screen, phone and the web launcher, with its pictures, " +
                    "controls and favourite" + (if (disks.isEmpty()) "." else ", and its ${disks.size} disk(s) are " +
                    "deleted from the card:\n" + disks.joinToString("\n") { "  " + it.substringAfterLast('/') }) +
                    "\n\nThis can't be undone: to have it again, add it again with its disks.")
            },
            confirmButton = {
                TextButton({
                    confirmRemove = false
                    removing = true; removeMessage = null
                    app.scope.launch {
                        try {
                            val done = writer.remove(title)
                            library.reloadIfChanged()
                            android.widget.Toast.makeText(app, "${title.title} removed. $done", android.widget.Toast.LENGTH_LONG).show()
                            removing = false
                            onBack()
                        } catch (e: TitleListWriter.Changed) {
                            removeMessage = "Not removed: ${title.title} was changed on another device meanwhile. Look at it again, then remove it."
                        } catch (e: Exception) {
                            removeMessage = "Not removed: ${e.message}"
                        } finally {
                            removing = false
                        }
                    }
                }) { Text("Remove", color = Theme.warn) }
            },
            dismissButton = { TextButton({ confirmRemove = false }) { Text("Cancel") } },
            containerColor = Theme.rowA,
        )
    }

    if (confirmReset) AlertDialog(
        onDismissRequest = { confirmReset = false },
        title = { Text("Reset the Amiga?") },
        text = { Text("Whatever is running stops.") },
        confirmButton = {
            TextButton({
                confirmReset = false
                perform("Reset") {
                    val log = StepLog()
                    val r = shell.run(listOf("reset"))
                    log.add(r)
                    log.ok = r.failure == null && r.replies.firstOrNull()?.let { !Steps.failed(it) } == true
                    log
                }
            }) { Text("Reset", color = Theme.warn) }
        },
        dismissButton = { TextButton({ confirmReset = false }) { Text("Cancel") } },
        containerColor = Theme.rowA,
    )
}

@Composable
private fun Detail(label: String, value: String?) {
    if (value.isNullOrEmpty()) return
    Row(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalAlignment = Alignment.Top) {
        Text(label, color = Theme.dim, fontSize = 12.sp, modifier = Modifier.width(72.dp))
        Text(value, color = Theme.text, fontSize = 14.sp)
    }
}

/** A row's label on the Disks panel ("Number of Floppy Drives", "Configure Drive", "Game Disks", "My Disks"). */
@Composable
private fun RowLabel(text: String) = Text(text, color = Theme.text, fontSize = 14.sp, fontWeight = FontWeight.Bold)
