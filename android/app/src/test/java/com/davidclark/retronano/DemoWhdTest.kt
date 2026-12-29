package com.davidclark.retronano

import com.davidclark.retronano.library.CatalogTitle
import com.davidclark.retronano.library.DemoWhd
import com.davidclark.retronano.library.fromRecord
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.jsonObject
import org.junit.Assert.*
import org.junit.Test
import java.io.File

class DemoWhdTest {
    private val known = DemoWhd.parse(File("src/main/assets/amiga/demo_whd.json").readText())
    private fun title(section: String, json: String) = CatalogTitle.fromRecord(section, "J", 1052, 1, Json.parseToJsonElement(json).jsonObject)
    private val jesus = title("demos", """{"title":"Jesus on E's","folder":"J","key":"Demos/J/Jesus on E's (1992)(LSD)","disks":[]}""")
    private fun wb(disk: String) = title("workbench", """{"title":"Demos","key":"Demos","hdd":["HDD/system.hdf","HDD/$disk"]}""")

    @Test fun aListWithoutTheDetailsGetsThem() {
        val t = DemoWhd.fill(mapOf("workbench" to listOf(wb("demos.hdf")), "demos" to listOf(jesus)), known).getValue("demos")[0]
        assertEquals("whd \"DH1:J/JesusOnEs\" \"JesusOnEs.slave\" PRELOAD", t.whd!!.command(t.whd!!.launch!![0]))
        assertEquals(listOf("HDD/system.hdf", "HDD/demos.hdf"), t.whd!!.hdd)
        assertNull(t.whd!!.update)
        assertFalse("never written to the card", "whd" in t.record!!)
    }

    @Test fun notWithoutTheDiskNorOverTheListsOwn() {
        assertNull(DemoWhd.fill(mapOf("workbench" to listOf(wb("games.hdf")), "demos" to listOf(jesus)), known).getValue("demos")[0].whd)
        val own = jesus.copy(whd = known.getValue(jesus.key).copy(dir = "own"))
        assertEquals("own", DemoWhd.fill(mapOf("workbench" to listOf(wb("demos.hdf")), "demos" to listOf(own)), known).getValue("demos")[0].whd!!.dir)
    }

    @Test fun everyDemoCanStart() {
        assertEquals(239, known.size)
        assertTrue(known.values.all { w -> w.hdd!!.last() == "HDD/demos.hdf" && w.launch!!.isNotEmpty() && w.launch!!.all { w.command(it) != null } })
    }
}
