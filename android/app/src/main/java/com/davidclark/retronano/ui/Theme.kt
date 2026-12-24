package com.davidclark.retronano.ui

import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.material3.TopAppBar
import androidx.compose.material3.TopAppBarDefaults
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.davidclark.retronano.play.StepLog

/** The screens' look (esp32p4/main/ui.cpp), as ios/RetroNano Views/Theme.swift. */
object Theme {
    /** Favourites: the star, gold. */
    val star = Color(0xFFFFCC33)
    val bg = Color(0, 24, 56)          // C_BG
    val rowA = Color(0, 36, 80)        // C_ROW_A
    val rowB = Color(0, 46, 98)        // C_ROW_B
    val head = Color(0, 85, 170)       // C_HEAD: header and bottom bars
    val text = Color.White             // C_TEXT
    val dim = Color(150, 170, 200)     // C_DIM
    val accent = Color(255, 136, 0)    // C_ACCENT: PLAY, the system name, AGA
    val warn = Color(255, 90, 90)      // C_WARN
    val button = Color(0, 60, 130)     // C_BTN
    val on = Color(0, 120, 60)         // C_BTN_DOWN: a button that is on
    val green = Color(76, 195, 138)

    /** The home tiles: Workbench, Games, Demos, Utilities (TILE_COLOUR). */
    private val tiles = listOf(Color(0, 85, 170), Color(255, 136, 0), Color(136, 68, 204), Color(34, 153, 85))
    fun tile(i: Int) = tiles[i % tiles.size]
    /** Text on a tile: dark on the orange one, white on the others. */
    fun tileText(i: Int) = if (i % tiles.size == 1) bg else text

    val colors = darkColorScheme(
        primary = accent, onPrimary = bg, background = bg, onBackground = text, surface = rowA, onSurface = text,
        surfaceVariant = rowB, onSurfaceVariant = dim, secondary = head, onSecondary = text, error = warn,
        surfaceContainer = rowA, surfaceContainerHigh = rowB, surfaceContainerHighest = rowB, outline = dim,
    )
}

@Composable
fun RetroNanoTheme(content: @Composable () -> Unit) = MaterialTheme(colorScheme = Theme.colors, content = content)

/** A page in the screens' colours: navy background, the blue header bar with a back arrow, white title. */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun AmigaPage(title: String, onBack: (() -> Unit)?, actions: @Composable RowScope.() -> Unit = {},
              content: @Composable (PaddingValues) -> Unit) {
    Scaffold(
        containerColor = Theme.bg,
        topBar = {
            TopAppBar(
                title = { Text(title, maxLines = 1, overflow = TextOverflow.Ellipsis, fontWeight = FontWeight.SemiBold) },
                navigationIcon = {
                    if (onBack != null) IconButton(onClick = onBack) {
                        Icon(Icons.AutoMirrored.Filled.ArrowBack, contentDescription = "Back")
                    }
                },
                actions = actions,
                colors = TopAppBarDefaults.topAppBarColors(containerColor = Theme.head, titleContentColor = Theme.text,
                    navigationIconContentColor = Theme.text, actionIconContentColor = Theme.text),
            )
        },
        content = content,
    )
}

/** A screen button: blue with a white outline; [primary] (PLAY) is orange with dark text; [on] is green. */
@Composable
fun AmigaButton(text: String, onClick: () -> Unit, modifier: Modifier = Modifier, primary: Boolean = false,
                on: Boolean = false, compact: Boolean = false, enabled: Boolean = true, big: Boolean = false) {
    val shape = RoundedCornerShape(12.dp)
    Button(
        onClick = onClick, enabled = enabled, shape = shape,
        modifier = modifier.heightIn(min = if (compact) 38.dp else 48.dp).alpha(if (enabled) 1f else 0.45f),
        border = BorderStroke(2.dp, if (primary) Theme.accent else Theme.text),
        contentPadding = PaddingValues(horizontal = if (compact) 12.dp else 16.dp, vertical = 4.dp),
        colors = ButtonDefaults.buttonColors(
            containerColor = if (primary) Theme.accent else if (on) Theme.on else Theme.button,
            contentColor = if (primary) Theme.bg else Theme.text,
            disabledContainerColor = if (primary) Theme.accent else if (on) Theme.on else Theme.button,
            disabledContentColor = if (primary) Theme.bg else Theme.text,
        ),
    ) {
        Text(text, fontWeight = if (big) FontWeight.Black else FontWeight.SemiBold,
            fontSize = if (big) 20.sp else if (compact) 14.sp else 16.sp, maxLines = 2, overflow = TextOverflow.Ellipsis,
            textAlign = androidx.compose.ui.text.style.TextAlign.Center)
    }
}

/** A panel of the screens: a blue block with a thin outline. */
@Composable
fun Panel(title: String? = null, modifier: Modifier = Modifier, content: @Composable ColumnScope.() -> Unit) {
    Column(
        modifier.fillMaxWidth().clip(RoundedCornerShape(14.dp)).background(Theme.rowA)
            .border(1.dp, Theme.button, RoundedCornerShape(14.dp)).padding(14.dp),
        verticalArrangement = Arrangement.spacedBy(10.dp),
    ) {
        if (title != null) Text(title.uppercase(), color = Theme.dim, fontSize = 12.sp, fontWeight = FontWeight.Bold,
            letterSpacing = 0.6.sp)
        content()
    }
}

@Composable
fun Busy(text: String) {
    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
        CircularProgressIndicator(Modifier.size(18.dp), color = Theme.accent, strokeWidth = 2.dp)
        Text(text, color = Theme.text)
    }
}

@Composable
fun ReplyText(lines: List<String>) {
    SelectionContainer {
        Text(if (lines.isEmpty()) "(no output)" else lines.joinToString("\n"), fontFamily = FontFamily.Monospace,
            fontSize = 12.sp, color = Theme.text)
    }
}

@Composable
fun Caption(text: String, color: Color = Theme.dim) = Text(text, color = color, fontSize = 13.sp)

/** The outcome of an action: a short line, the log folded away. */
@Composable
fun ResultView(action: String, log: StepLog) {
    var open by remember { mutableStateOf(false) }
    Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
        Text((if (log.ok) "✓ $action: done" else "✗ $action: failed") + if (open) "  ▾" else "  ▸",
            color = if (log.ok) Theme.text else Theme.warn, fontWeight = FontWeight.SemiBold,
            modifier = Modifier.clickable { open = !open })
        if (open) ReplyText(log.lines)
        if (log.releaseUncertain) Text("The Amiga may still be held in reset. Try Reset.", color = Theme.warn)
    }
}

/** Segmented choice: one of a few buttons is on. */
@Composable
fun <T> Segmented(options: List<Pair<T, String>>, selected: T, enabled: Boolean = true, onSelect: (T) -> Unit) {
    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        for ((v, label) in options) {
            AmigaButton(label, { onSelect(v) }, on = v == selected, compact = true, enabled = enabled)
        }
    }
}

@Composable
fun FullScreenBox(content: @Composable () -> Unit) = Box(Modifier.fillMaxSize().background(Theme.bg)) { content() }
