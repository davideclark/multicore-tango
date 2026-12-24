package com.davidclark.retronano.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.OutlinedTextFieldDefaults
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.davidclark.retronano.Nav
import com.davidclark.retronano.RetroNanoApp
import com.davidclark.retronano.Route
import com.davidclark.retronano.library.CatalogIndex
import com.davidclark.retronano.library.TitleListWriter
import com.davidclark.retronano.library.whd.WhdChecker
import com.davidclark.retronano.link.LinkMode
import com.davidclark.retronano.play.ConnectorShell
import com.davidclark.retronano.sync.SyncState
import com.davidclark.retronano.sync.SyncText
import kotlinx.coroutines.launch

/** A system's home, as the screens' landing page: the name, the four section tiles, search across all of them,
 *  the games list sync, and the buttons (Disks, link test, phone data). */
@Composable
fun SystemHomeScreen(app: RetroNanoApp, nav: Nav, systemId: String, onBack: () -> Unit) {
    val session = app.session(systemId)
    val library = session.library
    val sync = session.sync
    val system = app.store.system(systemId)
    var query by rememberSaveable { mutableStateOfString() }

    LaunchedEffect(Unit) { library.reloadIfChanged() }
    LaunchedEffect(systemId) {
        // Learn the system's current WiFi address (it may have changed), then fetch what changed on the card.
        if (sync.state == SyncState.Idle) {
            app.connector.run(systemId, listOf("name", "wifi status"))
            app.store.system(systemId)?.telnetHosts?.firstOrNull()?.let { host -> app.scope.launch { sync.sync(host) } }
        }
    }
    KeepListFresh(app, systemId)
    // "WHDLoad updates": the quick check (library/whd/WhdCheck.kt); its lines shown under the buttons
    var whdLog by remember { mutableStateOf(listOf<String>()) }
    var whdBusy by remember { mutableStateOf(false) }
    fun checkWhd() {
        val host = system?.telnetHosts?.firstOrNull() ?: return
        whdBusy = true
        whdLog = listOf("Checking whdload.de for newer WHDLoad slaves...")
        app.scope.launch {
            try {
                val writer = TitleListWriter(ConnectorShell(app.connector, systemId, LinkMode.WIFI), host, sync)
                WhdChecker(host, sync, writer).run { line -> whdLog = whdLog + line }
            } catch (e: Exception) {
                whdLog = whdLog + "Could not check: ${e.message ?: e.javaClass.simpleName}"
            } finally {
                whdBusy = false
                library.reloadIfChanged()
            }
        }
    }

    AmigaPage(system?.name ?: "System", onBack) { pad ->
        LazyColumn(Modifier.fillMaxSize().padding(pad), contentPadding = PaddingValues(16.dp),
            verticalArrangement = Arrangement.spacedBy(14.dp)) {
            item {
                // The system's name in orange in an outlined box, as the screens' landing page.
                Text((system?.name ?: "Amiga launcher").uppercase(), color = Theme.accent, fontSize = 24.sp,
                    fontWeight = FontWeight.Black, maxLines = 1, overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.fillMaxWidth().border(2.dp, Theme.button, RoundedCornerShape(12.dp))
                        .padding(horizontal = 14.dp, vertical = 10.dp))
            }
            item {
                OutlinedTextField(query, { query = it }, Modifier.fillMaxWidth(), singleLine = true,
                    placeholder = { Text("Search all titles") }, colors = searchColors())
            }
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
                itemsIndexed(hits.take(200), key = { _, t -> t.id }) { i, t ->
                    TitleRow(t, library, showSection = true,
                        modifier = Modifier.fillMaxWidth().background(if (i % 2 == 0) Theme.rowA else Theme.rowB)
                            .clickable { nav.push(Route.Title(systemId, t)) }.padding(horizontal = 10.dp, vertical = 8.dp))
                }
            } else {
                library.index?.let { idx ->
                    items2(idx.sections) { i, s ->
                        SectionTile(i, s, library.titles(s.id).size, Modifier.weight(1f)) {
                            nav.push(Route.Section(systemId, s))
                        }
                    }
                }
            }
            if (!sync.isActive) item {
                Panel("Title list") {
                    SyncStatus(sync)
                    run {
                        val host = system?.telnetHosts?.firstOrNull()
                        if (host == null) Caption("The title list comes over WiFi. Connect once over Bluetooth so the phone learns the system's WiFi address.")
                        AmigaButton(sync.actionLabel, { host?.let { h -> app.scope.launch { sync.sync(h) } } },
                            compact = true, enabled = host != null)
                    }
                    library.error?.let { Caption(it, Theme.warn) }
                }
            }
            item {
                Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                    AmigaButton("Disks", { nav.push(Route.MyDisks(systemId)) }, Modifier.weight(1f))
                    AmigaButton("Link test", { nav.push(Route.Session(systemId)) }, Modifier.weight(1f))
                    AmigaButton("Title list", { nav.push(Route.PhoneData(systemId)) }, Modifier.weight(1f))
                }
            }
            item {
                Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                    AmigaButton("Pico WiFi", { nav.push(Route.PicoWifi(systemId)) }, Modifier.weight(1f))
                    AmigaButton("Controllers", { nav.push(Route.Pads(systemId)) }, Modifier.weight(1f))
                    AmigaButton("Machines", { nav.push(Route.Machines(systemId)) }, Modifier.weight(1f))
                }
            }
            item {
                Panel("WHDLoad updates") {
                    Caption("Looks at whdload.de for newer slaves for the games on games.hdf; a game with one offers Update slave.")
                    AmigaButton(if (whdBusy) "Checking..." else "Check now", { checkWhd() }, compact = true,
                        enabled = !whdBusy && system?.telnetHosts?.firstOrNull() != null)
                    for (l in whdLog) Caption(l, if (l.startsWith("Could not")) Theme.warn else Theme.dim)
                    Caption("A game that is not in the list yet, from a ready-made WHDLoad pack:")
                    AmigaButton("New WHDLoad game", { nav.push(Route.WhdAdd(systemId, null)) }, compact = true)
                }
            }
            item {
                val parts = listOfNotNull(system?.lastLink?.let { "Last connected via ${it.label}" } ?: "Not connected yet",
                    system?.telnetHosts?.firstOrNull()?.let { "WiFi $it" })
                Caption(parts.joinToString(" · "))
            }
        }
    }
}

/** Two tiles a row. */
private fun <T> androidx.compose.foundation.lazy.LazyListScope.items2(
    list: List<T>, content: @Composable androidx.compose.foundation.layout.RowScope.(Int, T) -> Unit,
) {
    for (row in list.indices step 2) item(key = "tiles$row") {
        Row(horizontalArrangement = Arrangement.spacedBy(14.dp)) {
            content(row, list[row])
            if (row + 1 < list.size) content(row + 1, list[row + 1])
            else androidx.compose.foundation.layout.Spacer(Modifier.weight(1f))
        }
    }
}

/** One of the landing page's four tiles: the section's colour, a white outline, its name and count. */
@Composable
fun SectionTile(index: Int, section: CatalogIndex.Section, count: Int, modifier: Modifier, onClick: () -> Unit) {
    val shape = RoundedCornerShape(18.dp)
    Column(
        modifier.heightIn(min = 110.dp).background(Theme.tile(index), shape).border(3.dp, Theme.text, shape)
            .clickable(onClick = onClick).padding(16.dp),
        verticalArrangement = Arrangement.spacedBy(6.dp),
    ) {
        FitText(section.name, color = Theme.tileText(index), fontSize = 22f)
        Text(if (count == 0) "nothing here yet" else "${SyncText.count(count)} ${if (count == 1) "entry" else "entries"}",
            color = Theme.tileText(index), fontSize = 14.sp)
    }
}

@Composable
fun searchColors() = OutlinedTextFieldDefaults.colors(
    focusedBorderColor = Theme.accent, unfocusedBorderColor = Theme.button, focusedContainerColor = Theme.rowA,
    unfocusedContainerColor = Theme.rowA, cursorColor = Theme.accent, focusedTextColor = Theme.text,
    unfocusedTextColor = Theme.text, focusedPlaceholderColor = Theme.dim, unfocusedPlaceholderColor = Theme.dim,
)

fun mutableStateOfString() = androidx.compose.runtime.mutableStateOf("")

/** One line that shrinks, then two lines at a space, rather than wrap mid-word when the phone's font size is large. */
@Composable
fun FitText(text: String, color: androidx.compose.ui.graphics.Color, fontSize: Float) {
    var size by androidx.compose.runtime.remember(text) { androidx.compose.runtime.mutableFloatStateOf(fontSize) }
    var wrap by androidx.compose.runtime.remember(text) { androidx.compose.runtime.mutableStateOf(false) }
    Text(text, color = color, fontSize = size.sp, fontWeight = FontWeight.Bold, maxLines = if (wrap) 3 else 1, softWrap = wrap,
        onTextLayout = { if (!wrap && it.didOverflowWidth) { if (size > fontSize * 0.75f) size *= 0.9f else if (' ' in text) wrap = true else if (size > fontSize * 0.6f) size *= 0.9f } })
}
