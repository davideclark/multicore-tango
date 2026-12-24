package com.davidclark.retronano

import com.davidclark.retronano.library.whd.AmigaIcon
import com.davidclark.retronano.library.whd.Ofs
import com.davidclark.retronano.library.whd.WhdPack
import kotlinx.serialization.json.Json
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Test
import java.io.File

/** Adding a WHDLoad game from a pack, as tools/whdpack.py. The comparison with Python needs a real pack and the
 *  Python outputs for it in the folder WHDPACK_SAMPLE names (not in git: Retroplay's packs are not ours to commit). */
class WhdPackTest {
    @Test fun packageNames() {
        assertEquals("Xenon2", WhdPack.packageName("Xenon2_v1.13_2Disk_0297.lha"))
        assertEquals("Xenon", WhdPack.packageName("/x/Xenon_v1.2_0399.LHA"))
    }

    @Test fun picoCommand() {
        assertEquals("whd \"DH1:X/Xenon\" \"Xenon.slave\" PRELOAD \"CUSTOM1=a b\"",
            WhdPack.picoCommand("DH1:X/Xenon", "Xenon.slave", listOf("PRELOAD", "CUSTOM1=a b")))
    }

    @Test fun iconArgs() {
        assertEquals(listOf("PRELOAD", "CUSTOM1=\"1 2\""), AmigaIcon.whdloadArgs(listOf("SLAVE=a.slave", "PRELOAD", "(NOVBRMOVE)",
            ";comment", "IM1=xyz", "PRELOADSIZE=8000", "CUSTOM1=1 2", "*** DON'T EDIT THE FOLLOWING LINES ***")))
    }

    @Test fun resultFromFloppy() {
        val running = Ofs.make("WHDLAUNCH", listOf("launch" to "x".toByteArray(), "reports" to "r".toByteArray()))
        assertNull(WhdPack.result(running).first)
        val ok = Ofs.make("WHDLAUNCH", listOf("reports" to "r".toByteArray(), "done" to "OK\n".toByteArray()))
        assertEquals(true to "", WhdPack.result(ok))
        val bad = Ofs.make("WHDLAUNCH", listOf("done" to "FAILED some files differ after unpacking\n".toByteArray(),
            "check.log" to "Games:X/Xenon/a: bad\n".toByteArray()))
        assertEquals(false to "some files differ after unpacking\nGames:X/Xenon/a: bad\n", WhdPack.result(bad))
        // a big file over many data blocks reads back whole
        val big = ByteArray(40_000) { (it * 7).toByte() }
        assertArrayEquals(big, Ofs.readFile(Ofs.make("V", listOf("big" to big)), "BIG"))
    }

    /** Searches and fetches on ftp.grandis.nu for real (GRANDIS_LIVE=1): the FTP client's LIST, CWD and passive mode. */
    @Test fun grandisLive() {
        assumeTrue("set GRANDIS_LIVE=1 to search grandis", System.getenv("GRANDIS_LIVE") == "1")
        val found = WhdPack.grandisFind("xenon")
        assertTrue(found.joinToString("\n"), found.any { it.name == "Xenon_v1.2_0399.lha" && it.size == 218472L })
        val f = found.first { it.name == "Xenon_v1.2_0399.lha" }
        val p = WhdPack.read(WhdPack.grandisGet(f.path), f.name)
        assertEquals("Xenon", p.drawer)
        val digits = WhdPack.grandisFind("1000cc")             // the titles that start with a digit: folder "0"
        assertTrue(digits.joinToString("\n"), digits.isNotEmpty() && digits.all { it.path.contains("/0/") })
    }

    @Test fun sameAsPython() {
        val dir = System.getenv("WHDPACK_SAMPLE")?.let { File(it) }
        assumeTrue("set WHDPACK_SAMPLE to compare with tools/whdpack.py", dir != null && File(dir, "block.json").isFile)
        dir!!
        val name = "Xenon_v1.2_0399.lha"
        val p = WhdPack.read(File(dir, name).readBytes(), name)
        val letter = WhdPack.letterOf("Xenon")
        assertEquals(Json.parseToJsonElement(File(dir, "block.json").readText()), WhdPack.whdBlock(p, letter))
        // the script: the same lines but its first (who made it)
        val py = File(dir, "script.txt").readText(Charsets.ISO_8859_1).lines()
        val kt = WhdPack.script(p, letter, "Xenon").toString(Charsets.ISO_8859_1).lines()
        assertEquals(py.drop(1), kt.drop(1))
        assertArrayEquals(File(dir, "files.crc").readBytes(), WhdPack.crcList(p, letter))
        // the floppy: every file but the launch script reads back the same from both
        val crcTool = File("src/main/assets/amiga/crc").readBytes()
        val adf = WhdPack.disk(p, letter, "Xenon", crcTool, File(dir, "lha_68k").readBytes())
        val pyAdf = File(dir, "install.adf").readBytes()
        for (f in listOf("reports", "crc", "lha", "files.crc")) {
            if (f == "reports") continue                  // its text names the program that made it
            assertArrayEquals(f, Ofs.readFile(pyAdf, f), Ofs.readFile(adf, f))
        }
        assertEquals(py.drop(1), Ofs.readFile(adf, "launch")!!.toString(Charsets.ISO_8859_1).lines().drop(1))
    }
}
