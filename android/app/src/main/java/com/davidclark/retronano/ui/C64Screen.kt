package com.davidclark.retronano.ui

import android.net.Uri
import android.provider.OpenableColumns
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.PickVisualMediaRequest
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.Image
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
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.GridItemSpan
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Checkbox
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.FilterQuality
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.davidclark.retronano.Nav
import com.davidclark.retronano.RetroNanoApp
import com.davidclark.retronano.Route
import com.davidclark.retronano.SystemSession
import com.davidclark.retronano.library.C64Editor
import com.davidclark.retronano.library.C64Game
import com.davidclark.retronano.library.C64Games
import com.davidclark.retronano.library.C64Library
import com.davidclark.retronano.library.FtpCard
import com.davidclark.retronano.library.Pictures
import com.davidclark.retronano.play.AcornPlay
import com.davidclark.retronano.play.Cores
import com.davidclark.retronano.play.StepLog
import com.davidclark.retronano.play.StepsError
import com.davidclark.retronano.sync.FtpClient
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/* The C64's pages: its games, one game, Add game. The card's C64 folder is the list. */

class C64Jobs(private val app: RetroNanoApp, private val session: SystemSession) {
    var running by mutableStateOf<String?>(null)
        private set
    var last by mutableStateOf<Pair<String, StepLog>?>(null)
        private set
    private val board get() = session.board

    private fun start(name: String, done: () -> Unit = {}, work: suspend (StepLog) -> Unit) {
        if (running != null) return
        running = name; last = null
        app.scope.launch {
            val log = AcornPlay.act(board) { log ->
                try {
                    work(log)
                } catch (e: kotlinx.coroutines.CancellationException) {
                    throw e
                } catch (e: StepsError) {
                    throw e
                } catch (e: Exception) {
                    throw StepsError(e.message ?: e.javaClass.simpleName)
                }
            }
            last = name to log
            running = null
            if (log.ok) done()
        }
    }

    private suspend fun toC64(log: StepLog) {
        // the Atom restarts with this anyway: what waits for the card goes there first
        if (session.acornChanges.pending.isNotEmpty() && !session.acornChanges.flush(force = true)) log.lines += "not saved yet: ${session.acornChanges.why}"
        if (board.switchTo("c64") { board.step = it; log.lines += it }) delay(C64Games.BOOT_MS.toLong())
    }

    fun play(file: String) = start("Play ${file.substringBeforeLast('.')}") { log ->
        toC64(log)
        board.step = "Starting $file"
        AcornPlay.send(board, "c64", C64Games.playCommands(file), log)
        if (C64Games.kind(file) == "Disk") log.lines += "loading; it starts by itself"
    }

    fun restart() = start("Restart the C64") { log ->
        if (!board.switchTo("c64") { board.step = it }) AcornPlay.send(board, "c64", listOf("eject 1"), log)
    }

    /** With files on the card. A machine that a write would restart gives way to the C64 first. */
    private fun edit(name: String, done: () -> Unit = {}, work: suspend (C64Editor, StepLog) -> Unit) = start(name, done) { log ->
        when (val block = Cores.writeBlock(board.refresh())) {
            null -> {}
            "atom", "acorn" -> toC64(log)
            else -> throw StepsError(block)
        }
        val host = app.store.system(session.systemId)?.telnetHosts?.firstOrNull() ?: throw StepsError("This needs WiFi: the board has no WiFi address yet.")
        val f = FtpClient(host)
        try {
            withContext(Dispatchers.IO) { f.connect() }
            work(C64Editor(FtpCard(f)) { board.step = it; log.lines += it }, log)
        } finally {
            withContext(kotlinx.coroutines.NonCancellable + Dispatchers.IO) { f.close() }
            session.c64.refresh(host)
        }
    }

    fun add(wanted: List<Pair<C64Games.Found, String>>, done: () -> Unit) = edit("Add game", done) { e, _ -> withContext(Dispatchers.IO) { e.add(wanted) } }

    fun remove(g: C64Game, done: () -> Unit) = edit("Remove ${g.title}", done) { e, log ->
        // a file in a drive can't be moved
        val inside = board.run(listOf("drives")).replies.firstOrNull()?.lines ?: throw StepsError("No answer from the board.")
        for (l in inside) {
            val drive = l.substringBefore(": ").toIntOrNull() ?: continue
            if (g.files.any { "${C64Games.FOLDER}/$it".equals(l.substringAfter(": ").trim(), ignoreCase = true) })
                AcornPlay.send(board, board.running!!, listOf("eject $drive"), log)
        }
        withContext(Dispatchers.IO) { e.remove(g.files) }
    }

    fun original(g: C64Game) = edit("Original picture") { e, _ -> withContext(Dispatchers.IO) { e.original(g.title) } }

    fun picture(g: C64Game, load: (() -> android.graphics.Bitmap)?) = edit(if (load == null) "Remove the picture" else "Change the picture") { e, _ ->
        withContext(Dispatchers.IO) { e.picture(g.title, load?.let { C64Library.webp(it()) }) }
    }
}

@Composable
private fun KeepC64Fresh(app: RetroNanoApp, session: SystemSession, jobs: C64Jobs) {
    LaunchedEffect(session.systemId) {
        if (app.store.system(session.systemId)?.telnetHosts.isNullOrEmpty()) app.connector.run(session.systemId, listOf("name", "wifi status"))
        session.board.refresh()
        while (true) {
            // not beside a job: loading a game uses the card and the radio too
            if (jobs.running == null && !session.board.job.isLocked && session.mayRead())
                app.store.system(session.systemId)?.telnetHosts?.firstOrNull()?.let { session.c64.refresh(it) }
            delay(15_000)
        }
    }
}

@Composable
private fun C64JobView(app: RetroNanoApp, session: SystemSession, jobs: C64Jobs) {
    jobs.running?.let { Busy(session.board.step ?: app.connector.activity ?: it) }
    jobs.last?.let { (name, log) -> ResultView(name, log) }
}

@Composable
private fun GamePicture(library: C64Library, g: C64Game, modifier: Modifier) {
    val image by produceState<ImageBitmap?>(null, g.picture, library.arrived) { value = library.image(g.picture)?.asImageBitmap() }
    val shape = RoundedCornerShape(10.dp)
    Box(modifier.aspectRatio(1.6f).clip(shape).background(Color(0xFF3B2A78)).border(1.dp, Theme.button, shape), contentAlignment = Alignment.Center) {
        val i = image
        if (i != null) Image(i, g.title, Modifier.fillMaxSize(), contentScale = ContentScale.Fit, filterQuality = FilterQuality.Medium)
        else Text(g.title, color = Color(0xFFB8A8FF), fontWeight = FontWeight.Bold, modifier = Modifier.padding(8.dp), maxLines = 3)
    }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
fun C64HomeScreen(app: RetroNanoApp, nav: Nav, systemId: String, onBack: () -> Unit) {
    val session = app.session(systemId)
    val library = session.c64
    val jobs = remember { C64Jobs(app, session) }
    var query by rememberSaveable { mutableStateOf("") }
    KeepC64Fresh(app, session, jobs)
    val shown = library.games.filter { query.isBlank() || it.title.contains(query.trim(), ignoreCase = true) }

    AmigaPage("Commodore 64", onBack, actions = { Text("${library.games.size} games", color = Theme.dim, fontSize = 12.sp, modifier = Modifier.padding(end = 12.dp)) }) { pad ->
        LazyVerticalGrid(GridCells.Adaptive(150.dp), Modifier.fillMaxSize().padding(pad), contentPadding = PaddingValues(12.dp),
            horizontalArrangement = Arrangement.spacedBy(12.dp), verticalArrangement = Arrangement.spacedBy(14.dp)) {
            item(span = { GridItemSpan(maxLineSpan) }) {
                Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                    OutlinedTextField(query, { query = it }, Modifier.fillMaxWidth(), singleLine = true, placeholder = { Text("Search games") }, colors = searchColors())
                    library.fetching?.let { Busy(it) }
                    library.error?.let { Caption(it, Theme.warn) }
                }
            }
            items(shown, key = { it.key }) { g ->
                Column(Modifier.clickable { nav.push(Route.C64Title(systemId, g.key)) }, verticalArrangement = Arrangement.spacedBy(4.dp)) {
                    GamePicture(library, g, Modifier.fillMaxWidth())
                    Text(g.title, color = Theme.text, fontSize = 14.sp, fontWeight = FontWeight.SemiBold, maxLines = 1, overflow = TextOverflow.Ellipsis)
                    Text(g.files.map { C64Games.kind(it) }.distinct().joinToString(" · "), color = Theme.dim, fontSize = 11.sp)
                }
            }
            if (shown.isEmpty()) item(span = { GridItemSpan(maxLineSpan) }) {
                if (!library.looked && library.error == null) Busy(if (session.mayRead()) "Reading the card..." else "The ${Cores.name(session.board.running)} is running: the list comes with the next change of machine")
                else Caption(if (query.isNotBlank()) "Nothing matches." else "No games yet: Add game takes a .crt, .d64, .g64, .prg or .zip file.")
            }
            item(span = { GridItemSpan(maxLineSpan) }) {
                Panel("Machine") {
                    Caption(session.board.running?.let { if (it == "c64") "The Commodore 64 is running." else "Running now: ${Cores.name(it)}. Play changes to the Commodore 64 by itself." }
                        ?: session.board.now?.error ?: "Asking the board...")
                    FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                        AmigaButton("Add game", { nav.push(Route.C64Add(systemId)) }, compact = true)
                        AmigaButton(if (session.board.running == "c64") "Restart the C64" else "Start the C64", { jobs.restart() }, compact = true, enabled = jobs.running == null)
                    }
                    C64JobView(app, session, jobs)
                }
            }
        }
    }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
fun C64TitleScreen(app: RetroNanoApp, systemId: String, key: String, onBack: () -> Unit) {
    val session = app.session(systemId)
    val library = session.c64
    val jobs = remember { C64Jobs(app, session) }
    val context = LocalContext.current
    KeepC64Fresh(app, session, jobs)
    val now = library.games.firstOrNull { it.key == key }
    var seen by remember { mutableStateOf(now) }
    LaunchedEffect(now) { if (now != null) seen = now }
    val g = now ?: seen
    val pick = rememberLauncherForActivityResult(ActivityResultContracts.PickVisualMedia()) { uri ->
        if (uri != null && now != null) jobs.picture(now) { Pictures.load(context, uri) }
    }
    val on = now != null && jobs.running == null

    AmigaPage(g?.title ?: "Game", onBack) { pad ->
        Column(Modifier.fillMaxSize().padding(pad).verticalScroll(rememberScrollState()).padding(16.dp), verticalArrangement = Arrangement.spacedBy(14.dp)) {
            if (now == null) Text("This game is no longer on the card.", color = Theme.warn)
            if (g == null) return@Column
            GamePicture(library, g, Modifier.fillMaxWidth())
            g.files.forEachIndexed { i, f ->
                AmigaButton(if (i == 0) "▶ Play" else "Play the ${C64Games.kind(f).lowercase()}", { jobs.play(f) }, Modifier.fillMaxWidth(), primary = i == 0, enabled = on)
            }
            C64JobView(app, session, jobs)
            Caption(g.files.joinToString("\n"))
            FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                AmigaButton(if (g.picture == null) "Add picture" else "Change picture",
                    { pick.launch(PickVisualMediaRequest(ActivityResultContracts.PickVisualMedia.ImageOnly)) }, compact = true, enabled = on)
                if (g.picture != null) AmigaButton("Remove picture", { jobs.picture(g, null) }, compact = true, enabled = on)
                if (g.original != null) AmigaButton("Original picture", { jobs.original(g) }, compact = true, enabled = on)
                AmigaButton("Remove game", { jobs.remove(g) {} }, compact = true, enabled = on)
            }
            Caption("A removed game is kept on the card, in ${C64Games.REMOVED}.")
        }
    }
}

@Composable
fun C64AddScreen(app: RetroNanoApp, nav: Nav, systemId: String, onBack: () -> Unit) {
    val session = app.session(systemId)
    val jobs = remember { C64Jobs(app, session) }
    val context = LocalContext.current
    var uri by rememberSaveable { mutableStateOf<String?>(null) }
    var file by remember { mutableStateOf("") }
    var found by remember { mutableStateOf<List<C64Games.Found>>(emptyList()) }
    var titles by remember { mutableStateOf<List<String>>(emptyList()) }
    var ticked by remember { mutableStateOf<Set<Int>>(emptySet()) }
    var problem by remember { mutableStateOf<String?>(null) }
    var looking by remember { mutableStateOf(false) }
    var added by remember { mutableStateOf<List<String>>(emptyList()) }
    val pick = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { u -> if (u != null) { uri = u.toString(); added = emptyList() } }

    LaunchedEffect(uri) {
        val u = uri?.let { Uri.parse(it) } ?: return@LaunchedEffect
        found = emptyList(); problem = null; looking = true
        try {
            val (n, f) = withContext(Dispatchers.IO) {
                var n = u.lastPathSegment ?: "game"
                var size = 0L
                context.contentResolver.query(u, arrayOf(OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE), null, null, null)?.use { c ->
                    if (c.moveToFirst()) { n = c.getString(0) ?: n; size = c.getLong(1) }
                }
                if (size > C64Games.MOST_IN) throw IllegalStateException("larger than ${C64Games.MOST_IN shr 20} MB")
                n to C64Games.look(n, context.contentResolver.openInputStream(u)!!.use { it.readBytes() })
            }
            file = n; found = f; titles = f.map { it.title }
            ticked = f.indices.filter { f[it].problem.isEmpty() }.toSet()
        } catch (e: Exception) {
            if (e is kotlinx.coroutines.CancellationException) throw e
            problem = e.message ?: "the file could not be read"
        } finally {
            looking = false
        }
    }

    AmigaPage("Add game", onBack) { pad ->
        Column(Modifier.fillMaxSize().padding(pad).verticalScroll(rememberScrollState()).padding(16.dp), verticalArrangement = Arrangement.spacedBy(14.dp)) {
            Text("Choose a file on this phone: .crt, .d64, .g64, .prg, or a .zip with them in it.", color = Theme.text)
            AmigaButton(if (found.isEmpty()) "Choose a file" else "Choose another file", { pick.launch(arrayOf("*/*")) }, enabled = jobs.running == null)
            if (looking) Busy("Looking into it")
            problem?.let { Caption(it, Theme.warn) }
            if (found.isNotEmpty()) {
                Text(file, color = Theme.text, fontWeight = FontWeight.SemiBold)
                found.forEachIndexed { i, f ->
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Checkbox(i in ticked, { ticked = if (it) ticked + i else ticked - i }, enabled = f.problem.isEmpty())
                        Column(Modifier.weight(1f)) {
                            OutlinedTextField(titles[i], { v -> if (v.length <= 60) titles = titles.toMutableList().also { it[i] = v } }, Modifier.fillMaxWidth(),
                                singleLine = true, enabled = f.problem.isEmpty(), colors = searchColors())
                            Caption("${C64Games.KINDS[f.ext]}, ${(f.data.size + 1023) / 1024} KB: ${f.from}")
                            if (f.problem.isNotEmpty()) Caption("Can't be used: ${f.problem}", Theme.warn)
                        }
                    }
                }
                Caption("The same name for a cartridge and a disk makes them one game." +
                    if (session.board.running == "atom") " This changes the board from the Atom to the Commodore 64." else "")
                AmigaButton("Add", {
                    val w = ticked.sorted().map { found[it] to titles[it] }
                    jobs.add(w) { added = w.map { (_, t) -> C64Games.key(t.trim().replace(Regex("\\s+"), " ")) }.distinct(); found = emptyList(); uri = null }
                }, Modifier.fillMaxWidth(), primary = true, enabled = jobs.running == null && ticked.isNotEmpty())
            }
            C64JobView(app, session, jobs)
            for (k in added) session.c64.games.firstOrNull { it.key == k }?.let { g ->
                AmigaButton("Open ${g.title}", { nav.push(Route.C64Title(systemId, g.key)) }, Modifier.fillMaxWidth())
            }
        }
    }
}
