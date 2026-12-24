package com.davidclark.retronano.ui

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.davidclark.retronano.RetroNanoApp
import com.davidclark.retronano.sync.SyncState
import com.davidclark.retronano.sync.SyncText
import kotlinx.coroutines.launch

/** A system's title list on this phone: the copy of `Launcher/library/` on the Tang's card, fetched over WiFi (FTP). */
@Composable
fun PhoneDataScreen(app: RetroNanoApp, systemId: String, onBack: () -> Unit, acorn: Boolean = false) {
    val session = app.session(systemId)
    val system = app.store.system(systemId)
    val sync = if (acorn) session.acornSync else session.sync
    val library = if (acorn) session.acornLibrary else session.library
    val host = system?.telnetHosts?.firstOrNull()
    val now = rememberTicker(sync.isActive)

    AmigaPage("Title list", onBack) { pad ->
        Column(Modifier.fillMaxSize().padding(pad).verticalScroll(rememberScrollState()).padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(14.dp)) {
            Panel {
                Labeled("From", host ?: "no WiFi address known")
                Labeled("Version", if (sync.hasCopy) "${sync.version}" else "none yet")
                Labeled("Titles", SyncText.count(library.sections.values.sumOf { it.size }))
                Labeled("Machines", library.system.profiles.joinToString(", ").ifEmpty { "none defined" },
                    if (library.system.profiles.isEmpty() && sync.hasCopy) Theme.warn else Theme.text)
                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    if (sync.isActive) {
                        AmigaButton("Stop", { sync.stop() }, compact = true)
                    } else {
                        AmigaButton(sync.actionLabel, { host?.let { h -> app.scope.launch { sync.sync(h) } } },
                            compact = true, enabled = host != null)
                        AmigaButton("Clear copy", {
                            sync.clearCache()
                            app.scope.launch { library.reloadIfChanged() }
                        }, compact = true)
                    }
                }
                Caption("The Pico keeps the one list on the Tang's card; every screen, phone and the web launcher keeps a " +
                    "copy and checks it every 15 s. Needs WiFi: the phone and the system on the same network.")
            }
            if (sync.state != SyncState.Idle || sync.log.isNotEmpty()) {
                Panel("Progress") {
                    SyncStatus(sync)
                    @Suppress("UNUSED_VARIABLE") val tick = now
                    if (sync.filesTotal > 0) Labeled("Files", "${sync.filesDone} of ${sync.filesTotal}")
                    sync.current?.let { Text(it, fontFamily = FontFamily.Monospace, fontSize = 12.sp, color = Theme.dim) }
                }
                Panel("Log") { ReplyText(sync.log) }
            }
        }
    }
}
