package com.davidclark.retronano.ui

import com.davidclark.retronano.library.TitleListWriter
import com.davidclark.retronano.library.TitleSearch

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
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
import kotlinx.coroutines.launch
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.davidclark.retronano.Nav
import com.davidclark.retronano.RetroNanoApp
import com.davidclark.retronano.Route
import com.davidclark.retronano.library.CatalogIndex
import com.davidclark.retronano.play.ConnectorShell
import com.davidclark.retronano.sync.SyncState
import com.davidclark.retronano.sync.SyncText

/** One section: an A-Z bar (the titles' folders, as on the web launcher), search, and a grid of covers
 *  (a list for Workbench). */
@Composable
fun SectionScreen(app: RetroNanoApp, nav: Nav, systemId: String, section: CatalogIndex.Section, onBack: () -> Unit) {
    val library = app.session(systemId).library
    val favs = app.session(systemId).favourites
    val shell = remember { ConnectorShell(app.connector, systemId) }
    LaunchedEffect(Unit) { library.reloadIfChanged() }
    KeepListFresh(app, systemId)
    LaunchedEffect(Unit) { favs.fetch(shell) }        // the shared list may have changed elsewhere
    // the star is a filter over the letters: on, only favourites, and only the letters that have some
    var favOnly by rememberSaveable { mutableStateOf(false) }
    val all = library.titles(section.id)
    val titles = if (favOnly) all.filter { favs.isFav(it) } else all
    val letters = titles.mapNotNull { it.folder }.filter { it.isNotEmpty() }.distinct()
    val defaultLetter = if ("A" in letters) "A" else letters.firstOrNull()
    var letter by rememberSaveable { mutableStateOf<String?>(null) }
    var query by rememberSaveable { mutableStateOf("") }
    val shownLetter = letter?.takeIf { it in letters } ?: defaultLetter
    val q = TitleSearch.key(query)              // the shared search rule (tools/search_cases.json)
    val shown = when {
        q.isNotEmpty() -> titles.filter { TitleSearch.matchesKey(it.title, q) }
        letters.size > 1 && shownLetter != null -> titles.filter { it.folder == shownLetter }
        else -> titles
    }
    val gridState = rememberLazyGridState()
    val listState = rememberLazyListState()
    val scope = rememberCoroutineScope()

    AmigaPage(section.name, onBack, actions = {
        Text(if (favOnly) "${titles.size} favourites" else "${SyncText.count(titles.size)} items",
            color = Theme.dim, fontSize = 12.sp, modifier = Modifier.padding(end = 8.dp))
        val shape = RoundedCornerShape(8.dp)
        if (section.id in TitleListWriter.DISK_DIRS) {
            Box(Modifier.padding(end = 8.dp).sizeIn(minWidth = 44.dp, minHeight = 38.dp)
                .background(Theme.button, shape).border(1.5.dp, Theme.accent, shape)
                .clickable { nav.push(Route.Add(systemId, section.id)) },
                contentAlignment = Alignment.Center) {
                Text("+", color = Theme.accent, fontSize = 22.sp)
            }
        }
        Box(Modifier.padding(end = 10.dp).sizeIn(minWidth = 44.dp, minHeight = 38.dp)
            .background(if (favOnly) Theme.star else Theme.button, shape).border(1.5.dp, Theme.star, shape)
            .clickable { favOnly = !favOnly; scope.launch { gridState.scrollToItem(0); listState.scrollToItem(0) } },
            contentAlignment = Alignment.Center) {
            Text("★", color = if (favOnly) Theme.bg else Theme.star, fontSize = 20.sp)
        }
    }) { pad ->
        Column(Modifier.fillMaxSize().padding(pad)) {
            OutlinedTextField(query, { query = it }, Modifier.fillMaxWidth().padding(horizontal = 12.dp, vertical = 8.dp),
                singleLine = true, placeholder = { Text("Search ${section.name.lowercase()}") }, colors = searchColors())
            if (letters.size > 1 && q.isEmpty()) {
                val barState = rememberLazyListState(maxOf(0, letters.indexOf(shownLetter) - 3))
                LazyRow(Modifier.fillMaxWidth().background(Theme.head), state = barState,
                    contentPadding = PaddingValues(horizontal = 12.dp, vertical = 8.dp),
                    horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                    items(letters.size) { i ->
                        val l = letters[i]
                        val on = l == shownLetter
                        val shape = RoundedCornerShape(8.dp)
                        Box(Modifier.sizeIn(minWidth = 38.dp, minHeight = 38.dp)
                            .background(if (on) Theme.accent else Theme.button, shape)
                            .border(1.5.dp, if (on) Theme.accent else Theme.text, shape)
                            .clickable { letter = l; scope.launch { gridState.scrollToItem(0); listState.scrollToItem(0) } }.padding(horizontal = 8.dp),
                            contentAlignment = Alignment.Center) {
                            Text(l, color = if (on) Theme.bg else Theme.text, fontWeight = FontWeight.Bold)
                        }
                    }
                }
            }
            if (section.id == "workbench") {
                LazyColumn(Modifier.fillMaxSize(), state = listState) {
                    itemsIndexed(shown, key = { _, t -> t.id }) { i, t ->
                        TitleRow(t, library, fav = !favOnly && favs.isFav(t), modifier = Modifier.fillMaxWidth()
                            .background(if (i % 2 == 0) Theme.rowA else Theme.rowB)
                            .clickable { nav.push(Route.Title(systemId, t)) }.padding(12.dp))
                    }
                }
            } else {
                val demos = section.id == "demos"
                LazyVerticalGrid(GridCells.Adaptive(if (demos) 150.dp else 104.dp), Modifier.fillMaxSize(), gridState,
                    contentPadding = PaddingValues(12.dp), horizontalArrangement = Arrangement.spacedBy(12.dp),
                    verticalArrangement = Arrangement.spacedBy(16.dp)) {
                    items(shown, key = { it.id }) { t ->
                        CoverCell(t, library, aspect = if (demos) 4f / 3f else 3f / 4f, fav = !favOnly && favs.isFav(t),
                            modifier = Modifier.clickable { nav.push(Route.Title(systemId, t)) })
                    }
                    if (shown.isEmpty()) item(span = { GridItemSpan(maxLineSpan) }) {
                        Caption(when {
                            q.isNotEmpty() -> "No match."
                            favOnly -> if (favs.loaded) "No favourites here yet: open a title and tap ★." else "Reading the favourites..."
                            else -> "Nothing here yet."
                        })
                    }
                }
            }
        }
    }
}
