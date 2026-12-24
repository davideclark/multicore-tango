package com.davidclark.retronano

import com.davidclark.retronano.library.UpdateFloppy
import com.davidclark.retronano.link.HostResolver
import com.davidclark.retronano.link.TelnetLink
import com.davidclark.retronano.sync.FtpClient
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Test

/** Against a real Pico over WiFi, only when PICO_HOST is set (e.g. amiga-1.local). Read-only: version, name, the
 *  phone-data manifest. `PICO_HOST=amiga-1.local ./gradlew testDebugUnitTest --tests '*LivePicoTest*'` */
class LivePicoTest {
    private val host: String? = System.getenv("PICO_HOST")

    @Test fun mdnsAndTelnet() = runBlocking {
        assumeTrue("PICO_HOST not set", host != null)
        if (host!!.endsWith(".local")) {
            val t = System.currentTimeMillis()
            val a = HostResolver.mdnsQuery(host)
            println("LIVE mDNS $host -> ${a?.hostAddress} in ${System.currentTimeMillis() - t} ms")
            assertTrue("mDNS found no address for $host", a != null)
        }
        val r = TelnetLink(host).run(listOf("version", "name"))
        println("LIVE telnet: connect ${r.connectMs} ms, failure ${r.failure}")
        r.replies.forEach { println("LIVE > ${it.command} (${it.elapsedMs} ms): ${it.lines}") }
        assertNull(r.failure)
        assertTrue(r.replies[1].lines.any { it.startsWith("name:") })
    }

    @Test fun ftpTitleListVersion() {
        assumeTrue("PICO_HOST not set", host != null)
        val ftp = FtpClient(host!!)
        val t = System.currentTimeMillis()
        ftp.connect()
        val data = ftp.retrieveData("Launcher/library/version.txt")
        ftp.close()
        val top = String(data).lineSequence().first().trim()
        println("LIVE FTP: title list version $top (${data.size} bytes), ${System.currentTimeMillis() - t} ms")
        assertTrue(top.toIntOrNull() != null)
    }

    /** The done marker of one update floppy on the card (UPDATE_ADF, default Zyconix's): one 512-byte range read. */
    @Test fun updateFloppyMarker() = runBlocking {
        assumeTrue("PICO_HOST not set", host != null)
        val adf = System.getenv("UPDATE_ADF") ?: "Launcher/whdupdate/games-2515.adf"
        val t = System.currentTimeMillis()
        val s = UpdateFloppy.check(host!!, adf)
        println("LIVE update floppy $adf: $s in ${System.currentTimeMillis() - t} ms")
        assertTrue(s != UpdateFloppy.Done.UNKNOWN)
    }
}
