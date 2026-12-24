package com.davidclark.retronano

import com.davidclark.retronano.library.AcornChanges
import com.davidclark.retronano.library.AcornChanges.Change
import com.davidclark.retronano.library.AcornTitles
import com.davidclark.retronano.library.CatalogTitle
import com.davidclark.retronano.library.TitleList
import com.davidclark.retronano.library.fromRecord
import com.davidclark.retronano.link.ShellReply
import com.davidclark.retronano.link.groupSize
import com.davidclark.retronano.play.AcornPlay
import com.davidclark.retronano.play.AcornSystem
import com.davidclark.retronano.play.Cores
import com.davidclark.retronano.sync.SyncText
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

/** The Acorn side against what the web launcher does (acorn_cases.json is made by its own code). */
class AcornTest {
    private val cases = Json.parseToJsonElement(javaClass.getResource("/acorn_cases.json")!!.readText()).jsonObject
    private val sys = AcornSystem.parse(cases["system"].toString())
    private fun p(s: String) = JsonPrimitive(s)

    @Test fun stuckBoardIsToldInPlainWords() {
        val n = com.davidclark.retronano.play.Cores.parse(listOf("ERROR: no acorn-tango core is running", "2 ms: fpga ok", "32089 ms: c64 did not hand over"))
        assertEquals("The board got stuck while changing machine. Switch its power off and on.", n.error)
    }

    @Test fun typesTheSameKeysAsTheWebLauncher() {
        for (c in cases["typed"]!!.jsonArray.map { it.jsonObject }) {
            val m = sys.machines.getValue(c["machine"]!!.jsonPrimitive.content)
            val line = c["line"]!!.jsonPrimitive.content
            val keys = AcornPlay.keyCommands(line, m)
            assertEquals("${m.id} $line", c["keys"]!!.jsonArray.map { it.jsonPrimitive.content }, keys)
            assertEquals("${m.id} $line", c["grouped"]!!.jsonArray.map { it.jsonPrimitive.content }, AcornPlay.grouped(keys))
        }
    }

    @Test fun startsAFileAsTheWebLauncher() {
        val d = cases["disk"]!!.jsonObject
        val want = cases["lines"]!!.jsonObject.mapValues { it.value.jsonPrimitive.content }
        assertEquals(want, AcornPlay.files(d).associate { it.name to AcornPlay.fileLine(d, it) })
    }

    @Test fun orderOfAPlay() {
        val s = AcornPlay.Start(listOf("A"), shift = true)
        val c = AcornPlay.commands(sys, sys.machines.getValue("beeb"), s, mapOf("1" to mapOf("cross" to "28")), copro = true, fresh = true)
        assertEquals("padmap clear", c.first())
        assertEquals("set C 0", c[1])
        assertTrue(c.indexOf("reset") > 1)                       // the co-processor goes with a full reset only
        assertEquals("padmap set 2 cross 28", c.last())
        assertEquals("key release", c[c.size - 2])               // no key left down
        for (x in listOf("beeb", "master")) AcornPlay.JOYSTICK_TEST.lines.forEach { AcornPlay.keyCommands(it, sys.machines.getValue(x)) }      // a key for every sign
        val fresh = AcornPlay.commands(sys, sys.machines.getValue("beeb"), s, emptyMap(), copro = false, fresh = true)
        assertFalse("reset" in fresh)                            // a core just loaded has its ROMs afresh
        val atom = AcornPlay.commands(sys, sys.machines.getValue("atom"), AcornPlay.Start(listOf("A", "B"), false), emptyMap(), false, false)
        assertFalse("reset" in atom); assertFalse("key e0 down" in atom)
    }

    @Test fun groupedReplies() {
        assertEquals(3, groupSize("a\rb\rc"))
        val text = "key 04 tap\nOK\n> key 05 tap\nOK\n> "
        assertNull(ShellReply.beforePrompt(text, 3))
        assertTrue(AcornPlay.ok("key 04 tap\rkey 05 tap", ShellReply.lines(ShellReply.beforePrompt(text, 2)!!, "key 04 tap")))
        assertFalse(AcornPlay.ok("key 04 tap\rkey 05 tap", listOf("OK")))
        assertFalse(AcornPlay.ok("a\rb", listOf("OK", "> ERROR: no", "OK")))
        assertEquals("", ShellReply.beforePrompt("> "))
    }

    @Test fun whenTheCardMayBeWritten() {
        assertNull(Cores.writeBlock(Cores.parse(listOf("running: amiga", "saved: amiga"))))
        assertNull(Cores.writeBlock(Cores.parse(listOf("running: beeb", "card shared while it runs"))))
        assertEquals("acorn", Cores.writeBlock(Cores.parse(listOf("running: beeb"))))
        assertEquals("atom", Cores.writeBlock(Cores.parse(listOf("running: atom", "card shared while it runs (reading only)"))))
        assertTrue(Cores.parse(listOf("ERROR: unknown command (try 'help')")).onlyAmiga)
        assertTrue(Cores.writeBlock(Cores.parse(emptyList())) != null)
    }

    @Test fun changesOfTwoLaunchers() {
        val a = AcornChanges.add(emptyList(), "beeb/1", "notes", p("new"), p("old"))
        assertEquals(listOf(Change("beeb/1", "notes", p("new"), p("old"))), a)
        assertEquals(p("old"), AcornChanges.add(a, "beeb/1", "notes", p("newer"), p("new")).single().base)
        assertTrue(AcornChanges.add(a, "beeb/1", "notes", p("old"), p("old")).isEmpty())
        assertTrue(AcornChanges.mayPut(a[0], p("old"))); assertTrue(AcornChanges.mayPut(a[0], p("new")))
        assertFalse(AcornChanges.mayPut(a[0], p("theirs")))
        val rec = JsonObject(mapOf("title" to p("T"), "unknown" to p("kept"), "notes" to p("x")))
        assertEquals(setOf("title", "unknown"), AcornChanges.withField(rec, "notes", p("")).keys)
    }

    @Test fun timeLeft() {
        assertNull(SyncText.left(1000, 5, 10)); assertNull(SyncText.left(9000, 0, 10))
        assertEquals(20_000L, SyncText.left(10_000, 5, 10))
    }

    /** The real list, where this PC has it: every title is read and can be started. */
    @Test fun realList() {
        val root = File("../../launcher/data/acorn/card/Launcher/acorn")
        org.junit.Assume.assumeTrue(File(root, "version.txt").isFile)
        var n = 0
        val v = TitleList.Versions.parse(File(root, "version.txt").readText())
        assertEquals(91, v.keys.size)
        for (key in v.keys.keys) for (l in TitleList.parseLetterFile(File(root, "$key.txt").readText())) {
            val t = AcornTitles.forPages(CatalogTitle.fromRecord(key.substringBefore('/'), key.substringAfter('/'), l.entry, l.rev, l.record()))!!
            val m = sys.machines.getValue(AcornPlay.machineOf(t.record!!))
            for (line in AcornPlay.startOf(t.record!!, m.id).lines) AcornPlay.keyCommands(line, m)
            if (t.section == "disks") for (f in AcornPlay.files(t.record!!)) AcornPlay.fileLine(t.record!!, f)
            n++
        }
        assertEquals(3555, n)
    }
}
