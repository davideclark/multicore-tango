package com.davidclark.retronano

import com.davidclark.retronano.library.AcornChanges
import com.davidclark.retronano.library.AcornTitles
import com.davidclark.retronano.library.Library
import com.davidclark.retronano.library.TitleList
import com.davidclark.retronano.link.TelnetLink
import com.davidclark.retronano.play.Board
import com.davidclark.retronano.play.Cores
import com.davidclark.retronano.sync.LibrarySync
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.test.resetMain
import kotlinx.coroutines.test.setMain
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Test
import java.nio.file.Files

/** Against a real board over WiFi, only with ACORN_HOST set: the list is fetched, and a favourite set and taken off again on
 *  the Memory Test title. Starts and stops nothing. */
class AcornLiveTest {
    @OptIn(kotlinx.coroutines.ExperimentalCoroutinesApi::class)
    @Test fun listAndOneChange() {
        val host = System.getenv("ACORN_HOST").orEmpty()
        assumeTrue(host.isNotEmpty())
        Dispatchers.setMain(Dispatchers.Default)
        val dir = Files.createTempDirectory("acorn").toFile()
        try {
            runBlocking {
                val t0 = System.currentTimeMillis()
                fun at(s: String) = println("%5d ms  %s".format(System.currentTimeMillis() - t0, s))
                val board = Board({ c, stop -> TelnetLink(host).run(c, stopWhen = stop) }, {})
                val now = board.refresh()
                at("$now")
                assumeTrue(Cores.writeBlock(now) == null)
                val scope = CoroutineScope(Dispatchers.Default)
                val sync = LibrarySync(dir, scope, TitleList.ACORN_REMOTE)
                val library = Library(dir, acorn = true)
                sync.sync(host)
                at("${sync.state} ${sync.log}")
                library.load()
                assertEquals(null, library.error)
                at(library.index!!.sections.joinToString { "${it.name}: ${it.count}" } + ", ${library.acornDisks.size} disks")
                assertNotNull(library.acornSystem)
                val test = library.titles("beeb").single { it.title.equals("memory test", ignoreCase = true) }
                val changes = AcornChanges(java.io.File(dir, "changes.json"), library, sync, board, scope) { host }
                changes.readFavourites()
                val before = changes.favourites
                at("${before.size} favourites")
                val id = AcornTitles.id(test)
                assertTrue(id !in before)
                changes.change(test, "fav", AcornChanges.ON)
                changes.change(test, "tested", "2026-12-24")
                for (i in 1..150) { if (changes.pending.isEmpty()) break; Thread.sleep(100) }
                at("saved: ${changes.pending.isEmpty()} ${changes.why} ${changes.told}")
                assertTrue(changes.pending.isEmpty())
                assertEquals("2026-12-24", AcornTitles.tested(library.current(test)!!.record!!))
                changes.readFavourites()
                assertTrue(id in changes.favourites)
                changes.change(test, "fav", null as String?)
                for (i in 1..150) { if (changes.pending.isEmpty()) break; Thread.sleep(100) }
                changes.readFavourites()
                assertEquals(before, changes.favourites)
                at("favourite taken off again")
            }
        } finally {
            Dispatchers.resetMain()
            dir.deleteRecursively()
        }
    }
}
