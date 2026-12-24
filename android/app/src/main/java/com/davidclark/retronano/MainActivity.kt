package com.davidclark.retronano

import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.BackHandler
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.compose.setContent
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveableStateHolder
import androidx.compose.ui.platform.LocalView
import com.davidclark.retronano.library.CatalogIndex
import com.davidclark.retronano.library.CatalogTitle
import com.davidclark.retronano.link.BleCentral
import com.davidclark.retronano.ui.AcornAddDiskScreen
import com.davidclark.retronano.ui.AcornControlsScreen
import com.davidclark.retronano.ui.AcornHomeScreen
import com.davidclark.retronano.ui.AcornSectionScreen
import com.davidclark.retronano.ui.AcornTitleScreen
import com.davidclark.retronano.ui.ControlsScreen
import com.davidclark.retronano.ui.MachineScreen
import com.davidclark.retronano.ui.MyDisksScreen
import com.davidclark.retronano.ui.WhdAddScreen
import com.davidclark.retronano.ui.EditScreen
import com.davidclark.retronano.ui.AddScreen
import com.davidclark.retronano.ui.PhoneDataScreen
import com.davidclark.retronano.ui.RetroNanoTheme
import com.davidclark.retronano.ui.ScanScreen
import com.davidclark.retronano.ui.SectionScreen
import com.davidclark.retronano.ui.SessionScreen
import com.davidclark.retronano.ui.SystemHomeScreen
import com.davidclark.retronano.ui.TitleScreen

/** The pages, as a stack (the iPhone app's NavigationStack). */
sealed class Route {
    data object Scan : Route()
    data class Home(val systemId: String) : Route()
    /** The Amiga's pages; [Home] chooses the machine. */
    data class Amiga(val systemId: String) : Route()
    data class Acorn(val systemId: String) : Route()
    data class AcornSection(val systemId: String, val section: CatalogIndex.Section) : Route()
    data class AcornTitle(val systemId: String, val title: CatalogTitle) : Route()
    data class AcornControls(val systemId: String, val title: CatalogTitle) : Route()
    data class C64(val systemId: String) : Route()
    data class C64Title(val systemId: String, val key: String) : Route()
    data class C64Add(val systemId: String) : Route()
    data class AcornAddDisk(val systemId: String) : Route()
    data class AcornList(val systemId: String) : Route()
    data class Section(val systemId: String, val section: CatalogIndex.Section) : Route()
    data class Title(val systemId: String, val title: CatalogTitle) : Route()
    data class Controls(val systemId: String, val title: CatalogTitle) : Route()
    data class Edit(val systemId: String, val title: CatalogTitle) : Route()
    data class Add(val systemId: String, val section: String) : Route()
    data class MyDisks(val systemId: String) : Route()
    /** New WHDLoad game ([title] null) or Add WHDLoad version (for [title]). */
    data class WhdAdd(val systemId: String, val title: CatalogTitle?) : Route()
    data class PicoWifi(val systemId: String) : Route()
    data class Pads(val systemId: String) : Route()
    data class Machines(val systemId: String) : Route()
    data class PhoneData(val systemId: String) : Route()
    data class Session(val systemId: String) : Route()
}

class Nav {
    val stack = mutableStateListOf<Route>(Route.Scan)
    val top get() = stack.last()
    fun push(r: Route) { stack.add(r) }
    fun pop() { if (stack.size > 1) stack.removeAt(stack.lastIndex) }
}

class MainActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val app = application as RetroNanoApp
        setContent {
            AtLeastIPhoneWidth {
            RetroNanoTheme {
                val nav = remember { Nav() }
                val ask = rememberLauncherForActivityResult(ActivityResultContracts.RequestMultiplePermissions()) {
                    app.central.refreshState()
                    app.central.startScan()
                }
                LaunchedEffect(Unit) {
                    if (!app.central.hasPermissions()) ask.launch(BleCentral.permissions()) else app.central.startScan()
                }
                KeepScreenOnWhile(app.anySyncActive)
                BackHandler(enabled = nav.stack.size > 1) { nav.pop() }
                val back: () -> Unit = { nav.pop() }
                val holder = rememberSaveableStateHolder()
                val r = nav.top
                // each page keeps its remembered state (letter, scroll position) while it is in the stack
                holder.SaveableStateProvider("${nav.stack.size}:${r.hashCode()}") { Page(app, nav, r, back) { ask.launch(BleCentral.permissions()) } }
            }
            }
        }
    }

    @Composable
    private fun Page(app: RetroNanoApp, nav: Nav, r: Route, back: () -> Unit, askPermissions: () -> Unit) {
                when (r) {
                    Route.Scan -> ScanScreen(app, nav, askPermissions)
                    is Route.Home -> MachineScreen(app, nav, r.systemId, back)
                    is Route.Amiga -> SystemHomeScreen(app, nav, r.systemId, back)
                    is Route.Acorn -> AcornHomeScreen(app, nav, r.systemId, back)
                    is Route.AcornSection -> AcornSectionScreen(app, nav, r.systemId, r.section, back)
                    is Route.AcornTitle -> AcornTitleScreen(app, nav, r.systemId, r.title, back)
                    is Route.AcornControls -> AcornControlsScreen(app, r.systemId, r.title, back)
                    is Route.C64 -> com.davidclark.retronano.ui.C64HomeScreen(app, nav, r.systemId, back)
                    is Route.C64Title -> com.davidclark.retronano.ui.C64TitleScreen(app, r.systemId, r.key, back)
                    is Route.C64Add -> com.davidclark.retronano.ui.C64AddScreen(app, nav, r.systemId, back)
                    is Route.AcornAddDisk -> AcornAddDiskScreen(app, nav, r.systemId, back)
                    is Route.AcornList -> PhoneDataScreen(app, r.systemId, back, acorn = true)
                    is Route.Section -> SectionScreen(app, nav, r.systemId, r.section, back)
                    is Route.Title -> TitleScreen(app, nav, r.systemId, r.title, back)
                    is Route.Controls -> ControlsScreen(app, r.systemId, r.title, back)
                    is Route.Edit -> EditScreen(app, r.systemId, r.title, back)
                    is Route.Add -> AddScreen(app, nav, r.systemId, r.section, back)
                    is Route.MyDisks -> MyDisksScreen(app, r.systemId, back)
                    is Route.WhdAdd -> WhdAddScreen(app, nav, r.systemId, r.title, back)
                    is Route.PicoWifi -> com.davidclark.retronano.ui.PicoWifiScreen(app, r.systemId, back)
                    is Route.Pads -> com.davidclark.retronano.ui.PadsScreen(app, r.systemId, back)
                    is Route.Machines -> com.davidclark.retronano.ui.MachinesScreen(app, r.systemId, back)
                    is Route.PhoneData -> PhoneDataScreen(app, r.systemId, back)
                    is Route.Session -> SessionScreen(app, nav, r.systemId, back)
                }
    }

    override fun onResume() {
        super.onResume()
        (application as RetroNanoApp).central.startScan()
    }

    override fun onPause() {
        super.onPause()
        (application as RetroNanoApp).central.stopScan()
    }
}

/** Lays the app out at least as wide as an iPhone (390 points), so the pages look the same: a phone with a large
 *  Screen zoom (a Galaxy S9+ gives apps only 320 dp) would otherwise get two cover columns instead of three. The
 *  phone's own text size setting still applies on top. */
@Composable
fun AtLeastIPhoneWidth(content: @Composable () -> Unit) {
    val width = androidx.compose.ui.platform.LocalConfiguration.current.screenWidthDp
    val d = androidx.compose.ui.platform.LocalDensity.current
    if (width >= 390) { content(); return }
    val scaled = androidx.compose.ui.unit.Density(d.density * width / 390f, d.fontScale)
    androidx.compose.runtime.CompositionLocalProvider(androidx.compose.ui.platform.LocalDensity provides scaled, content = content)
}

/** A sync, Add or Edit stops when the phone sleeps (WiFi naps): keep the screen on while one runs. Counted, so one
 *  finishing does not turn it off under another (the sync and Add use the same view). */
@Composable
fun KeepScreenOnWhile(active: Boolean) {
    val view = LocalView.current
    DisposableEffect(active) {
        if (active) { keepingOn++; view.keepScreenOn = true }
        onDispose { if (active) { keepingOn--; view.keepScreenOn = keepingOn > 0 } }
    }
}

private var keepingOn = 0
