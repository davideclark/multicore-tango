package com.davidclark.retronano

import com.davidclark.retronano.library.CatalogTitle
import com.davidclark.retronano.library.TitleListWriter
import com.davidclark.retronano.play.DrivePlan
import com.davidclark.retronano.play.PlayPlan
import com.davidclark.retronano.play.Slot
import com.davidclark.retronano.play.Steps
import kotlinx.coroutines.runBlocking
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** Floppy drives per title and the disk plan, as web/server.py drives_why() / plan_of() / play(). */
class DrivePlanTest {
    private fun title(disks: Int, extra: Map<String, kotlinx.serialization.json.JsonElement> = emptyMap(), hdd: List<String>? = null,
                      profile: String? = null): CatalogTitle {
        val ds = (1..disks).map { CatalogTitle.Disk("$it", "Games/W/Wb_Disk$it.adf") }
        val rec = JsonObject(mapOf("title" to JsonPrimitive("Wb"), "disks" to JsonArray(ds.map {
            JsonObject(mapOf("label" to JsonPrimitive(it.label), "path" to JsonPrimitive(it.path)))
        })) + extra)
        return CatalogTitle(key = "W/Wb", title = "Wb", section = "games", entry = 3256, disks = ds, hdd = hdd,
            profile = profile, record = rec)
    }
    private val machinesD = MACHINES + ("A500 2DF" to (MACHINES.getValue("A500") + ("D" to 1)))

    @Test fun playOnlyWithSomethingToBoot() {
        assertTrue(title(1).canPlay)                                               // a floppy
        assertTrue(title(0, hdd = listOf("HDF/a.hdf")).canPlay)                    // its own hard disk
        assertFalse(title(0).canPlay)                                              // WHDLoad-only ("disks": [])
        assertTrue(title(0).copy(section = "workbench").canPlay)                   // a Workbench
    }

    @Test fun countRules() {
        assertEquals(3, DrivePlan.count(title(3), MACHINES))                       // one per disk
        assertEquals(4, DrivePlan.count(title(6), MACHINES))                       // up to 4
        assertEquals(1, DrivePlan.count(title(0), MACHINES))
        assertEquals(2, DrivePlan.count(title(0, hdd = listOf("HDF/a.hdf")), MACHINES))   // hard disk: 2
        assertEquals(2, DrivePlan.count(title(3, profile = "A500 2DF"), machinesD))      // the machine's D
        val own = title(3, mapOf("drives" to JsonPrimitive(1)), profile = "A500 2DF")
        assertEquals(1, DrivePlan.count(own, machinesD))                           // its own wins
        assertEquals(2, DrivePlan.count(own, machinesD, useOwn = false))
    }

    @Test fun planDefaultAndSaved() {
        assertEquals(listOf(Slot.Disk(0), Slot.Disk(1), Slot.Disk(2)), DrivePlan.plan(title(3), MACHINES))
        val t = title(6, mapOf("drives" to JsonPrimitive(2), "plan" to JsonArray(listOf(JsonPrimitive(2), JsonPrimitive("Saves")))))
        assertEquals(listOf(Slot.Disk(2), Slot.Mine("Saves")), DrivePlan.plan(t, MACHINES))
        // a saved plan shorter than the drives: the rest default, never a disk twice
        val short = title(3, mapOf("plan" to JsonArray(listOf(JsonPrimitive(1)))))
        assertEquals(listOf(Slot.Disk(1), Slot.Empty, Slot.Disk(2)), DrivePlan.plan(short, MACHINES))
        // a bad entry (no such disk) is the default
        val bad = title(2, mapOf("plan" to JsonArray(listOf(JsonPrimitive(7), JsonPrimitive(-1)))))
        assertEquals(listOf(Slot.Disk(0), Slot.Empty), DrivePlan.plan(bad, MACHINES))
    }

    @Test fun chooseSwaps() {
        val p = listOf(Slot.Disk(0), Slot.Disk(1))
        assertEquals(listOf(Slot.Disk(1), Slot.Disk(0)), DrivePlan.choose(p, 0, Slot.Disk(1)))
        assertEquals(listOf(Slot.Empty, Slot.Disk(1)), DrivePlan.choose(p, 0, Slot.Empty))
        assertEquals(listOf(Slot.Disk(0), Slot.Mine("Saves")), DrivePlan.choose(p, 1, Slot.Mine("Saves")))
    }

    @Test fun recordChanges() {
        val t = title(3)
        val rec = t.record!!
        assertEquals(JsonPrimitive(1), DrivePlan.withDrives(rec, t, MACHINES, 1)["drives"])
        assertNull(DrivePlan.withDrives(rec, t, MACHINES, 3)["drives"])            // its default: taken out
        val p = DrivePlan.withPlan(rec, t, MACHINES, listOf(Slot.Disk(2), Slot.Empty, Slot.Mine("Saves")))["plan"]!!.jsonArray
        assertEquals(listOf("2", "-1", "\"Saves\""), p.map { it.toString() })
        assertNull(DrivePlan.withPlan(rec, t, MACHINES, DrivePlan.plan(t, MACHINES))["plan"])   // the default: out
    }

    @Test fun playMountsThePlan() {
        val t = title(6, mapOf("drives" to JsonPrimitive(2), "plan" to JsonArray(listOf(JsonPrimitive(5), JsonPrimitive(1)))))
        val pt = DrivePlan.playTitle(t, MACHINES)
        val plan = PlayPlan.make(pt, Steps.parseOptions(listOf("T=0 Z=0 C=0 K=0 Y=0 X=1 Q=0 D=3 P=1 I=0")), machinesD)
        assertEquals(listOf("mount 0 Games/W/Wb_Disk6.adf", "mount 1 Games/W/Wb_Disk2.adf", "eject 2", "eject 3"),
            plan.whileHeld.filter { it.startsWith("mount") || it.startsWith("eject") })
        assertTrue("set D 1" in plan.whileHeld)
        assertFalse(plan.whileHeld.any { it.startsWith("set P") })
    }

    @Test fun machineDNotSentAsOption() {
        val pt = DrivePlan.playTitle(title(3, profile = "A500 2DF"), machinesD)
        val plan = PlayPlan.make(pt, Steps.parseOptions(listOf("T=0 Z=0 C=0 K=0 Y=0 X=1 Q=0 D=3 P=1 I=0")), machinesD)
        assertEquals(listOf("set D 1"), plan.whileHeld.filter { it.startsWith("set D") })   // its count, once
    }

    @Test fun myDiskInPlanWritableAndChecked() = runBlocking {
        val t = title(2, mapOf("plan" to JsonArray(listOf(JsonPrimitive(0), JsonPrimitive("Saves")))))
        val pt = DrivePlan.playTitle(t, MACHINES)
        assertTrue(pt.writable)
        // on the card: plays with writing on
        val fake = object : com.davidclark.retronano.play.ShellRunner {
            val inner = FakeShell()
            var lsLines = listOf("Saves.adf", "OK 1")
            override suspend fun run(commands: List<String>, stopWhen: ((com.davidclark.retronano.link.CommandReply) -> Boolean)?) =
                if (commands == listOf("ls Saved")) com.davidclark.retronano.link.BatchResult(link = com.davidclark.retronano.link.LinkKind.WIFI).also {
                    it.replies += com.davidclark.retronano.link.CommandReply("ls Saved", lsLines)
                } else inner.run(commands, stopWhen)
        }
        val r = Steps.play(pt, fake, MACHINES, settleMs = 0)
        assertTrue(r.lines.joinToString("\n"), r.ok)
        assertTrue("set P 0" in fake.inner.log)
        assertTrue("mount 1 Saved/Saves.adf" in fake.inner.log)
        // not on the card: refused before anything changes
        fake.inner.log.clear(); fake.lsLines = listOf("Other.adf", "OK 1")
        val r2 = Steps.play(pt, fake, MACHINES, settleMs = 0)
        assertFalse(r2.ok)
        assertFalse("reset hold" in fake.inner.log)
    }

    @Test fun editDiskNames() {
        val rec = title(3).record!!
        val (d, why) = TitleListWriter.check(TitleListWriter.Details("Wb", "", "", "", "", false, listOf("Extras", " ", "Fonts")))
        assertNull(why)
        val out = TitleListWriter.withDetails(rec, d!!)["disks"]!!.jsonArray.map { it.jsonObject["label"].toString() }
        assertEquals(listOf("\"Extras\"", "\"2\"", "\"Fonts\""), out)
        assertNull(TitleListWriter.check(TitleListWriter.Details("Wb", "", "", "", "", false, listOf("x".repeat(13)))).first)
        assertNull(TitleListWriter.check(TitleListWriter.Details("Wb", "", "", "", "", false, listOf("a/b"))).first)
        // no names given: the labels stay
        val kept = TitleListWriter.withDetails(rec, TitleListWriter.Details("Wb", "", "", "", "", false))
        assertEquals(rec["disks"], kept["disks"])
    }
}
