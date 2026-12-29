package com.davidclark.retronano

import android.app.Application
import com.davidclark.retronano.library.AcornChanges
import com.davidclark.retronano.library.DriveState
import com.davidclark.retronano.library.Favourites
import com.davidclark.retronano.library.Library
import com.davidclark.retronano.library.TitleList
import com.davidclark.retronano.play.Board
import com.davidclark.retronano.play.Cores
import com.davidclark.retronano.link.BleCentral
import com.davidclark.retronano.link.PicoConnector
import com.davidclark.retronano.model.SystemStore
import com.davidclark.retronano.sync.LibrarySync
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import java.io.File

/** One system's objects, kept while the app runs so a sync carries on while the user moves between pages. */
class SystemSession(app: RetroNanoApp, val systemId: String) {
    val root = File(app.filesDir, "Systems/$systemId")
    /** This phone's copy of the system's title list (docs/master-title-list-design-2026-12-07.md). */
    val libraryRoot = File(root, "Launcher/library")
    val library = Library(libraryRoot) { app.assets.open("amiga/demo_whd.json").use { it.readBytes().decodeToString() } }
    /** What the board runs, and changing it. */
    val board = Board(app.connector, systemId)
    /** The card may be read now: not while an Acorn runs that a read would restart. */
    val mayRead = { board.now.let { it == null || it.running !in Cores.ACORN || it.shares } }
    val sync = LibrarySync(libraryRoot, app.scope, allowed = mayRead)
    val drives = DriveState()
    val favourites = Favourites(app, systemId)
    /** The Acorn list beside it (docs/card-format-acorn.md). */
    val acornRoot = File(root, TitleList.ACORN_REMOTE)
    val acornLibrary = Library(acornRoot, acorn = true)
    val acornSync = LibrarySync(acornRoot, app.scope, TitleList.ACORN_REMOTE, mayRead)
    val acornChanges = AcornChanges(File(root, "acorn-changes.json"), acornLibrary, acornSync, board, app.scope) {
        app.store.system(systemId)?.telnetHosts?.firstOrNull()
    }
    /** The C64's games and pictures (docs/card-format-c64.md). */
    val c64 = com.davidclark.retronano.library.C64Library(File(root, "Launcher/c64"))
    /** New WHDLoad game / Add WHDLoad version: one install at a time, kept here while its page is closed. */
    val whdPack = com.davidclark.retronano.library.whd.WhdPackJob()

    init {
        // the phone data of before the title list (Launcher/phone): not used any more
        File(root, "Launcher/phone").takeIf { it.isDirectory }?.let { Thread { it.deleteRecursively() }.start() }
    }
}

class RetroNanoApp : Application() {
    lateinit var central: BleCentral
        private set
    lateinit var store: SystemStore
        private set
    lateinit var connector: PicoConnector
        private set
    /** Work that must outlive a page (a sync, a Play in progress). */
    val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main)
    private val sessions = mutableMapOf<String, SystemSession>()

    override fun onCreate() {
        super.onCreate()
        central = BleCentral(this)
        store = SystemStore(this)
        connector = PicoConnector(this, central, store)
        connector.copying = { id -> sessions[id]?.let { it.sync.isActive || it.acornSync.isActive } == true }
    }

    fun session(systemId: String) = sessions.getOrPut(systemId) { SystemSession(this, systemId) }

    /** Any sync running (the screen is kept on meanwhile). */
    val anySyncActive get() = sessions.values.any { it.sync.isActive || it.acornSync.isActive }
}
