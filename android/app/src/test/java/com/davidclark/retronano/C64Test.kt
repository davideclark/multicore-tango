package com.davidclark.retronano

import com.davidclark.retronano.library.C64Editor
import com.davidclark.retronano.library.C64Games
import com.davidclark.retronano.library.C64Problem
import com.davidclark.retronano.library.CardFiles
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.ByteArrayOutputStream
import java.util.zip.ZipEntry
import java.util.zip.ZipOutputStream

/** The C64's rules as the web launcher has them (c64_cases.json: tools/make_c64_cases.py), and changing a pretended card. */
class C64Test {
    private val cases = Json.parseToJsonElement(javaClass.getResource("/c64_cases.json")!!.readText()).jsonObject
    private fun pairs(k: String) = cases[k]!!.jsonArray.map { p -> p.jsonArray.map { it.jsonPrimitive.content } }

    private class Ram(val f: MutableMap<String, ByteArray> = mutableMapOf()) : CardFiles {
        var flip = 0
        override fun list(folder: String) = f.filterKeys { it.substringBeforeLast('/') == folder }.map { it.key.substringAfterLast('/') to it.value.size.toLong() }.toMap()
        override fun get(path: String) = f.getValue(path)
        override fun put(path: String, data: ByteArray) { f[path] = if (flip-- > 0) data.dropLast(1).toByteArray() else data }
        override fun rename(from: String, to: String): Boolean {
            if (f.keys.any { it.equals(to, ignoreCase = true) }) return false
            f[to] = f.remove(from) ?: return false
            return true
        }
        override fun delete(path: String) = f.remove(path) != null
        override fun mkdirs(path: String) {}
    }
    private fun editor(r: Ram) = C64Editor(r) {}

    @Test fun titlesAndKeysAsTheWebLauncher() {
        for ((name, title) in pairs("titles")) assertEquals(name, title, C64Games.title(name))
        for ((title, key) in pairs("keys")) assertEquals(title, key, C64Games.key(title))
        assertEquals(cases["picture"]!!.jsonPrimitive.content, C64Games.pictureName("Ouch! Run", byteArrayOf(1, 2, 3)))
    }

    @Test fun diskIsTypedAsTheWebLauncher() =
        assertEquals(cases["typing"]!!.jsonArray.map { it.jsonPrimitive.content }, C64Games.typing().filter { !it.startsWith("pause") })

    @Test fun lookedAtAsTheWebLauncher() {
        for ((hex, ext, wrong) in pairs("wrong")) assertEquals(wrong, C64Games.wrong(ext, hex.chunked(2).map { it.toInt(16).toByte() }.toByteArray()))
        val b = ByteArrayOutputStream()
        ZipOutputStream(b).use { z -> for (n in listOf("a/sub_hunter.prg", "readme.txt", "__MACOSX/x.prg")) { z.putNextEntry(ZipEntry(n)); z.write(ByteArray(99)); z.closeEntry() } }
        assertEquals(listOf("Sub Hunter"), C64Games.look("x.zip", b.toByteArray()).map { it.title })
        assertThrows(C64Problem::class.java) { C64Games.look("x.txt", ByteArray(9)) }
    }

    @Test fun gamesOfTheFolder() {
        val g = C64Games.games(listOf("both.d64", "Both.crt", "Other.D64", "notes.txt", ".prg", "adding.tmp"), listOf("both.00000002.webp", "both.00000001.webp", "x.webp"))
        assertEquals(listOf("Both", "Other"), g.map { it.title })
        assertEquals(listOf("Both.crt", "both.d64"), g[0].files)
        assertEquals("both.00000002.webp", g[0].picture)
        assertEquals(listOf("mount 1 C64/Both.crt"), C64Games.playCommands("Both.crt"))
        assertEquals(listOf("eject 1", "pause 4000", "mount 2 C64/T.prg"), C64Games.playCommands("T.prg"))
        assertEquals("mount 0 C64/Other.D64", C64Games.playCommands("Other.D64")[0])
    }

    @Test fun addAndRemove() {
        val old = byteArrayOf(9)
        val r = Ram(mutableMapOf("C64/Tool.prg" to old)); r.flip = 1
        val f = C64Games.look("new.prg", ByteArray(99))[0]
        editor(r).add(listOf(f to " My  Game "))
        assertArrayEquals(f.data, r.f["C64/My Game.prg"])
        for (bad in listOf("TOOL", "", "../x", "con", "a.")) assertThrows(bad, C64Problem::class.java) { editor(r).add(listOf(f to bad)) }
        r.flip = 2
        assertThrows(C64Problem::class.java) { editor(r).add(listOf(f to "Broken")) }
        assertEquals(setOf("Tool.prg", "My Game.prg", C64Games.PART), r.list("C64").keys)
        assertArrayEquals(old, r.f["C64/Tool.prg"])
        r.f["Launcher/c64/removed/tool.prg"] = byteArrayOf(1)
        editor(r).remove(listOf("Tool.prg"))
        assertArrayEquals(old, r.f["Launcher/c64/removed/Tool (2).prg"])
        assertTrue("C64/Tool.prg" !in r.f)
    }

    @Test fun pictures() {
        val p = C64Games.PICTURES
        val r = Ram(mutableMapOf("$p/both.00000001.webp" to byteArrayOf(1), "$p/both.00000002.webp" to byteArrayOf(2), "$p/both 2.00000001.webp" to byteArrayOf(3)))
        val n = editor(r).picture("Both", byteArrayOf(5))!!
        assertEquals(setOf(n, "both 2.00000001.webp"), r.list(p).keys)
        assertEquals(n, editor(r).picture("Both", byteArrayOf(5)))
        assertArrayEquals(byteArrayOf(5), r.f["$p/$n"])
        editor(r).picture("Both", null)
        assertEquals(setOf("both 2.00000001.webp"), r.list(p).keys)
        assertEquals(setOf("both.00000002.webp"), r.list(C64Games.ORIGINALS).keys)              // the first one it had, not the last
        editor(r).original("Both")
        assertEquals(setOf("both.00000002.webp", "both 2.00000001.webp"), r.list(p).keys)
        assertArrayEquals(byteArrayOf(2), r.f["$p/both.00000002.webp"])
        assertTrue(r.list(C64Games.ORIGINALS).isEmpty())
        assertThrows(C64Problem::class.java) { editor(r).original("Both") }
        editor(r).picture("Both", byteArrayOf(5)); editor(r).original("Both")                    // and once more
        assertEquals(setOf("both.00000002.webp", "both 2.00000001.webp"), r.list(p).keys)
    }
}
