package com.davidclark.retronano

import com.davidclark.retronano.library.AcornDisk
import com.davidclark.retronano.library.AcornDiskAdder
import com.davidclark.retronano.library.AcornEditor
import com.davidclark.retronano.library.DiskProblem
import com.davidclark.retronano.library.Mmb
import com.davidclark.retronano.library.TitleListWriter
import kotlinx.coroutines.runBlocking
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Test
import java.io.File
import java.io.RandomAccessFile

/** Adding a disk: the rules against the web launcher's (tools/make_disk_cases.py), the order with a pretended card. */
class AcornDiskTest {
    private fun str(o: JsonObject, k: String) = (o[k] as? JsonPrimitive)?.content
    private fun int(o: JsonObject, k: String) = str(o, k)?.toIntOrNull()

    @Test fun realDisksAsTheWebLauncher() {
        val f = File("../../launcher/data/acorn/disk_cases.json")
        assumeTrue(f.isFile)                                    // from copyrighted disks: only on the PC that has them
        val o = Json.parseToJsonElement(f.readText()).jsonObject
        val offset = str(o, "offset")!!.toLong()
        var texts = 0
        RandomAccessFile(str(o, "image")!!, "r").use { img ->
            fun side(n: Int) = ByteArray(AcornDisk.DISK).also { img.seek(offset + AcornDisk.diskAt(n)); img.readFully(it) }
            for (c in o["disks"]!!.jsonArray.map { it.jsonObject }) {
                val n = int(c, "n")!!
                val s = AcornDisk.Side(n, str(c, "name")!!, side(n), int(c, "first"), int(c, "second"))
                assertEquals("disk $n", c["fields"], JsonObject(AcornDisk.fields(s)))
                assertEquals("disk $n's text", str(c, "text"), AcornDisk.instructions(listOf(s), s.name))
                if (str(c, "text")!!.isNotEmpty()) texts++
            }
        }
        println("compared ${o["disks"]!!.jsonArray.size} disks, $texts with instructions")
        assertTrue(texts > 5)
    }

    // ---- a pretended card
    private class Ram : Mmb {
        val b = ByteArray((2 * AcornDisk.PART).toInt())
        var writes = 0
        var cutAt = 0
        override val size = b.size.toLong()
        override fun read(at: Long, n: Int) = b.copyOfRange(at.toInt(), at.toInt() + n)
        override fun write(at: Long, data: ByteArray) {
            if (++writes == cutAt) throw DiskProblem("cut off")
            data.copyInto(b, at.toInt())
        }
        init { for (part in 0..1) for (i in 0 until 511) b[(part * AcornDisk.PART).toInt() + 16 + 16 * i + 15] = 0xF0.toByte() }
    }

    private class Cards(val recs: MutableMap<String, JsonObject> = mutableMapOf()) : AcornDiskAdder.Titles {
        var onPut: ((JsonObject) -> Unit)? = null
        var refuseTitles = false
        private fun p(o: JsonObject, k: String) = (o[k] as JsonPrimitive).content
        override suspend fun sync() {}
        override fun taken() = recs.keys.filter { it.startsWith("disks/") }.map { it.substringAfter('/').toInt() }.toSet()
        override fun disk(n: Int) = recs["disks/$n"]
        override suspend fun put(rec: JsonObject) {
            onPut?.also { onPut = null }?.invoke(rec)
            val id = p(rec, "section") + "/" + p(rec, "entry")
            if (refuseTitles && !id.startsWith("disks")) throw DiskProblem("cut off")
            if ("adding" in rec && id in recs) throw TitleListWriter.Changed("taken")
            recs[id] = rec
        }
        override suspend fun remove(section: String, n: Int) { recs.remove("$section/$n") }
        override suspend fun newEntry(section: String) = 5000
    }

    private val side = ByteArray(AcornDisk.DISK).also { s ->
        "MYDISK  ".toByteArray().copyInto(s); s[0x105] = 8; s[0x106] = 0x33; s[0x107] = 0x20
        "!BOOT  $".toByteArray().copyInto(s, 8); byteArrayOf(0, 0, 0, 0, 5, 0, 0, 2).copyInto(s, 0x108)
        "RUN\r\n".toByteArray().copyInto(s, 512)
    }
    private fun adder(l: Cards, m: Ram) = AcornDiskAdder(l, m) {}
    private fun unfinished(l: Cards) = AcornDiskAdder.unfinished(l.recs.filter { "adding" in it.value }.mapKeys { it.key.substringAfter('/').toInt() })

    @Test fun oneSide() = runBlocking {
        val m = Ram(); val l = Cards()
        m.write(AcornDisk.entryAt(1), AcornDisk.entry("USED"))
        val id = adder(l, m).add("x.ssd", side, false, null, "2026-12-24")
        assertEquals("beeb/5000", id)
        val t = l.recs.getValue(id)
        assertEquals("MYDISK", str(t, "title")); assertEquals(2, int(t, "disk"))
        assertEquals("""{"type":["OS.\"DIN 0 2\""],"shift":true}""", t["start"].toString())
        assertTrue("adding" !in l.recs.getValue("disks/2"))
        assertArrayEquals(side, m.read(AcornDisk.diskAt(2), AcornDisk.DISK))
        assertEquals("USED", String(m.read(AcornDisk.entryAt(1), 4)))
        assertTrue(AcornDisk.isThere(m, 2))
        adder(l, m).add("x.ssd", side, true, "Elk", "2026-12-24")
        assertEquals("electron", str(l.recs.getValue("disks/511"), "profile"))
    }

    @Test fun twoSides() = runBlocking {
        val both = ByteArray(2 * AcornDisk.DISK)
        for (t in 0 until 80) for (k in 0..1) side.copyInto(both, (2 * t + k) * 2560, t * 2560, (t + 1) * 2560)
        val m = Ram(); val l = Cards()
        val t = l.recs.getValue(adder(l, m).add("x.dsd", both, false, "Two", "2026-12-24"))
        assertEquals("Two", str(t, "title")); assertEquals(20, int(t, "disk"))
        assertEquals(21, int(l.recs.getValue("disks/20"), "second")); assertEquals(20, int(l.recs.getValue("disks/21"), "first"))
        assertArrayEquals(side, m.read(AcornDisk.diskAt(21), AcornDisk.DISK))
    }

    @Test fun refused() {
        val m = Ram(); val l = Cards()
        for ((n, d) in listOf("x.ssd" to side + 1, "x.adf" to side, "x.ssd" to ByteArray(1000)))
            assertThrows(DiskProblem::class.java) { runBlocking { adder(l, m).add(n, d, false, null, "") } }
        assertEquals(0, m.writes); assertTrue(l.recs.isEmpty())
    }

    @Test fun bothTakeTheSameSlot() = runBlocking {
        val m = Ram(); val l = Cards()
        l.onPut = { rec -> l.recs["disks/${str(rec, "entry")}"] = JsonObject(rec + ("title" to JsonPrimitive("Other"))) }
        val id = adder(l, m).add("x.ssd", side, false, "Mine", "")
        assertEquals("Other", str(l.recs.getValue("disks/1"), "title"))
        assertEquals(2, int(l.recs.getValue(id), "disk"))
    }

    @Test fun cutOffBeforeItWasWhole() = runBlocking {
        val m = Ram(); val l = Cards(); m.cutAt = 1
        try { adder(l, m).add("x.ssd", side, false, null, "") } catch (_: DiskProblem) {}
        assertEquals(listOf(listOf(1)), unfinished(l))
        assertNull(adder(l, m).finish(listOf(1)))
        assertTrue(l.recs.isEmpty())
    }

    @Test fun cutOffAfterIt() = runBlocking {
        val m = Ram(); val l = Cards(); l.refuseTitles = true
        try { adder(l, m).add("x.ssd", side, false, null, "") } catch (_: DiskProblem) {}
        l.refuseTitles = false
        val id = adder(l, m).finish(unfinished(l).single())!!
        assertEquals(1, int(l.recs.getValue(id), "disk")); assertTrue(unfinished(l).isEmpty())
    }

    @Test fun pictureRecord() {
        assertEquals("""{"shot":"media/beeb/00/7/shot.jpg","phone_files":["shot-phone.jpg"],"screen":["shot-s.jpg","shot-l.jpg","icon-s.565","icon-l.565"],"first":true,"stamp":"x"}""",
            AcornEditor.media("media/beeb/00/7", "shot.jpg", true, "x").toString())
        val none = AcornEditor.media("d", null, true, "x")
        assertEquals("""{"none":true,"first":true,"stamp":"x"}""", none.toString())
        assertTrue(AcornEditor.hasOriginal(JsonObject(mapOf("media" to none))))
    }
}
