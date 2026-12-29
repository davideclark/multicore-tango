package com.davidclark.retronano

import com.davidclark.retronano.library.CatalogIndex
import com.davidclark.retronano.library.CatalogTitle
import com.davidclark.retronano.link.BatchResult
import com.davidclark.retronano.link.CommandReply
import com.davidclark.retronano.link.LinkError
import com.davidclark.retronano.link.LinkKind
import com.davidclark.retronano.link.pauseMillis
import com.davidclark.retronano.play.PadMap
import com.davidclark.retronano.play.PlayPlan
import com.davidclark.retronano.play.PlayTitle
import com.davidclark.retronano.play.ShellRunner
import com.davidclark.retronano.play.Steps
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** The machines as the title list's system.json defines them (Amiga-1, 2026-12-08). */
val MACHINES = mapOf(
    "A500" to mapOf("T" to 0, "Z" to 0, "C" to 0, "K" to 0, "Y" to 0, "X" to 1, "Q" to 0),
    "A500 1MB" to mapOf("T" to 0, "Z" to 0, "C" to 2, "K" to 0, "Y" to 1, "X" to 0, "Q" to 0),
    "A500+" to mapOf("T" to 0, "Z" to 0, "C" to 2, "K" to 2, "Y" to 1, "X" to 0, "Q" to 0),
    "A1200" to mapOf("T" to 1, "Z" to 0, "C" to 3, "K" to 1, "Y" to 3, "X" to 0, "Q" to 0),
    "A1200 4MB" to mapOf("T" to 1, "Z" to 0, "C" to 3, "K" to 1, "Y" to 3, "X" to 0, "Q" to 2),
)

/** A fake Pico shell, as the iPhone app's tests and `tools/check_play_order.py`. */
class FakeShell : ShellRunner {
    companion object { const val OPTS = "T=0 Z=0 C=0 K=0 Y=0 X=1 Q=0 D=1 P=1 I=0 N=0 A=2" }

    /** Every command that reached the "Pico", in order (the `set` read included). */
    val log = mutableListOf<String>()
    /** Each batch as asked for (one session each), pauses included. */
    val batches = mutableListOf<List<String>>()
    var failOn: String? = null
    /** The connection dies right after this command arrives (it reached the Pico; no reply). */
    var dropAfter: String? = null
    var oldFirmware = false
    var stick = true
    var connectFailures = 0

    override suspend fun run(commands: List<String>, stopWhen: ((CommandReply) -> Boolean)?): BatchResult {
        batches += commands
        val r = BatchResult(link = LinkKind.BLUETOOTH)
        if (connectFailures > 0) { connectFailures--; r.failure = LinkError.ConnectFailed("simulated"); return r }
        for (cmd in commands) {
            if (pauseMillis(cmd) != null) continue
            log += cmd
            r.sentAny = true
            dropAfter?.let { d -> if (cmd.startsWith(d)) { dropAfter = null; r.failure = LinkError.Disconnected("simulated drop"); return r } }
            val lines = when {
                failOn?.let { cmd.startsWith(it) } == true -> listOf("ERROR: simulated failure")
                cmd.startsWith("padmap") && oldFirmware -> listOf("ERROR: unknown command (try 'help')")
                cmd == "set" -> listOf(OPTS)
                cmd.startsWith("padmap load") -> listOf("OK 4 mapped")
                cmd == "padmap help" -> listOf("usage: padmap show|set|clear|load|save ...",
                    if (stick) "inputs: up down left right lup ldown lleft lright cross circle" else "inputs: up down left right cross circle")
                cmd.startsWith("padmap show") -> listOf("padmap: games/1583 (live)", "2.cross=51")
                else -> listOf("OK")
            }
            val reply = CommandReply(cmd, lines)
            r.replies += reply
            if (stopWhen?.invoke(reply) == true) break
        }
        return r
    }

    val changes get() = log.filter { it != "set" }
}

class PlayOrderTest {
    private val game = PlayTitle(title = "Pinball Dreams", section = "games", entry = 1583,
        disks = listOf("Games/P/Pinball Dreams_Disk1.adf", "Games/P/Pinball Dreams_Disk2.adf"))
    private val hddTitle = PlayTitle(title = "Workbench 3.1 Networking", section = "workbench", entry = 3, profile = "A1200",
        hdd = listOf("HDF/wb31.hdf", "HDF/net.hdf"))

    private fun lastChange(log: List<String>) = log.indexOfLast { it.startsWith("mount") || it.startsWith("eject") || it.startsWith("set ") }

    // 1: a floppy game with a pad mapping
    @Test fun floppyGame() = runBlocking {
        val fake = FakeShell()
        val r = Steps.play(game, fake, MACHINES, settleMs = 0)
        val log = fake.changes
        assertEquals("reset hold", log.first())
        assertTrue("mount 0 Games/P/Pinball Dreams_Disk1.adf" in log)
        val pm = log.indexOf("padmap load games/1583")
        assertTrue(pm > lastChange(log))
        assertTrue(pm < log.indexOf("reset release"))
        assertEquals("reset release", log.last())
        assertTrue(r.lines.joinToString("\n"), r.ok)
        assertEquals("A500", r.profile)
    }

    // 2: the same on a Pico without padmap (older firmware)
    @Test fun olderPico() = runBlocking {
        val fake = FakeShell().apply { oldFirmware = true }
        val r = Steps.play(game, fake, MACHINES, settleMs = 0)
        assertTrue(r.ok)
        assertEquals("reset release", fake.changes.last())
        assertEquals(1, fake.changes.count { it == "padmap load games/1583" })
        assertTrue("(this Pico has no pad mappings)" in r.lines)
    }

    // 3: a failed padmap load does not stop the game either
    @Test fun padmapError() = runBlocking {
        val fake = FakeShell().apply { failOn = "padmap" }
        val r = Steps.play(game, fake, MACHINES, settleMs = 0)
        assertTrue(r.ok)
        assertEquals("reset release", fake.changes.last())
    }

    // 3b: the title is saved on the Pico's card last, still held (a power-on starts it again); a failed save does
    // not stop the game; one-off jobs (Update slave) are not saved
    @Test fun savedBeforeRelease() = runBlocking {
        val fake = FakeShell()
        val r = Steps.play(game, fake, MACHINES, settleMs = 0)
        val log = fake.changes
        assertEquals(log.indexOf("reset release") - 1, log.indexOf("save quiet"))
        assertTrue(r.ok)
        val f2 = FakeShell().apply { failOn = "save" }
        val r2 = Steps.play(game, f2, MACHINES, settleMs = 0)
        assertTrue(r2.ok)
        assertEquals("reset release", f2.changes.last())
        assertTrue("(settings not saved)" in r2.lines)
        val f3 = FakeShell()
        Steps.play(game.copy(save = false), f3, MACHINES, settleMs = 0)
        assertTrue("save quiet" !in f3.changes)
    }

    // 4: hard-disk entry, Kickstart change
    @Test fun hardDiskEntry() = runBlocking {
        val fake = FakeShell()
        val r = Steps.play(hddTitle, fake, MACHINES, settleMs = 1)
        val log = fake.changes
        assertEquals("reset hold", log.first())
        assertTrue(log.indexOf("mount 4 HDF/wb31.hdf") in 0 until log.indexOf("mount 5 HDF/net.hdf"))
        assertTrue(log.indexOf("reset release") > log.indexOfLast { it.startsWith("mount") })
        assertTrue(log.indexOf("padmap load workbench/3") < log.indexOf("reset release"))
        assertTrue("floppies empty so the hard disk boots", "eject 0" in log && "eject 1" in log)
        assertTrue("set K 1" in log)
        assertEquals("second reset after the Kickstart change", "reset", log.last())
        assertTrue(r.ok)
    }

    @Test fun planPausesBetweenHardDisks() {
        val plan = PlayPlan.make(hddTitle, Steps.parseOptions(listOf(FakeShell.OPTS)), MACHINES)
        val m4 = plan.whileHeld.indexOf("mount 4 HDF/wb31.hdf")
        assertEquals("pause 500", plan.whileHeld[m4 + 1])
        assertEquals("mount 5 HDF/net.hdf", plan.whileHeld[m4 + 2])
        assertTrue(plan.kickstartChanged)
    }

    // 5: a mount fails halfway: released, nothing after it, no padmap
    @Test fun failureHalfway() = runBlocking {
        val fake = FakeShell().apply { failOn = "mount 4" }
        val r = Steps.play(hddTitle, fake, MACHINES, settleMs = 0)
        val log = fake.changes
        assertFalse(r.ok)
        assertEquals("reset release", log.last())
        assertFalse(log.any { it.startsWith("mount 5") || it.startsWith("padmap") })
        assertFalse("no second reset after a failure", "reset" in log)
    }

    // 6: the connection dies right after 'reset hold' arrived
    @Test fun droppedAfterHold() = runBlocking {
        val fake = FakeShell().apply { dropAfter = "reset hold" }
        val r = Steps.play(game, fake, MACHINES, settleMs = 0)
        val log = fake.changes
        assertFalse(r.ok)
        assertEquals("a release still follows on a fresh connection", "reset release", log.last())
        assertEquals("reset hold not resent", 1, log.count { it == "reset hold" })
    }

    // 7: the 'set' read cannot connect: nothing is changed, so no hold and no release
    @Test fun noConnectionChangesNothing() = runBlocking {
        val fake = FakeShell().apply { connectFailures = 1 }
        val r = Steps.play(game, fake, MACHINES, settleMs = 0)
        assertFalse(r.ok)
        assertTrue(fake.log.isEmpty())
    }

    // IDE goes off for a title without hard disks (left on, the hard disks take chip RAM: Pinball Illusions,
    // Banshee "out of memory"); a hard-disk title keeps its own I
    @Test fun ideOffForFloppyTitles() {
        val ideOn = Steps.parseOptions(listOf(FakeShell.OPTS.replace("I=0", "I=1")))
        assertTrue(PlayPlan.make(game, ideOn, MACHINES).whileHeld.contains("set I 0"))
        assertFalse(PlayPlan.make(hddTitle, ideOn, MACHINES).whileHeld.any { it.startsWith("set I") })
    }

    // 8: the machine already matches: no set commands
    @Test fun noChangesWhenMachineMatches() {
        val plan = PlayPlan.make(game, Steps.parseOptions(listOf(FakeShell.OPTS)), MACHINES)
        assertFalse(plan.whileHeld.toString(), plan.whileHeld.any { it.startsWith("set ") })
        assertFalse(plan.kickstartChanged)
    }

    @Test fun unsupportedRefused() = runBlocking {
        val fake = FakeShell()
        val r = Steps.play(game.copy(unsupported = "needs a 68030"), fake, MACHINES)
        assertFalse(r.ok)
        assertTrue(fake.log.isEmpty())
    }

    @Test fun myDiskNameRules() = runBlocking {
        val fake = FakeShell()
        assertFalse(Steps.myDisk(new = true, eject = false, drive = 1, name = "a/b", shell = fake).ok)
        assertTrue(fake.log.isEmpty())
        assertTrue(Steps.myDisk(new = true, eject = false, drive = 1, name = "  My   Saves ", shell = fake).ok)
        assertEquals(listOf("newdisk My Saves", "set P 0", "mount 1 Saved/My Saves.adf"), fake.log)
    }

    @Test fun insertProtectsFirst() = runBlocking {
        val fake = FakeShell()
        assertTrue(Steps.insert(game, disk = 1, drive = 0, protect = true, shell = fake).ok)
        assertEquals(listOf("set P 1", "mount 0 Games/P/Pinball Dreams_Disk2.adf"), fake.log)
    }

    /** Play WHDLoad as the screens: hold, eject 0, whd, then the WHDLoad machine's disks, pad mapping, release. */
    @Test fun playWhdLoadOrder() = runBlocking {
        val json = """{"titles":[{"key":"M/Menace","title":"Menace","section":"games","entry":1201,"disks":[{"label":"1","path":"Games/M/Menace.adf"}],"profile":"A500","whd":{"title":"Menace","dir":"Games/Menace","launch":[{"label":"Menace","slave":"Menace.slave","command":"whd \"DH1:Games/Menace\" \"Menace.slave\""}]}}]}"""
        val t = CatalogTitle.parseFile(json)[0]
        val m = CatalogIndex.WhdMachine("Workbench 3.1 HD", "A1200", mapOf("I" to 1, "Q" to 2, "N" to 1),
            listOf("HDD/system.hdf", "HDD/games.hdf"), "Launcher/whdlaunch.adf")
        val p = t.whdPlayTitle(t.whd!!.launch!![0], m)!!
        val fake = FakeShell()
        val r = Steps.play(p, fake, MACHINES, settleMs = 0)
        val log = fake.changes
        assertTrue(r.lines.joinToString("\n"), r.ok)
        assertEquals(listOf("reset hold", "eject 0", "whd \"DH1:Games/Menace\" \"Menace.slave\""), log.take(3))
        assertTrue(log.indexOf("eject 0") < log.indexOf("mount 0 Launcher/whdlaunch.adf"))
        assertTrue("mount 4 HDD/system.hdf" in log && "mount 5 HDD/games.hdf" in log)
        assertTrue("set I 1" in log && "set N 1" in log && "set Q 2" in log)
        assertTrue(log.indexOf("padmap load games/1201") < log.indexOf("reset release"))
    }

    /** Update slave as the screens: the WHDLoad machine with the update floppy in DF0, no whd command, the pad mapping. */
    @Test fun slaveUpdateOrder() = runBlocking {
        val json = """{"titles":[{"key":"Z/Zyconix","title":"Zyconix","section":"games","entry":2515,"whd":{"title":"Zyconix","dir":"Z/Zyconix","launch":[{"label":"Zyconix","slave":"Zyconix.Slave"}],"update":{"adf":"Launcher/whdupdate/games-2515.adf","text":"Zyconix.Slave: Version 1.0 -> Version 1.2"}}}]}"""
        val t = CatalogTitle.parseFile(json)[0]
        assertEquals("Launcher/whdupdate/games-2515.adf", t.whd!!.update!!.adf)
        val m = CatalogIndex.WhdMachine("Workbench 3.1 HD", "A1200", mapOf("Q" to 2),
            listOf("HDD/system.hdf", "HDD/games.hdf"), "Launcher/whdlaunch.adf")
        val fake = FakeShell()
        val r = Steps.play(t.whdUpdatePlayTitle(m)!!, fake, MACHINES, settleMs = 0)
        val log = fake.changes
        assertTrue(r.lines.joinToString("\n"), r.ok)
        assertEquals("reset hold", log.first())
        assertFalse(log.any { it.startsWith("whd ") })
        assertTrue("mount 0 Launcher/whdupdate/games-2515.adf" in log)
        // the update floppy goes in writable, so the Amiga can write "done" on it (UpdateFloppy)
        assertTrue("set P 0" in log && "set P 1" !in log)
        assertTrue(log.indexOf("set P 0") < log.indexOf("reset release"))
        assertTrue("mount 4 HDD/system.hdf" in log && "mount 5 HDD/games.hdf" in log)
        assertTrue(log.indexOf("padmap load games/2515") < log.indexOf("reset release"))
        // no update offered: no button
        assertNull(CatalogTitle.parseFile(json.replace(Regex(""","update":\{[^}]*\}"""), ""))[0].whdUpdatePlayTitle(m))
    }

    /** A demo names its own disk and memory: demos.hdf goes in, not the games disk, for Play and for Update slave. */
    @Test fun whdDemoStartsFromItsOwnDisk() = runBlocking {
        val json = """{"titles":[{"key":"J/Jesus on E's","title":"Jesus on E's","section":"demos","entry":1052,"whd":{"title":"JesusOnEs","site":"LSD_JesusOnEs","dir":"J/JesusOnEs","hdd":["HDD/system.hdf","HDD/demos.hdf"],"options":{"Q":3},"launch":[{"label":"JesusOnEs","slave":"JesusOnEs.slave","args":["PRELOAD"]}],"update":{"adf":"Launcher/whdupdate/demos-1052.adf","text":"x"}}}]}"""
        val t = CatalogTitle.parseFile(json)[0]
        val m = CatalogIndex.WhdMachine("Workbench 3.1 HD", "A1200", mapOf("I" to 1, "Q" to 2),
            listOf("HDD/system.hdf", "HDD/games.hdf"), "Launcher/whdlaunch.adf")
        for (p in listOf(t.whdPlayTitle(t.whd!!.launch!![0], m)!!, t.whdUpdatePlayTitle(m)!!)) {
            val fake = FakeShell()
            val r = Steps.play(p, fake, MACHINES, settleMs = 0)
            assertTrue(r.lines.joinToString("\n"), r.ok)
            assertTrue("mount 5 HDD/demos.hdf" in fake.changes && fake.changes.none { "games.hdf" in it })
            assertTrue("set Q 3" in fake.changes && "set I 1" in fake.changes && "set Q 2" !in fake.changes)
        }
    }

    /** A Pico without the whd command: stopped there, nothing mounted, released. */
    @Test fun playWhdLoadOnOlderPico() = runBlocking {
        val p = PlayTitle(title = "X (WHDLoad)", section = "games", entry = 5, profile = "A1200",
            disks = listOf("Launcher/whdlaunch.adf"), hdd = listOf("HDD/system.hdf"),
            prep = listOf("eject 0", "whd \"DH1:X\" \"X.slave\""))
        val fake = FakeShell().apply { failOn = "whd" }
        val r = Steps.play(p, fake, MACHINES, settleMs = 0)
        assertFalse(r.ok)
        assertFalse(fake.changes.any { it.startsWith("mount") })
        assertEquals("reset release", fake.changes.last())
    }

    /** After a Kickstart change the release and the second reset go in the SAME session as the held steps. */
    @Test fun secondResetInSameSessionAsRelease() = runBlocking {
        val fake = FakeShell()
        val r = Steps.play(hddTitle, fake, MACHINES, settleMs = 1500)
        assertTrue(r.ok)
        val main = fake.batches.first { "reset hold" in it }
        val rel = main.indexOf("reset release")
        assertEquals(listOf("reset release", "pause 1500", "reset"), main.drop(rel))
        assertEquals("the set read, then one session for everything else", 2, fake.batches.size)
        assertTrue("(second reset after 1500 ms: Kickstart changed)" in r.lines)
    }

    @Test fun noSecondResetWithoutKickstartChange() = runBlocking {
        val fake = FakeShell()
        Steps.play(game, fake, MACHINES, settleMs = 1500)
        val main = fake.batches.first { "reset hold" in it }
        assertEquals("reset release", main.last())
        assertFalse(main.any { it.startsWith("pause") })
    }
}

class PadMapTest {
    @Test fun parseShow() {
        val s = PadMap.parse(listOf("padmap: games/1583 (live)", "2.cross=51", "2.triangle=up", "1.share=43", "3.cross=51",
            "2.bogus=51", "2.lup=52"))
        assertTrue(s.supported)
        assertTrue(s.live)
        assertEquals(mapOf("cross" to "51", "triangle" to "up", "lup" to "52"), s.map["2"])
        assertEquals(mapOf("share" to "43"), s.map["1"])
        assertEquals(4, s.count)
    }

    @Test fun olderFirmware() {
        assertFalse(PadMap.parse(listOf("ERROR: unknown command (try 'help')")).supported)
        assertFalse(PadMap.parse(listOf("usage: padmap set|clear|load|save ...")).supported)
    }

    @Test fun targetsAndKeys() {
        assertEquals("Joy ↑", PadMap.targetName("up"))
        assertEquals("key F10", PadMap.targetName("43"))
        assertEquals("key Help", PadMap.targetName("4d"))
        assertEquals("key Pad 0", PadMap.targetName("62"))
        assertEquals("key Pad 9", PadMap.targetName("61"))
        assertEquals("key A", PadMap.targetName("04"))
        assertTrue(PadMap.isValidTarget("e3"))
        assertFalse(PadMap.isValidTarget("E3"))
        assertFalse(PadMap.isValidTarget("zz"))
        assertFalse(PadMap.isValidTarget("fire3"))
    }

    @Test fun setAndClearCommands() = runBlocking {
        val fake = FakeShell()
        assertNull(PadMap.set("games/1583", "2", "triangle", "up", fake))
        assertNull(PadMap.set("games/1583", "1", "share", null, fake))
        assertNull(PadMap.set("games/1583", "2", "lleft", "50", fake))
        assertNull(PadMap.clearAll("games/1583", fake))
        assertNotNull("port 3 is refused before anything is sent", PadMap.set("games/1583", "3", "cross", "51", fake))
        assertEquals(listOf("padmap set games/1583 2 triangle up", "padmap clear games/1583 1 share",
            "padmap set games/1583 2 lleft 50", "padmap clear games/1583"), fake.log)
    }

    /** The stick inputs show only when the Pico's usage lists them (ble2b38 and later), as the web and the 10". */
    @Test fun stickFromUsage() = runBlocking {
        assertTrue(PadMap.show("games/1583", FakeShell()).stick)
        assertFalse(PadMap.show("games/1583", FakeShell().apply { stick = false }).stick)
        assertEquals(15, PadMap.shownInputs(false).size)
        assertEquals(19, PadMap.shownInputs(true).size)
        assertEquals("D-pad up", PadMap.label(PadMap.inputs[0], true))
        assertEquals("Up", PadMap.label(PadMap.inputs[0], false))
        assertFalse(PadMap.hasStick(listOf("inputs: up down cross", "lupine")))
    }
}
