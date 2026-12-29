package com.davidclark.retronano

import com.davidclark.retronano.library.whd.Lha
import com.davidclark.retronano.library.whd.Ofs
import com.davidclark.retronano.library.whd.WhdCheck
import kotlinx.coroutines.runBlocking
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.boolean
import kotlinx.serialization.json.int
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File
import java.util.zip.GZIPInputStream

/** The quick check's pieces against tests/whdcheck (made by tools/make_whdcheck_tests.py from the Python reference). */
class WhdCheckTest {
    private val dir = generateSequence(File("").absoluteFile) { it.parentFile }
        .flatMap { sequenceOf(File(it, "tests/whdcheck"), File(it, "amiga-tango/tests/whdcheck")) }.first { it.isDirectory }
    private val exp = Json.parseToJsonElement(File(dir, "expected.json").readText()).jsonObject

    @Test fun lhaInstallsUnpackAsThePythonReader() {
        for ((name, e) in exp["installs"]!!.jsonObject) {
            val data = File(dir, "$name.lha").readBytes()
            val entries = Lha.entries(data)
            val want = e.jsonObject["entries"]!!.jsonArray
            assertEquals(name, want.size, entries.size)
            for ((i, w) in want.withIndex()) {
                val o = w.jsonObject
                assertEquals(o["path"]!!.jsonPrimitive.content, entries[i].path)
                assertEquals(o["method"]!!.jsonPrimitive.content, entries[i].method)
                assertEquals(o["size"]!!.jsonPrimitive.int, entries[i].size)
                assertEquals(o["crc"]!!.jsonPrimitive.int, entries[i].crc)
            }
            val files = Lha.unpack(data)
            val wantFiles = e.jsonObject["files"]!!.jsonObject
            assertEquals(name, wantFiles.keys, files.keys)
            for ((p, f) in wantFiles) assertEquals("$name $p", f.jsonObject["sha256"]!!.jsonPrimitive.content, WhdCheck.sha256(files.getValue(p)))
            val slaves = WhdCheck.slavesOf(files)
            for ((s, si) in e.jsonObject["slaves"]!!.jsonObject) {
                val info = WhdCheck.slaveInfo(slaves.getValue(s.lowercase()).second)
                assertEquals(si.jsonObject["release"]!!.jsonPrimitive.content, WhdCheck.release(info))
                assertEquals(si.jsonObject["current_dir"]!!.jsonPrimitive.content, info.currentDir)
                assertEquals(si.jsonObject["readme"]!!.jsonPrimitive.boolean, slaves.getValue(s.lowercase()).third != null)
            }
        }
    }

    @Test fun ofsFloppyIsByteForByteThePythonOne() {
        val big = ByteArray(40000) { i -> ((i * 7 + i / 255) and 0xFF).toByte() }
        val files = arrayListOf("launch" to "Echo hi\n".toByteArray(), "reports" to "r\n".toByteArray(),
            "new/Game.Slave" to ByteArray(256 * 5) { (it % 256).toByte() }, "new/ReadMe" to ByteArray(600) { 'x'.code.toByte() },
            "big" to big, "a/b/deep" to "deep".toByteArray())
        for (i in 0 until 80) files += "many/f$i" to ByteArray(i * 37) { i.toByte() }
        val adf = Ofs.make("WHDLAUNCH", files)
        val want = GZIPInputStream(File(dir, "ofs.adf.gz").inputStream()).readBytes()
        assertEquals(want.size, adf.size)
        val first = adf.indices.firstOrNull { adf[it] != want[it] }
        assertEquals("first differing byte (block ${first?.div(512)})", null, first)
        val ofs = exp["ofs"]!!.jsonObject
        assertEquals(ofs["sha256"]!!.jsonPrimitive.content, WhdCheck.sha256(adf))
        for ((n, h) in ofs["hash"]!!.jsonObject) assertEquals(n, h.jsonPrimitive.int, Ofs.nameHash(n))
    }

    @Test fun changeListReadAsThePythonCheck() {
        val c = WhdCheck.changes(File(dir, "new500.html").readBytes())
        val e = exp["changes"]!!.jsonObject
        assertEquals(e["count"]!!.jsonPrimitive.int, c.lines.size)
        assertEquals(e["first"]!!.jsonArray.map { it.jsonPrimitive.content }, c.lines.first().toList())
        assertEquals(e["last"]!!.jsonArray.map { it.jsonPrimitive.content }, c.lines.last().toList())
        assertEquals(e["oldest"]!!.jsonPrimitive.content, c.oldest)
    }

    @Test fun menaceOfferAndFloppyAsThePythonCheck() {
        val o = exp["offer"]!!.jsonObject
        val rec = o["record"]!!.jsonObject
        val files = Lha.unpack(File(dir, o["install"]!!.jsonPrimitive.content).readBytes())
        val ups = WhdCheck.offer(rec, files)
        val want = o["updates"]!!.jsonArray
        assertEquals(want.size, ups.size)
        for ((i, w) in want.withIndex()) {
            val x = w.jsonObject
            assertEquals(x["slave"]!!.jsonPrimitive.content, ups[i].slave)
            assertEquals(x["from"]!!.jsonPrimitive.content, ups[i].from)
            assertEquals(x["to"]!!.jsonPrimitive.content, ups[i].to)
            assertEquals(x["ok"]!!.jsonPrimitive.boolean, ups[i].ok)
            assertEquals(x["why"]!!.jsonPrimitive.content, ups[i].why)
            assertEquals(x["sha256"]!!.jsonPrimitive.content, ups[i].sha256)
        }
        val ok = ups.filter { it.ok }
        val start = "Menace.Slave" to listOf("PRELOAD")
        assertEquals(o["script"]!!.jsonPrimitive.content, String(WhdCheck.script("M/Menace", ok, start), Charsets.ISO_8859_1))
        assertEquals(o["floppy_sha256"]!!.jsonPrimitive.content, WhdCheck.sha256(WhdCheck.disk("M/Menace", ok, start)))
    }

    @Test fun planFindsMenaceOnlyWhenItChangedSinceTheCheck() = runBlocking {
        val o = exp["offer"]!!.jsonObject
        val rec = WhdCheck.Rec("games", "M", 1339, 1, o["record"]!!.jsonObject)
        val page = File(dir, "new500.html").readBytes()
        val menace = File(dir, "Menace.lha").readBytes()
        val (checked, offers) = WhdCheck.plan(listOf(rec), "2023-07-06", page, { url ->
            assertTrue(url, url.endsWith("/Menace.lha")); menace })
        assertEquals(exp["changes"]!!.jsonObject["first"]!!.jsonArray[0].jsonPrimitive.content, checked)
        val inList = WhdCheck.changes(page).lines.any { it.second == "Menace" }
        assertEquals(if (inList) 1 else 0, offers.size)
        if (offers.isNotEmpty()) {
            val upd = (offers[0].newRecord["whd"] as JsonObject)["update"]!!.jsonObject
            assertEquals("Launcher/whdupdate/games-1339.adf", upd["adf"]!!.jsonPrimitive.content)
        }
    }

    /** A demo is found by whdload.de's own name for it, in the demos folder, and never by a game of the same name. */
    @Test fun planFindsADemoByItsSiteName() = runBlocking {
        val o = exp["offer"]!!.jsonObject
        val game = o["record"]!!.jsonObject
        val whd = JsonObject(game["whd"]!!.jsonObject + ("site" to JsonPrimitive("Group_Menace")))
        val demo = JsonObject(game + ("whd" to whd))
        val page = """<LI>2026-12-23 fixed: <a href="demos/Group_Menace.lha">Menace</a> (Group)</LI>
            <LI>2026-12-20 fixed: <a href="demos/Menace.lha">Menace</a> (Other)</LI>
            <LI>2026-11-01 new: something older</LI>""".toByteArray()
        val got = ArrayList<String>()
        val (checked, offers) = WhdCheck.plan(listOf(WhdCheck.Rec("demos", "M", 77, 1, demo),
            WhdCheck.Rec("games", "M", 1339, 1, game)), "2026-12-01", page, { url ->
            got += url; File(dir, o["install"]!!.jsonPrimitive.content).readBytes() })
        assertEquals("2026-12-23", checked)
        assertEquals(listOf("https://whdload.de/demos/Group_Menace.lha"), got)
        assertEquals(listOf(77), offers.map { it.rec.entry })
        val upd = (offers[0].newRecord["whd"] as JsonObject)["update"]!!.jsonObject
        assertEquals("Launcher/whdupdate/demos-0077.adf", upd["adf"]!!.jsonPrimitive.content)
        assertTrue(WhdCheck.changes(page).lines.isEmpty())
    }

    @Test fun releaseOrder() {
        assertEquals(true, WhdCheck.newer("Version 1.2 (28 Jun 2006)", "Version 1.3 (23 Jan 2024)"))
        assertEquals(false, WhdCheck.newer("Version 1.5a (05.06.2017)", "Version 1.5 (01.01.2020)"))
        assertEquals(true, WhdCheck.newer("Version 1.5 (01.01.2017)", "Version 1.5 (01.01.2020)"))
        assertEquals(true, WhdCheck.newer("Version 3.0 (09-oct-04  21:42:36)", "Version 3.0 (18-may-20  10:21:22)"))
        assertEquals(null, WhdCheck.newer("", ""))
        assertEquals(true, WhdCheck.newer("", "Version 1.0"))
    }
}
