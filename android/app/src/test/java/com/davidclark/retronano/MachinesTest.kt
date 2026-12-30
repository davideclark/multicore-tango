package com.davidclark.retronano

import com.davidclark.retronano.play.Machines
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.jsonObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertThrows
import org.junit.Test

/** The Machines page's rules, on Amiga-1's real `menu` lines and system.json (2026-12-14). */
class MachinesTest {
    private val menuLines = listOf(
        "T\tSystem\tCPU:\t1\t0=68000|1=68020", "C\tSystem\tChipset:\t1\t0=OCS-A500|1=OCS-A1000|2=ECS|3=AGA",
        "K\tSystem\tKickstart:\t1\t0=1.3|1=3.1|2=3.2", "Y\tSystem\tChipmem:\t1\t0=512kB|1=1MB|2=1.5MB|3=2MB",
        "X\tSystem\tSlowmem:\t1\t0=None|1=512kB|2=1MB|3=1.5MB", "Q\tSystem\tFastmem:\t1\t0=None|1=2MB|2=4MB|3=5.5MB",
        "Z\tSystem\tTurbo:\t0\t0=None|1=Chip|2=Kick|3=Both", "U\tSystem\tTurbo data:\t0\t0=Disabled|1=Enabled",
        "V\tSystem\tVideo:\t0\t0=PAL|1=NTSC", "J\tSystem\tSwap Joyst:\t0\t0=Off|1=On", "D\tStorage\tDrives:\t0\t0=1|1=2|2=3|3=4",
        "I\tStorage\tIDE\t1\t0=Disabled|1=Enabled", "A\tSettings\tVolume:\t0\t0=Mute|1=25%|2=50%|3=75%|4=100%", "end")
    private val sys = Json.parseToJsonElement("""{"system":"Amiga-1","kickstarts":{"0":"1.3","1":"3.1","2":"2.04"},
        "profiles":["A500","A1200"],"machines":{"A500":{"T":0,"C":0,"K":0,"Y":0,"X":1,"Q":0},
        "A1200":{"T":1,"C":3,"K":1,"Y":3,"X":0,"Q":0,"D":1}}}""").jsonObject
    private val menu = Machines.parseMenu(menuLines)!!

    @Test fun menuAndOptions() {
        assertNull(Machines.parseMenu(menuLines.dropLast(1)))          // no "end": old firmware
        assertEquals("Chipset", menu.getValue("C").label)
        val opts = Machines.options(menu, Machines.kickstarts(sys))
        assertEquals("TCKYXQZUVID".toList().map { it.toString() }, opts.map { it.id })
        assertEquals(listOf(0 to "1.3", 1 to "3.1", 2 to "2.04"), opts.first { it.id == "K" }.values)   // the card's own
        assertEquals(-1 to "Auto (one per disk)", opts.first { it.id == "D" }.values[0])
        assertEquals("Floppy drives", opts.first { it.id == "D" }.label)
    }

    private fun defs(s: JsonObject) = Machines.machines(s)

    @Test fun setAddRemove() {
        val s1 = Machines.edit(sys, "set", "A1200", mapOf("Q" to 2, "D" to -1), null, menu, 3)
        assertEquals(2, defs(s1).getValue("A1200")["Q"]); assertNull(defs(s1).getValue("A1200")["D"])
        assertEquals("Amiga-1", (s1["system"] as kotlinx.serialization.json.JsonPrimitive).content)   // the rest kept
        val s2 = Machines.edit(sys, "add", "  A1200   fast ", mapOf("Z" to 3), "A1200", menu, 0)
        assertEquals(listOf("A500", "A1200", "A1200 fast"), Machines.order(s2))
        assertEquals(3, defs(s2).getValue("A1200 fast")["Z"])
        val s3 = Machines.edit(s2, "remove", "A1200 fast", emptyMap(), null, menu, 0)
        assertEquals(listOf("A500", "A1200"), Machines.order(s3))
    }

    /** The exact-68000 core: kept in "cores", never for what needs a 68020, and gone with its machine. */
    @Test fun exactCore() {
        val x = Machines.EXACT_NAME
        val s1 = Machines.edit(sys, "add", x, emptyMap(), "A500", menu, 0, Machines.EXACT)
        assertEquals(mapOf(x to "a500"), Machines.cores(s1))
        assertEquals(defs(s1)["A500"], defs(s1)[x])
        val info = com.davidclark.retronano.library.SystemInfo.parse(s1.toString())
        fun core(m: String, o: Map<String, Int> = emptyMap()) = Machines.coreFor(m, o, info.machines, info.cores, info.kickstarts)
        assertEquals("a500", core(x)); assertEquals("amiga", core("A500")); assertEquals("amiga", core("A1200"))
        assertEquals("a500", core(x, mapOf("K" to 2)))          // 2.04
        assertEquals("amiga", core(x, mapOf("K" to 1)))         // 3.1 is the A1200's
        assertEquals("amiga", core(x, mapOf("T" to 1)))
        assertEquals("amiga", Machines.coreFor("A1200", emptyMap(), info.machines, mapOf("A1200" to "a500"), info.kickstarts))
        val s2 = Machines.edit(s1, "set", x, mapOf("D" to 1), null, menu, 0)
        assertEquals("a500", Machines.cores(s2)[x])             // another setting leaves the core
        assertEquals(setOf(x, "two"), Machines.cores(Machines.edit(s1, "add", "two", emptyMap(), x, menu, 0)).keys)
        assertEquals(emptyMap<String, String>(), Machines.cores(Machines.edit(s1, "set", x, emptyMap(), null, menu, 0, "amiga")))
        assertNull(Machines.edit(s1, "remove", x, emptyMap(), null, menu, 0)["cores"])
        assertThrows(Machines.Refused::class.java) { Machines.edit(sys, "set", "A1200", emptyMap(), null, menu, 0, "a500") }
        assertThrows(Machines.Refused::class.java) { Machines.edit(s1, "set", x, mapOf("K" to 1), null, menu, 0) }
        assertEquals("a500", com.davidclark.retronano.play.Cores.parse(listOf("running: a500", "saved: a500", "3 steps")).running)
    }

    @Test fun refusals() {
        assertThrows(Machines.Refused::class.java) { Machines.edit(sys, "remove", "A500", emptyMap(), null, menu, 2) }   // in use
        assertThrows(Machines.Refused::class.java) { Machines.edit(sys, "add", "A500", emptyMap(), "A1200", menu, 0) }   // exists
        assertThrows(Machines.Refused::class.java) { Machines.edit(sys, "set", "A500", mapOf("K" to 5), null, menu, 0) }   // no slot 5
        assertThrows(Machines.Refused::class.java) { Machines.edit(sys, "set", "A500", mapOf("C" to 9), null, menu, 0) }   // no value 9
        assertThrows(Machines.Refused::class.java) { Machines.edit(sys, "set", "A500", mapOf("A" to 1), null, menu, 0) }   // not a machine key
    }
}
