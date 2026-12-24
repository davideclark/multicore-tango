package com.davidclark.retronano.ui

import android.widget.Toast
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.sizeIn
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.GridItemSpan
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.lazy.grid.rememberLazyGridState
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.davidclark.retronano.Nav
import com.davidclark.retronano.RetroNanoApp
import com.davidclark.retronano.Route
import com.davidclark.retronano.SystemSession
import com.davidclark.retronano.library.AcornTitles
import com.davidclark.retronano.library.CatalogIndex
import com.davidclark.retronano.library.CatalogTitle
import com.davidclark.retronano.library.TitleSearch
import com.davidclark.retronano.play.AcornPlay
import com.davidclark.retronano.play.Cores
import com.davidclark.retronano.play.StepLog
import com.davidclark.retronano.play.StepsError
import com.davidclark.retronano.sync.SyncText
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

/* The Acorn's pages, laid out as the Amiga's: home (tiles, search, the machine), a section's A-Z, a title. */

/** While an Acorn page is open: the list and the favourites checked, what waits saved, and changes shown. */
@Composable
fun KeepAcornFresh(app: RetroNanoApp, session: SystemSession) {
    val sync = session.acornSync
    val library = session.acornLibrary
    val changes = session.acornChanges
    val context = LocalContext.current
    LaunchedEffect(sync.version) { library.reloadIfChanged() }
    LaunchedEffect(sync.picturesGeneration) { library.picturesArrived(); library.reloadIfChanged() }
    LaunchedEffect(session.systemId) {
        while (true) {
            app.store.system(session.systemId)?.telnetHosts?.firstOrNull()?.let { sync.check(it) }
            delay(5_000)
            if (changes.why !in listOf("atom", "acorn")) changes.saveSoon()
        }
    }
    LaunchedEffect(changes.told) { changes.told?.let { Toast.makeText(context, it, Toast.LENGTH_LONG).show(); changes.told = null } }
}

/** What the card doesn't have yet, with the reason. */
@Composable
fun UnsavedLine(app: RetroNanoApp, session: SystemSession) {
    val c = session.acornChanges
    val n = c.pending.size
    if (n == 0) return
    val held = c.why == "atom" || c.why == "acorn"
    Column(Modifier.fillMaxWidth().border(1.dp, Theme.star, RoundedCornerShape(10.dp)).padding(10.dp),
        verticalArrangement = Arrangement.spacedBy(6.dp)) {
        Text("$n change${if (n > 1) "s" else ""} not on the card yet: " + when {
            held -> "saving restarts the ${Cores.name(session.board.running)}, so it is done with the next Play"
            c.why.isEmpty() -> "being saved"
            else -> "${c.why}. It is tried again."
        }, color = Theme.star, fontSize = 13.sp)
        if (held) AmigaButton("Save now (restarts it)", {
            app.scope.launch { AcornPlay.act(session.board) { c.flush(force = true) } }
        }, compact = true)
    }
}

/** The machine a job runs on, and its outcome: one place for every Acorn page. */
class AcornJobs(private val app: RetroNanoApp, private val session: SystemSession) {
    var running by mutableStateOf<String?>(null)
        private set
    var last by mutableStateOf<Pair<String, StepLog>?>(null)
        private set

    /** Runs in the app's scope: leaving the page never cuts it off half-way. */
    fun start(name: String, work: suspend () -> StepLog) {
        if (running != null) return
        running = name; last = null
        app.scope.launch {
            last = name to work()
            running = null
        }
    }

    private val sys get() = session.acornLibrary.acornSystem ?: throw StepsError("The Acorn list isn't on this phone yet.")

    fun play(name: String, t: CatalogTitle, machine: String, what: () -> AcornPlay.Start) = start(name) {
        try {
            AcornPlay.play(session.board, sys, machine, what(), AcornPlay.controls(t.record!!), AcornTitles.id(t)) { log ->
                if (session.acornChanges.pending.isNotEmpty()) {
                    session.board.step = "Saving to the card"
                    if (!session.acornChanges.flush(force = true)) log.lines += "not saved yet: ${session.acornChanges.why}"
                }
            }
        } catch (e: StepsError) {
            StepLog(ok = false, lines = mutableListOf(e.message ?: "failed"))
        }
    }

    /** On the machine that runs if it has joysticks (Beeb, Master), else on the Beeb. */
    fun testJoystick() = start("Test joystick") {
        try {
            val machine = session.board.refresh().running.takeIf { it == "master" } ?: "beeb"
            AcornPlay.play(session.board, sys, machine, AcornPlay.JOYSTICK_TEST, emptyMap(), "joystick test") { log ->
                if (session.acornChanges.pending.isNotEmpty() && !session.acornChanges.flush(force = true)) log.lines += "not saved yet: ${session.acornChanges.why}"
            }
        } catch (e: StepsError) {
            StepLog(ok = false, lines = mutableListOf(e.message ?: "failed"))
        }
    }

    fun switch(machine: String) = start("Start the ${Cores.name(machine)}") {
        AcornPlay.act(session.board) { log ->
            if (session.acornChanges.pending.isNotEmpty()) session.acornChanges.flush(force = true)
            log.lines += if (session.board.switchTo(machine) { session.board.step = it }) "running: ${Cores.name(machine)}" else "it runs already"
        }
    }

    /** Break, or back to the machine's start message. */
    fun reset(full: Boolean) = start(if (full) "Reset" else "Break") {
        AcornPlay.act(session.board) { log ->
            val m = session.board.refresh().running
            if (m !in Cores.ACORN) throw StepsError("The ${Cores.name(m)} is running, not an Acorn.")
            val x = sys.machines[m] ?: throw StepsError("The list's system.json has no machine called $m.")
            AcornPlay.send(session.board, m!!, if (full) AcornPlay.reset(sys, x, full = false).dropLast(1) else AcornPlay.breakKey(), log)
        }
    }

    /** Something with files on the card. [restarts]: it restarts a running Acorn anyway, so the Atom is no reason to wait. */
    fun edit(name: String, restarts: Boolean, work: suspend (com.davidclark.retronano.library.AcornEditor, StepLog, (String) -> Unit) -> Unit) = start(name) {
        AcornPlay.act(session.board) { log ->
            val now = session.board.refresh()
            when (val block = Cores.writeBlock(now)) {
                null -> {}
                "atom", "acorn" -> if (!restarts) throw StepsError("The ${Cores.name(now.running)} is running, and saving would restart it: change to another machine first.")
                else -> throw StepsError(block)
            }
            val host = app.store.system(session.systemId)?.telnetHosts?.firstOrNull() ?: throw StepsError("This needs WiFi: the board has no WiFi address yet.")
            if (session.acornChanges.pending.isNotEmpty() && !session.acornChanges.flush(force = restarts))
                throw StepsError("Your earlier changes could not be saved first: ${session.acornChanges.why}")
            try {
                work(com.davidclark.retronano.library.AcornEditor(session.board, host, session.acornLibrary, session.acornSync), log) { session.board.step = it }
            } catch (e: kotlinx.coroutines.CancellationException) {
                throw e
            } catch (e: StepsError) {
                throw e
            } catch (e: Exception) {
                throw StepsError(e.message ?: e.javaClass.simpleName)
            } finally {
                session.acornLibrary.reloadIfChanged()
            }
        }
    }

    fun sendControls(t: CatalogTitle, quiet: Boolean = false) = start(if (quiet) "Controls" else "Send the controls") {
        AcornPlay.act(session.board) { log ->
            val m = session.board.refresh().running
            if (m !in Cores.ACORN) throw StepsError("The ${Cores.name(m)} is running, not an Acorn.")
            AcornPlay.send(session.board, m!!, listOf("padmap clear") + AcornPlay.controlCommands(sys, AcornPlay.controls(t.record!!)), log)
            session.board.live = AcornTitles.id(t)
        }
    }
}

@Composable
fun JobView(session: SystemSession, jobs: AcornJobs, app: RetroNanoApp) {
    jobs.running?.let { Busy(session.board.step ?: app.connector.activity ?: it) }
    jobs.last?.let { (name, log) -> ResultView(name, log) }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
fun AcornHomeScreen(app: RetroNanoApp, nav: Nav, systemId: String, onBack: () -> Unit) {
    val session = app.session(systemId)
    val library = session.acornLibrary
    val sync = session.acornSync
    val system = app.store.system(systemId)
    val jobs = remember { AcornJobs(app, session) }
    var query by rememberSaveable { mutableStateOf("") }

    LaunchedEffect(systemId) {
        library.reloadIfChanged()
        if (system?.telnetHosts.isNullOrEmpty()) app.connector.run(systemId, listOf("name", "wifi status"))
        session.board.refresh()
        app.store.system(systemId)?.telnetHosts?.firstOrNull()?.let { h -> app.scope.launch { sync.sync(h) } }
        try { session.acornChanges.readFavourites() } catch (_: Exception) { }
    }
    KeepAcornFresh(app, session)

    AmigaPage("Acorn", onBack) { pad ->
        LazyColumn(Modifier.fillMaxSize().padding(pad), contentPadding = PaddingValues(16.dp),
            verticalArrangement = Arrangement.spacedBy(14.dp)) {
            item {
                OutlinedTextField(query, { query = it }, Modifier.fillMaxWidth(), singleLine = true,
                    placeholder = { Text("Search all titles") }, colors = searchColors())
            }
            if (session.acornChanges.pending.isNotEmpty()) item { UnsavedLine(app, session) }
            // while something is being copied its progress stands above the tiles, not below the fold
            if (sync.isActive) item(key = "progress") {
                Panel("Title list") {
                    SyncStatus(sync)
                    AmigaButton("Stop", { sync.stop() }, compact = true)
                }
            }
            if (query.isNotBlank()) {
                val hits = library.search(query)
                item { Text("${hits.size} found", color = Theme.dim, fontWeight = FontWeight.SemiBold) }
                itemsIndexed(hits.take(200), key = { _, t -> AcornTitles.id(t) }) { i, t ->
                    val place = library.index?.sections?.firstOrNull { it.id == t.section }?.name
                    TitleRow(t.copy(publisher = listOfNotNull(place, t.publisher).joinToString(" · ")), library,
                        fav = AcornTitles.id(t) in session.acornChanges.favourites,
                        modifier = Modifier.fillMaxWidth().background(if (i % 2 == 0) Theme.rowA else Theme.rowB)
                            .clickable { nav.push(Route.AcornTitle(systemId, t)) }.padding(horizontal = 10.dp, vertical = 8.dp))
                }
            } else {
                library.index?.sections.orEmpty().chunked(2).forEachIndexed { r, pair ->
                    item(key = "tiles$r") {
                        Row(horizontalArrangement = Arrangement.spacedBy(14.dp)) {
                            pair.forEachIndexed { i, s ->
                                SectionTile(r * 2 + i, s, library.titles(s.id).size, Modifier.weight(1f)) { nav.push(Route.AcornSection(systemId, s)) }
                            }
                        }
                    }
                }
            }
            item {
                Panel("Machine") {
                    FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                        for (m in Cores.ACORN) AmigaButton(Cores.name(m), { jobs.switch(m) }, on = session.board.running == m,
                            compact = true, enabled = jobs.running == null)
                    }
                    Caption(session.board.running?.let { "Running now: ${Cores.name(it)}. Play changes to the game's machine by itself." }
                        ?: session.board.now?.error ?: "Asking the board...")
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        AmigaButton("Break", { jobs.reset(false) }, compact = true, enabled = jobs.running == null)
                        AmigaButton("Reset", { jobs.reset(true) }, compact = true, enabled = jobs.running == null)
                        AmigaButton("Test joystick", { jobs.testJoystick() }, compact = true, enabled = jobs.running == null)
                    }
                    Caption("Test joystick shows on the BBC Micro's or Master's screen what it sees: fire, left/right (255 to 0) and up/down (255 to 0), about 128 in the middle.")
                    JobView(session, jobs, app)
                }
            }
            if (!sync.isActive) item {
                Panel("Title list") {
                    SyncStatus(sync)
                    val host = system?.telnetHosts?.firstOrNull()
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        AmigaButton(sync.actionLabel, { host?.let { h -> app.scope.launch { sync.sync(h) } } }, compact = true, enabled = host != null)
                        AmigaButton("Details", { nav.push(Route.AcornList(systemId)) }, compact = true)
                        AmigaButton("Add disk", { nav.push(Route.AcornAddDisk(systemId)) }, compact = true)
                    }
                    if (library.acornAdding.isNotEmpty()) Caption("Adding a disk was cut off, or another launcher is adding one: see Add disk.", Theme.star)
                    library.error?.let { Caption(it, Theme.warn) }
                }
            }
        }
    }
}

/** One section: A-Z, search, and the star and the tick as filters over the letters. */
@Composable
fun AcornSectionScreen(app: RetroNanoApp, nav: Nav, systemId: String, section: CatalogIndex.Section, onBack: () -> Unit) {
    val session = app.session(systemId)
    val library = session.acornLibrary
    val changes = session.acornChanges
    KeepAcornFresh(app, session)
    var favOnly by rememberSaveable { mutableStateOf(false) }
    var testedOnly by rememberSaveable { mutableStateOf(false) }
    var letter by rememberSaveable { mutableStateOf<String?>(null) }
    var query by rememberSaveable { mutableStateOf("") }
    val favs = changes.favourites
    val mine = changes.pending.filter { it.field == "tested" }.associate { it.id to (it.value != null) }
    fun tested(t: CatalogTitle) = mine[AcornTitles.id(t)] ?: (t.record?.let { AcornTitles.tested(it) } != null)
    val titles = library.titles(section.id).filter { (!favOnly || AcornTitles.id(it) in favs) && (!testedOnly || tested(it)) }
    val letters = titles.mapNotNull { it.folder }.distinct()
    val shownLetter = letter?.takeIf { it in letters } ?: if ("A" in letters) "A" else letters.firstOrNull()
    val q = TitleSearch.key(query)
    val shown = if (q.isNotEmpty()) titles.filter { TitleSearch.matchesKey(it.title, q) || section.id == "disks" && "${it.entry}" == query.trim() }
        else titles.filter { it.folder == shownLetter }
    val grid = rememberLazyGridState()
    val scope = rememberCoroutineScope()

    @Composable
    fun filter(sign: String, on: Boolean, color: Color, toggle: () -> Unit) {
        val shape = RoundedCornerShape(8.dp)
        Box(Modifier.padding(end = 8.dp).sizeIn(minWidth = 44.dp, minHeight = 38.dp).background(if (on) color else Theme.button, shape)
            .border(1.5.dp, color, shape).clickable { toggle(); scope.launch { grid.scrollToItem(0) } }, contentAlignment = Alignment.Center) {
            Text(sign, color = if (on) Theme.bg else color, fontSize = 20.sp)
        }
    }

    AmigaPage(section.name, onBack, actions = {
        Text("${SyncText.count(titles.size)} items", color = Theme.dim, fontSize = 12.sp, modifier = Modifier.padding(end = 8.dp))
        filter("✓", testedOnly, Theme.green) { testedOnly = !testedOnly }
        filter("★", favOnly, Theme.star) { favOnly = !favOnly }
    }) { pad ->
        Column(Modifier.fillMaxSize().padding(pad)) {
            OutlinedTextField(query, { query = it }, Modifier.fillMaxWidth().padding(horizontal = 12.dp, vertical = 8.dp),
                singleLine = true, placeholder = { Text("Search ${section.name}") }, colors = searchColors())
            if (letters.size > 1 && q.isEmpty()) {
                LazyRow(Modifier.fillMaxWidth().background(Theme.head), state = rememberLazyListState(maxOf(0, letters.indexOf(shownLetter) - 3)),
                    contentPadding = PaddingValues(horizontal = 12.dp, vertical = 8.dp), horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                    items(letters.size) { i ->
                        val l = letters[i]
                        val on = l == shownLetter
                        val shape = RoundedCornerShape(8.dp)
                        Box(Modifier.sizeIn(minWidth = 38.dp, minHeight = 38.dp).background(if (on) Theme.accent else Theme.button, shape)
                            .border(1.5.dp, if (on) Theme.accent else Theme.text, shape)
                            .clickable { letter = l; scope.launch { grid.scrollToItem(0) } }.padding(horizontal = 8.dp),
                            contentAlignment = Alignment.Center) {
                            Text(if (l == "0") "0-9" else l, color = if (on) Theme.bg else Theme.text, fontWeight = FontWeight.Bold)
                        }
                    }
                }
            }
            LazyVerticalGrid(GridCells.Adaptive(150.dp), Modifier.fillMaxSize(), grid, contentPadding = PaddingValues(12.dp),
                horizontalArrangement = Arrangement.spacedBy(12.dp), verticalArrangement = Arrangement.spacedBy(14.dp)) {
                items(shown, key = { AcornTitles.id(it) }) { t ->
                    Column(Modifier.clickable { nav.push(Route.AcornTitle(systemId, t)) }) {
                        CoverCell(t, library, aspect = 5f / 4f, fav = AcornTitles.id(t) in favs)
                        Text((if (tested(t)) "✓ " else "") + (t.publisher ?: ""), color = if (tested(t)) Theme.green else Theme.dim, fontSize = 11.sp,
                            maxLines = 1, overflow = TextOverflow.Ellipsis)
                    }
                }
                if (shown.isEmpty()) item(span = { GridItemSpan(maxLineSpan) }) {
                    Caption(if (q.isNotEmpty()) "Nothing matches." else if (favOnly || testedOnly) "None here yet." else "Nothing here yet.")
                }
            }
        }
    }
}
