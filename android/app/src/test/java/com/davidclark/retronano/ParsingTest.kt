package com.davidclark.retronano

import com.davidclark.retronano.library.CatalogIndex
import com.davidclark.retronano.library.CatalogTitle
import com.davidclark.retronano.library.PicturePack
import com.davidclark.retronano.link.HostResolver
import com.davidclark.retronano.link.PicoBle
import com.davidclark.retronano.link.ShellReply
import com.davidclark.retronano.model.SystemStore
import com.davidclark.retronano.play.PlayPlan
import com.davidclark.retronano.play.Steps
import com.davidclark.retronano.sync.isSafePath
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Test
import java.io.File

class ShellReplyTest {
    private fun data(s: String) = s.toByteArray(Charsets.ISO_8859_1)

    @Test fun promptAtStartOfLine() {
        assertEquals("", ShellReply.beforePrompt("> "))
        assertEquals("abc", ShellReply.beforePrompt("abc\n> "))
        assertNull(ShellReply.beforePrompt("abc\n>"))
        assertNull(ShellReply.beforePrompt("a > b"))
        assertNull(ShellReply.beforePrompt(""))
    }

    @Test fun debugLinesAfterPrompt() {
        val before = ShellReply.beforePrompt(data("mount 0 x.adf\r\nok\r\n> [sdc] mounting x.adf\r\n"))
        assertEquals("mount 0 x.adf\nok", before)
        assertEquals(listOf("ok"), ShellReply.lines(before!!, "mount 0 x.adf"))
    }

    /** Captured from Amiga-1 over telnet, 2026-12-01: a coloured debug line inside the echo of `name`. */
    @Test fun debugLineInsideEcho() {
        val raw = data("n\u001B[0;36mUSB: JOY0: D 00 X 7d Y 80 EB 00\u001B[0m\r\name\r\nname: Amiga-1\r\nhost: amiga-1\r\n> ")
        assertEquals(listOf("name: Amiga-1", "host: amiga-1"), ShellReply.lines(ShellReply.beforePrompt(raw)!!, "name"))
    }

    @Test fun debugLineBetweenReplyLines() {
        val raw = data("version\r\nfirmware: x\r\n\u001B[0;36mUSB: JOY0: D 00\u001B[0m\r\ncore: NanoMig\r\n> ")
        assertEquals(listOf("firmware: x", "core: NanoMig"), ShellReply.lines(ShellReply.beforePrompt(raw)!!, "version"))
    }

    @Test fun telnetNegotiationStripped() {
        val raw = byteArrayOf(255.toByte(), 251.toByte(), 1, 255.toByte(), 251.toByte(), 3) + data("FPGA Companion\r\n> ")
        assertEquals("FPGA Companion", ShellReply.beforePrompt(raw))
    }

    @Test fun echoRules() {
        assertEquals(listOf("name: Amiga-1", "host: amiga-1"), ShellReply.lines("name\nname: Amiga-1\nhost: amiga-1", "name"))
        // without an echo, a reply starting with the command is kept: only a whole word is an echo
        assertEquals(listOf("name: Amiga-1", "host: amiga-1"), ShellReply.lines("name: Amiga-1\nhost: amiga-1", "name"))
        assertEquals(listOf("firmware: x"), ShellReply.lines("version firmware: x", "version"))
        assertEquals(listOf("ERROR: unknown command"), ShellReply.lines("ERROR: unknown command", "name"))
    }

    @Test fun latin1() {
        assertEquals("café", ShellReply.beforePrompt(byteArrayOf(0x63, 0x61, 0x66, 0xE9.toByte(), 0x0D, 0x0A, 0x3E, 0x20)))
    }

    @Test fun namedFlag() {
        fun b(vararg x: Int) = ByteArray(x.size) { x[it].toByte() }
        assertEquals(true, PicoBle.namedFlag(b(0xFF, 0xFF, 0x54, 0x01)))
        assertEquals(false, PicoBle.namedFlag(b(0xFF, 0xFF, 0x54, 0x00)))
        assertNull(PicoBle.namedFlag(b(0x4C, 0x00, 0x54, 0x01)))
        assertNull(PicoBle.namedFlag(b(0xFF, 0xFF)))
        assertNull(PicoBle.namedFlag(null))
    }

    @Test fun wifiStatus() {
        assertEquals("davesoffice" to "192.168.1.126", SystemStore.parseWifiStatus(listOf("connected: davesoffice  192.168.1.126  -45 dBm")))
        assertEquals("My Home Net" to "10.0.0.7", SystemStore.parseWifiStatus(listOf("connected: My Home Net 10.0.0.7 -60 dBm")))
        assertNull(SystemStore.parseWifiStatus(listOf("not connected, trying davesoffice")))
    }

    /** An mDNS answer for amiga-1.local -> 192.168.1.126 (name compressed in the answer). */
    @Test fun mdnsAnswer() {
        val q = byteArrayOf(0, 0, 0x84.toByte(), 0, 0, 1, 0, 1, 0, 0, 0, 0) +
            byteArrayOf(7) + "amiga-1".toByteArray() + byteArrayOf(5) + "local".toByteArray() + byteArrayOf(0, 0, 1, 0, 1) +
            byteArrayOf(0xC0.toByte(), 12, 0, 1, 0x80.toByte(), 1, 0, 0, 0, 120, 0, 4, 192.toByte(), 168.toByte(), 1, 126)
        assertEquals("192.168.1.126", HostResolver.parseA(q, "amiga-1.local")?.hostAddress)
        assertNull(HostResolver.parseA(q, "other.local"))
    }
}

class CatalogTest {
    @Test fun gameDecodesAndPlays() {
        val json = """{"titles":[{"key":"0/1 Across 2 Down","title":"1 Across 2 Down","entry":0,"section":"games","folder":"0","lang":"en","aga":false,"disks":[{"label":"1","path":"Games/0/1 Across 2 Down_Disk1.adf"},{"label":"2","path":"Games/0/1 Across 2 Down_Disk2.adf"}],"profile":"A500","year":1991}]}"""
        val t = CatalogTitle.parseFile(json)[0]
        assertEquals("games/0/1 Across 2 Down", t.id)
        assertEquals("1991", t.year)
        val p = t.playTitle()
        assertEquals(listOf("Games/0/1 Across 2 Down_Disk1.adf", "Games/0/1 Across 2 Down_Disk2.adf"), p.disks)
        assertEquals(0, p.entry)
        assertEquals("A500", p.profileName(null))
    }

    @Test fun workbenchHddAsOneOrMany() {
        val json = """{"titles":[{"key":"WB","title":"Workbench 3.1 HD","section":"workbench","entry":7,"profile":"A1200","kickstart":"3.1","system":true,"hdd":"HDD/system.hdf"},{"key":"Net","title":"Workbench 3.1 Networking","section":"workbench","entry":8,"profile":"A1200","system":true,"hdd":["HDD/system.hdf","HDD/games.hdf"]}]}"""
        val ts = CatalogTitle.parseFile(json)
        assertEquals(listOf("HDD/system.hdf"), ts[0].hdd)
        assertEquals(listOf("HDD/system.hdf", "HDD/games.hdf"), ts[1].hdd)
        assertTrue(ts[0].isWorkbench)
        assertEquals("A1200 · Kickstart 3.1", ts[0].subtitle)
        val plan = PlayPlan.make(ts[1].playTitle(), Steps.parseOptions(listOf(FakeShell.OPTS)), MACHINES)
        assertTrue("mount 4 HDD/system.hdf" in plan.whileHeld && "mount 5 HDD/games.hdf" in plan.whileHeld)
    }

    @Test fun whdCommandMadeLikeWhdlaunch() {
        val json = """{"titles":[{"key":"k","title":"T","section":"games","whd":{"title":"T","dir":"Games/Some Game","launch":[{"label":"x","slave":"Game.slave","args":["PRELOAD","a b","q\"x"]}]}}]}"""
        val w = CatalogTitle.parseFile(json)[0].whd!!
        assertEquals("""whd "DH1:Games/Some Game" "Game.slave" PRELOAD "a b" "q\"x"""", w.command(w.launch!![0]))
    }
}

class PackTest {
    @Test fun readIndex() {
        val files = listOf("media/games/1/cover.jpg" to "AAAA".toByteArray(), "media/games/2/shot.jpg" to "BBBBBB".toByteArray())
        var offset = 0
        val head = files.joinToString(",", "{\"files\":{", "}}") { (n, d) -> "\"$n\":[$offset,${d.size}]".also { offset += d.size } }
            .toByteArray()
        val out = java.io.ByteArrayOutputStream()
        out.write("RNPACK1\n".toByteArray())
        out.write(byteArrayOf((head.size ushr 24).toByte(), (head.size ushr 16).toByte(), (head.size ushr 8).toByte(), head.size.toByte()))
        out.write(head)
        files.forEach { out.write(it.second) }
        val f = File.createTempFile("pack", ".pack").apply { writeBytes(out.toByteArray()); deleteOnExit() }
        val idx = PicturePack.readIndex(f)
        val b = idx.files.getValue("media/games/2/shot.jpg")
        assertArrayEquals("BBBBBB".toByteArray(), PicturePack.read(f, idx.dataStart + b.offset, b.size))
    }

    @Test(expected = PicturePack.PackError::class) fun notAPack() {
        val f = File.createTempFile("notpack", ".pack").apply { writeText("hello, world"); deleteOnExit() }
        PicturePack.readIndex(f)
    }

    @Test fun unsafePaths() {
        assertTrue(isSafePath("media/games/1534/cover.jpg"))
        for (p in listOf("", "/etc/x", "../x", "a/../b", "a//b", "a\\b", "./a")) assertFalse(p, isSafePath(p))
    }

}
