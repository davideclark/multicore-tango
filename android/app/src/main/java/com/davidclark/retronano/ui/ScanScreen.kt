package com.davidclark.retronano.ui

import android.content.Intent
import android.provider.Settings
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.davidclark.retronano.Nav
import com.davidclark.retronano.RetroNanoApp
import com.davidclark.retronano.Route
import com.davidclark.retronano.link.BleLink
import com.davidclark.retronano.link.BtState
import com.davidclark.retronano.link.DiscoveredPico
import com.davidclark.retronano.model.SavedSystem

/** The systems: those seen over Bluetooth now, and those saved before (reachable over WiFi when out of range). */
@Composable
fun ScanScreen(app: RetroNanoApp, nav: Nav, askPermissions: () -> Unit) {
    val central = app.central
    val store = app.store
    val context = LocalContext.current
    var forgetting by remember { mutableStateOf<SavedSystem?>(null) }

    val inRange = central.sortedPicos
    val others = store.systems.filter { s ->
        inRange.none { p -> p.id == s.bleId || (p.name?.equals(s.name, ignoreCase = true) == true) }
    }.sortedWith(compareBy(String.CASE_INSENSITIVE_ORDER) { it.name })

    AmigaPage("Multicore", onBack = null) { pad ->
        LazyColumn(Modifier.fillMaxSize().padding(pad), contentPadding = androidx.compose.foundation.layout.PaddingValues(16.dp),
            verticalArrangement = Arrangement.spacedBy(8.dp)) {
            if (central.state != BtState.ON) item {
                Panel {
                    Text("⚠ ${BleLink.describe(central.state)}", color = Theme.dim)
                    when (central.state) {
                        BtState.NO_PERMISSION -> AmigaButton("Allow Bluetooth", askPermissions, compact = true)
                        BtState.OFF -> AmigaButton("Bluetooth settings", {
                            context.startActivity(Intent(Settings.ACTION_BLUETOOTH_SETTINGS))
                        }, compact = true)
                        else -> {}
                    }
                }
            }
            central.scanError?.let { e -> item { Caption(e, Theme.warn) } }
            item { SectionHeader("In Bluetooth range") }
            if (inRange.isEmpty()) item {
                if (central.isScanning) Busy("Looking for systems...") else Caption("Not scanning")
            }
            items(inRange, key = { it.id }) { p ->
                PicoRow(p, store.match(p.id, p.name)) {
                    val s = store.remember(p.id, p.name)
                    nav.push(Route.Home(s.id))
                }
            }
            if (others.isNotEmpty()) {
                item { SectionHeader("Saved systems") }
                items(others, key = { it.id }) { s ->
                    Column(
                        Modifier.fillMaxWidth().background(Theme.rowB, androidx.compose.foundation.shape.RoundedCornerShape(10.dp))
                            .clickable { nav.push(Route.Home(s.id)) }.padding(12.dp),
                    ) {
                        Row(verticalAlignment = Alignment.CenterVertically) {
                            Text(s.name, fontWeight = FontWeight.SemiBold, fontSize = 17.sp, modifier = Modifier.weight(1f))
                            TextButton(onClick = { forgetting = s }) { Text("Forget", color = Theme.dim) }
                        }
                        Caption(s.telnetHosts.firstOrNull()?.let { "WiFi: $it" } ?: "No WiFi address known")
                    }
                }
                item { Caption("Not seen over Bluetooth now; they can still be reached over WiFi.") }
            }
        }
    }

    forgetting?.let { s ->
        AlertDialog(
            onDismissRequest = { forgetting = null },
            title = { Text("Forget ${s.name}?") },
            text = { Text("It is found again when it is in Bluetooth range.") },
            confirmButton = { TextButton({ store.forget(s.id); forgetting = null }) { Text("Forget", color = Theme.warn) } },
            dismissButton = { TextButton({ forgetting = null }) { Text("Cancel") } },
            containerColor = Theme.rowA,
        )
    }
}

@Composable
fun SectionHeader(text: String) =
    Text(text.uppercase(), color = Theme.dim, fontSize = 12.sp, fontWeight = FontWeight.Bold, letterSpacing = 0.6.sp,
        modifier = Modifier.padding(top = 8.dp))

@Composable
private fun PicoRow(pico: DiscoveredPico, saved: SavedSystem?, onClick: () -> Unit) {
    Row(
        Modifier.fillMaxWidth().background(Theme.rowA, androidx.compose.foundation.shape.RoundedCornerShape(10.dp))
            .clickable(onClick = onClick).padding(12.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(2.dp)) {
            Text(pico.name ?: "Unknown name", fontWeight = FontWeight.SemiBold, fontSize = 17.sp)
            Text(when (pico.isNamed) {
                true -> "Named system"
                false -> "New system (not set up)"
                null -> "Named? not advertised"
            }, color = if (pico.isNamed == false) Theme.accent else Theme.dim, fontSize = 13.sp)
            saved?.telnetHosts?.firstOrNull()?.let { Caption("WiFi: $it") }
        }
        Text("${pico.rssi} dBm", color = Theme.dim, fontSize = 12.sp)
        Text("  ›", color = Theme.dim, fontSize = 20.sp)
    }
}
