package com.davidclark.retronano

import com.davidclark.retronano.library.lookup.OpenRetro
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonNull
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.boolean
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import org.junit.Assert.assertEquals
import org.junit.Assume.assumeTrue
import org.junit.Test
import java.io.File

/** The look-ups' title matching and page reading, with the answers tools/fetch_media.py gives (2026-12-14). */
class LookupTest {
    @Test fun norms() {
        val cases = listOf(
            listOf("Bard's Tale II, The - The Destiny Knight", "bard s tale ii the destiny knight", "bard s tale 2 the destiny knight", "bard s tale 2 the destiny knight"),
            listOf("Xenon II - Megablast", "xenon ii megablast", "xenon 2 megablast", "xenon 2 megablast"),
            listOf("Glücksrad", "gluecksrad", "gluecksrad", "gluecksrad"),
            listOf("Alien³", "alien3", "alien3", "alien3"),
            listOf("Lemmings [AGA]", "lemmings", "lemmings", "lemmings aga"),
            listOf("Spy vs. Spy & Co", "spy vs spy and co", "spy vs spy and co", "spy vs spy and co"),
            listOf("\$100,000 Pyramid", "s100 000 pyramid", "s100 000 pyramid", "s100 000 pyramid"),
            listOf("The Ancient Art of War in the Skies", "ancient art of war in the skies", "ancient art of war in the skies", "ancient art of war in the skies"),
            listOf("Turrican (Rainbow Arts)", "turrican", "turrican", "turrican rainbow arts"))
        for ((t, n, nn, nb) in cases) {
            assertEquals(t, n, OpenRetro.norm(t)); assertEquals(t, nn, OpenRetro.normNum(t)); assertEquals(t, nb, OpenRetro.normNum(t, true))
        }
    }

    @Test fun similarAndRatio() {
        for ((a, b, want) in listOf(Triple("jet set willy 3", "jet set willy 2", false), Triple("fireball", "furball", false),
                Triple("paris dakar 1990", "paris dakar", true), Triple("hoyles official book of games", "hoyle book of games", false),
                Triple("kick off 2", "kick off 2 deluxe edition", true), Triple("lemmings", "lemmings", true),
                Triple("chaos engine", "the chaos engine", false), Triple("sensible soccer", "sensible world of soccer", false),
                Triple("pinball dreams", "pinball dreamz", true))) assertEquals("$a / $b", want, OpenRetro.similar(a, b))
        assertEquals(0.9285714285714286, OpenRetro.ratio("pinball dreams", "pinball dreamz"), 1e-12)
        assertEquals(0.75, OpenRetro.ratio("abcd", "bcde"), 1e-12)
        assertEquals(0.5833333333333334, OpenRetro.ratio("xenon 2 megablast", "xenon 2"), 1e-12)
    }

    private val docs = listOf("Lemmings (US version) - Manual-ENG.zip", "3D Pool (another) - Manual-ENG.zip", "5th Gear - Manual-DE-ENG-FR.zip",
        "Speedball 2 CD32 - Manual-ENG.zip", "Lemmings 2 - Manual-ENG.zip", "Lemmings - Quick Reference Card-ENG.zip",
        "Lemmings - Manual-DE.zip", "Shadow of the Beast 1 - Manual-ENG.zip", "Lemmings-ENG.zip")

    @Test fun manuals() {
        assertEquals(listOf("Manual (US version)" to true, "Manual (another)" to true, "Manual (multilingual)" to true,
            "Manual (CD32)" to true, "Manual" to true, "Quick Reference Card" to true, "Manual (DE)" to false, "Manual" to true,
            "Lemmings" to true), docs.map { OpenRetro.docLabel(it) })
        assertEquals(listOf("Lemmings (US version) - Manual-ENG.zip" to "Manual (US version)",
            "Lemmings - Quick Reference Card-ENG.zip" to "Quick Reference Card", "Lemmings-ENG.zip" to "Lemmings"),
            OpenRetro.manualsFor("Lemmings", docs))
        assertEquals(listOf("Shadow of the Beast 1 - Manual-ENG.zip" to "Manual"), OpenRetro.manualsFor("Shadow of the Beast", docs))
        assertEquals(listOf("Speedball 2 CD32 - Manual-ENG.zip" to "Manual (CD32)"), OpenRetro.manualsFor("Speedball 2", docs))
    }

    @Test fun entities() {
        assertEquals("Tom & Jerry's \"Bros\" é", OpenRetro.unescape("Tom &amp; Jerry&#39;s &quot;Bros&quot; &#xe9;"))
    }

    /** The whole look-up against the real sites (LOOKUP_LIVE=1): OpenRetro, its pictures, the Archive's manuals. */
    @Test fun liveLemmings() = kotlinx.coroutines.runBlocking {
        assumeTrue("set LOOKUP_LIVE=1 to look a game up for real", System.getenv("LOOKUP_LIVE") == "1")
        val f = com.davidclark.retronano.library.lookup.Lookup.game("Lemmings", "L", false) { println(it) }
        println(f.copy(cover = null, shot = null, description = f.description?.take(80)))
        assertEquals("exact", f.match)
        org.junit.Assert.assertTrue("cover", (f.cover?.size ?: 0) > 1000)
        org.junit.Assert.assertTrue("screenshot", (f.shot?.size ?: 0) > 1000)
        org.junit.Assert.assertTrue(f.manualUrl ?: "no manual", f.manualUrl?.endsWith(".pdf") == true)
    }

    /** Real OpenRetro pages and the Python's answers for them, in the folder LOOKUP_SAMPLE names (not in git). */
    @Test fun sameAsPythonOnRealPages() {
        val dir = System.getenv("LOOKUP_SAMPLE")?.let { File(it) }
        assumeTrue("set LOOKUP_SAMPLE to compare with tools/fetch_media.py", dir != null && File(dir, "expected.json").isFile)
        dir!!
        val names = Json.parseToJsonElement(File(dir, "manuals.json").readText()).jsonArray.map { it.jsonPrimitive.content }
        val indexes = dir.listFiles { f -> f.name.startsWith("index_") }!!.associate { it.name.removePrefix("index_").removeSuffix(".html") to OpenRetro.parseIndex(it.readText()) }
        for (e in Json.parseToJsonElement(File(dir, "expected.json").readText()).jsonArray.map { it.jsonObject }) {
            val title = e["title"]!!.jsonPrimitive.content
            val folder = e["folder"]!!.jsonPrimitive.content
            var entries = indexes.getValue(OpenRetro.letterKey(folder))
            Regex("(?i)^the\\s+(\\w)").find(title)?.groupValues?.get(1)?.let { l ->
                if (!l.equals(folder, true)) entries = entries + indexes.getValue(OpenRetro.letterKey(l))
            }
            val hit = OpenRetro.find(entries, title, e["aga"]!!.jsonPrimitive.boolean)
            val want = e["hit"]
            if (want is JsonNull || want == null) assertEquals(title, null, hit)
            else {
                val w = want.jsonArray
                assertEquals(title, Triple(w[0].jsonPrimitive.content, w[1].jsonPrimitive.content, w[2].jsonPrimitive.boolean),
                    Triple(hit?.path, hit?.title, hit?.exact))
                val s = e["scrape"]!!.jsonObject
                val g = OpenRetro.parseGame(File(dir, e["page"]!!.jsonPrimitive.content).readText())
                fun str(k: String) = (s[k] as? JsonPrimitive)?.takeIf { it !is JsonNull }?.content
                assertEquals(title, str("year"), g.year); assertEquals(title, str("publisher"), g.publisher)
                assertEquals(title, str("developer"), g.developer); assertEquals(title, str("description"), g.description)
                assertEquals(title, str("cover_id"), g.coverId); assertEquals(title, str("shot_id"), g.shotId)
                assertEquals(title, (s["links"] as JsonObject).mapValues { it.value.jsonPrimitive.content }, g.links)
            }
            val wm = (e["manuals"] as JsonArray).map { it.jsonArray[0].jsonPrimitive.content to it.jsonArray[1].jsonPrimitive.content }
            assertEquals(title, wm, OpenRetro.manualsFor(title, names).take(4))
        }
    }
}
