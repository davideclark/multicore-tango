package com.davidclark.retronano.library.lookup

import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.jsonObject
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL

/**
 * Looks a game up for Add (as the web launcher's "Look up: cover, screenshot, text, manual", tools/fetch_media.py):
 * OpenRetro's letter index and game page, its cover and first screenshot, Wikipedia's summary when OpenRetro has no
 * text, and the first English manual in the Internet Archive's collection. Polite: one request a second, the index
 * pages and the manual list fetched once per run of the app.
 */
object Lookup {
    private const val AGENT = "amiga-tango/1.0 (personal game launcher; one request per second)"
    private val lock = Mutex()
    private var last = 0L
    private val indexes = HashMap<String, List<Pair<String, String>>>()
    private var manualNames: List<String>? = null

    data class Found(
        /** "exact", or "approximate: <OpenRetro's title>"; null when OpenRetro has no such game. */
        val match: String?,
        val source: String?,
        val year: String?, val publisher: String?, val developer: String?, val description: String?,
        val cover: ByteArray?, val shot: ByteArray?,
        /** The manual's PDF and its label ("Manual", "Manual (US version)"). */
        val manualUrl: String?, val manualLabel: String?,
    ) {
        val nothing get() = match == null && manualUrl == null
    }

    private suspend fun get(url: String): ByteArray = lock.withLock {
        var backoff = listOf(5_000L, 15_000L)
        while (true) {
            val wait = last + 1000 - System.currentTimeMillis()
            if (wait > 0) delay(wait)
            val r = withContext(Dispatchers.IO) {
                val c = URL(url).openConnection() as HttpURLConnection
                c.setRequestProperty("User-Agent", AGENT)
                c.connectTimeout = 20_000; c.readTimeout = 30_000
                try {
                    val code = c.responseCode
                    if (code == 200) code to c.inputStream.use { it.readBytes() } else code to null
                } finally { c.disconnect() }
            }
            last = System.currentTimeMillis()
            r.second?.let { return@withLock it }
            if ((r.first == 429 || r.first >= 500) && backoff.isNotEmpty()) { delay(backoff[0]); backoff = backoff.drop(1); continue }
            throw IOException("$url: HTTP ${r.first}")
        }
        @Suppress("UNREACHABLE_CODE") ByteArray(0)
    }

    private suspend fun index(letter: String): List<Pair<String, String>> {
        val key = OpenRetro.letterKey(letter)
        indexes[key]?.let { return it }
        // unpublished=1: OpenRetro leaves "unpublished" entries off its letter pages unless asked
        val list = OpenRetro.parseIndex(String(get("${OpenRetro.BASE}/browse/amiga/$key?unpublished=1"), Charsets.UTF_8))
        indexes[key] = list
        return list
    }

    private suspend fun manuals(): List<String> {
        manualNames?.let { return it }
        val o = Json.parseToJsonElement(String(get("${OpenRetro.ARCHIVE}/metadata/${OpenRetro.MANUALS}"), Charsets.UTF_8)).jsonObject
        val names = (o["files"] as? JsonArray).orEmpty().mapNotNull { (it as? JsonObject)?.get("name")?.let { n -> (n as? JsonPrimitive)?.content } }
            .filter { it.lowercase().endsWith(".zip") }
        manualNames = names
        return names
    }

    /** urllib.parse.quote (safe "/"). */
    private fun quote(s: String): String = buildString {
        for (b in s.toByteArray(Charsets.UTF_8)) {
            val c = b.toInt() and 0xFF
            if (c in 'a'.code..'z'.code || c in 'A'.code..'Z'.code || c in '0'.code..'9'.code || c.toChar() in "_.-~/") append(c.toChar())
            else append("%%%02X".format(c))
        }
    }

    /** Everything found for [title] ([folder]: its letter); [say] hears each step. A part that fails is left out. */
    suspend fun game(title: String, folder: String, aga: Boolean, say: (String) -> Unit = {}): Found {
        say("Looking for $title on OpenRetro...")
        var entries = index(folder)
        // OpenRetro files "The Ancient Art of War in the Skies" under A: look there too
        Regex("(?i)^the\\s+(\\w)").find(title)?.groupValues?.get(1)?.let { l ->
            if (!l.equals(folder.take(1), ignoreCase = true)) entries = entries + index(l)
        }
        val hit = OpenRetro.find(entries, title, aga)
        var g: OpenRetro.Game? = null
        var cover: ByteArray? = null
        var shot: ByteArray? = null
        if (hit != null) {
            say("Found ${hit.title}: reading its page...")
            g = OpenRetro.parseGame(String(get(OpenRetro.BASE + hit.path), Charsets.UTF_8))
            g.coverId?.let { say("Fetching the cover..."); cover = runCatching { get("${OpenRetro.BASE}/image/$it?w=200&h=266&t=lbcover&f=jpg") }.getOrNull() }
            g.shotId?.let { say("Fetching the screenshot..."); shot = runCatching { get("${OpenRetro.BASE}/image/$it?s=2x") }.getOrNull() }
        }
        var description = g?.description?.ifEmpty { null }
        // no OpenRetro description: Wikipedia's summary, via OpenRetro's exact link
        val wiki = g?.links?.get("Wikipedia")
        if (description == null && wiki != null) {
            description = runCatching {
                val page = wiki.trimEnd('/').substringAfterLast("/wiki/")
                val o = Json.parseToJsonElement(String(get("https://en.wikipedia.org/api/rest_v1/page/summary/$page"), Charsets.UTF_8)).jsonObject
                if ((o["type"] as? JsonPrimitive)?.content == "standard") (o["extract"] as? JsonPrimitive)?.content else null
            }.getOrNull()
        }
        say("Looking for a manual...")
        var manualUrl: String? = null
        var manualLabel: String? = null
        runCatching {
            for ((zip, label) in OpenRetro.manualsFor(title, manuals()).take(4)) {
                val base = "${OpenRetro.ARCHIVE}/download/${OpenRetro.MANUALS}/${quote(zip)}/"
                val pdf = OpenRetro.pdfInZipPage(String(get(base), Charsets.UTF_8)) ?: continue
                manualUrl = base + pdf; manualLabel = label
                break
            }
        }
        return Found(hit?.let { if (it.exact) "exact" else "approximate: ${it.title}" }, hit?.let { OpenRetro.BASE + it.path },
            g?.year, g?.publisher, g?.developer, description, cover, shot, manualUrl, manualLabel)
    }
}
