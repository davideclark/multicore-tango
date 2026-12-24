package com.davidclark.retronano.ui

import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.davidclark.retronano.library.CatalogTitle
import com.davidclark.retronano.library.Library
import com.davidclark.retronano.sync.LibrarySync
import kotlinx.coroutines.delay

/** A picture from the system's phone data, loaded off the main thread; looked for again when bundles arrive. */
@Composable
fun rememberPicture(library: Library, rel: String?, maxSide: Int = 0): ImageBitmap? {
    val gen = library.picturesGeneration
    val p by produceState<ImageBitmap?>(null, rel, gen, maxSide) { value = library.image(rel, maxSide) }
    return p
}

/** A clock that ticks once a second while [active], for times so far / left. */
@Composable
fun rememberTicker(active: Boolean): Long {
    var now by remember { mutableLongStateOf(System.currentTimeMillis()) }
    LaunchedEffect(active) {
        while (active) { now = System.currentTimeMillis(); delay(1000) }
        now = System.currentTimeMillis()
    }
    return now
}

/** The picture, or initials on a blue block when there is none. */
@Composable
fun TitlePicture(image: ImageBitmap?, title: CatalogTitle, modifier: Modifier = Modifier, fill: Boolean = false) {
    if (image != null) {
        Image(image, contentDescription = title.title, modifier = modifier,
            contentScale = if (fill) ContentScale.Crop else ContentScale.Fit)
    } else {
        Box(modifier.clip(RoundedCornerShape(6.dp)).background(Theme.button), contentAlignment = Alignment.Center) {
            val t = if (title.isWorkbench) {
                if (!title.hdd.isNullOrEmpty()) "HD" else title.title.replace("Workbench ", "").take(4)
            } else title.title.filter { it.isLetterOrDigit() }.take(2).uppercase()
            Text(t, color = Theme.dim, fontWeight = FontWeight.Bold, fontSize = 13.sp)
        }
    }
}

/** Tags as on the screens: AGA and WHDLoad in orange, "won't load" in red. */
@Composable
fun Badges(title: CatalogTitle, compact: Boolean = false) {
    val b = buildList {
        if (title.aga == true) add("AGA" to Theme.accent)
        val n = title.disks?.size ?: 0
        if (n > 1 && !title.isWorkbench) add("$n disks" to Theme.dim)
        if (title.whd != null) add((if (compact) "WHD" else "WHDLoad") to Theme.accent)
        if (title.added == true) add("added" to Theme.green)
        if (title.warn != null) add("note" to Theme.accent)
        if (title.unsupported != null) add("won't load" to Theme.warn)
    }
    if (b.isEmpty()) return
    Row(horizontalArrangement = Arrangement.spacedBy(4.dp)) {
        for ((text, color) in b) {
            Text(text, color = color, fontSize = 10.sp, fontWeight = FontWeight.Bold, maxLines = 1,
                modifier = Modifier.border(1.dp, color, RoundedCornerShape(4.dp)).padding(horizontal = 4.dp, vertical = 1.dp))
        }
    }
}

/** One cell of the grid: every cell has the same box (portrait for games, landscape for demos). */
@Composable
fun CoverCell(title: CatalogTitle, library: Library, aspect: Float, modifier: Modifier = Modifier, fav: Boolean = false) {
    val img = rememberPicture(library, title.cover ?: title.shot, maxSide = 300)
    Column(modifier.alpha(if (title.unsupported == null) 1f else 0.5f), verticalArrangement = Arrangement.spacedBy(4.dp)) {
        Box(Modifier.fillMaxWidth().aspectRatio(aspect).clip(RoundedCornerShape(6.dp))
            .border(1.dp, Theme.button, RoundedCornerShape(6.dp))) {
            TitlePicture(img, title, Modifier.fillMaxSize(), fill = true)
            if (fav) Text("★", color = Theme.star, fontSize = 18.sp, modifier = Modifier.align(Alignment.TopEnd)
                .background(Theme.bg.copy(alpha = 0.6f), RoundedCornerShape(bottomStart = 6.dp)).padding(horizontal = 4.dp))
        }
        Text(title.title, color = if (title.unsupported == null) Theme.text else Theme.dim, fontSize = 12.sp,
            fontWeight = FontWeight.SemiBold, maxLines = 2, minLines = 2, overflow = TextOverflow.Ellipsis, lineHeight = 15.sp)
        Badges(title, compact = true)
    }
}

/** One title in a list: picture (or initials), name, details, tags. */
@Composable
fun TitleRow(title: CatalogTitle, library: Library, showSection: Boolean = false, modifier: Modifier = Modifier,
             fav: Boolean = false) {
    val img = rememberPicture(library, title.cover ?: title.shot, maxSide = 160)
    Row(modifier, horizontalArrangement = Arrangement.spacedBy(12.dp), verticalAlignment = Alignment.CenterVertically) {
        TitlePicture(img, title, Modifier.size(width = 48.dp, height = 60.dp))
        Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(3.dp)) {
            Text(title.title, color = if (title.unsupported == null) Theme.text else Theme.dim, fontWeight = FontWeight.SemiBold,
                maxLines = 2, overflow = TextOverflow.Ellipsis)
            val sub = listOfNotNull(if (showSection) title.section.replaceFirstChar { it.uppercase() } else null,
                title.subtitle.ifEmpty { null }).joinToString(" · ")
            if (sub.isNotEmpty()) Text(sub, color = Theme.dim, fontSize = 12.sp, maxLines = 1, overflow = TextOverflow.Ellipsis)
            Badges(title)
        }
        if (fav) Text("★", color = Theme.star, fontSize = 18.sp)
        Text("›", color = Theme.dim, fontWeight = FontWeight.Bold, fontSize = 20.sp)
    }
}

/** While a page is open: the title list checked every 15 s (a change made on any device shows within seconds), and
 *  the page's lists read again when the copy changes or pictures arrive. */
@Composable
fun KeepListFresh(app: com.davidclark.retronano.RetroNanoApp, systemId: String) {
    val session = app.session(systemId)
    val sync = session.sync
    val library = session.library
    LaunchedEffect(sync.version) { library.reloadIfChanged() }
    LaunchedEffect(sync.picturesGeneration) { library.picturesArrived(); library.reloadIfChanged() }
    LaunchedEffect(systemId) {
        while (true) {
            app.store.system(systemId)?.telnetHosts?.firstOrNull()?.let { sync.check(it) }
            delay(5_000)
        }
    }
}

/** The sync's state in words: never red unless something is really wrong. */
@Composable
fun SyncStatus(sync: LibrarySync) {
    val now = rememberTicker(sync.isActive)
    Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
        if (sync.isActive) Busy(sync.headline(now))
        else Text(sync.headline(now), color = if (sync.isProblem) Theme.warn else Theme.text)
        if (sync.isActive && sync.filesTotal > 0) {
            @Suppress("UNUSED_VARIABLE") val tick = now   // the bytes of the file in progress are read on each tick
            val p = if (sync.bytesTotal > 0) sync.bytesDone.toDouble() / sync.bytesTotal
                else sync.filesDone.toDouble() / sync.filesTotal
            LinearProgressIndicator(progress = { p.toFloat().coerceIn(0f, 1f) }, modifier = Modifier.fillMaxWidth(),
                color = Theme.accent, trackColor = Theme.button)
        }
        sync.detail()?.let { Caption(it) }
    }
}

/** A small label: value row. */
@Composable
fun Labeled(label: String, value: String, color: Color = Theme.text) {
    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        Text(label, color = Theme.dim, fontSize = 13.sp, modifier = Modifier.width(110.dp))
        Text(value, color = color, fontSize = 14.sp)
    }
}
