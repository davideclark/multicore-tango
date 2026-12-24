package com.davidclark.retronano.library.whd

import com.davidclark.retronano.library.CatalogTitle
import com.davidclark.retronano.library.TitleList
import com.davidclark.retronano.library.TitleListWriter
import com.davidclark.retronano.library.fromRecord
import com.davidclark.retronano.sync.FtpClient
import com.davidclark.retronano.sync.LibrarySync
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.jsonObject
import java.io.File
import java.net.HttpURLConnection
import java.net.URL

/** "Check for WHDLoad updates" on the phone: [WhdCheck.plan] on this phone's copy of the list, then each new update
 *  floppy to the card by FTP and its record by `lib put`, then system.json's whdload.checked moves on. As
 *  tools/whdcheck.py run(). */
class WhdChecker(private val host: String, private val sync: LibrarySync, private val writer: TitleListWriter) {

    private fun records(): List<WhdCheck.Rec> {
        val out = ArrayList<WhdCheck.Rec>()
        for (key in sync.local().keys.keys) {
            val f = File(sync.root, "$key.txt").takeIf { it.isFile } ?: continue
            val (section, letter) = key.split("/")
            for (l in TitleList.parseLetterFile(f.readText())) {
                runCatching { out += WhdCheck.Rec(section, letter, l.entry, l.rev, l.record()) }
            }
        }
        return out
    }

    private fun system(): JsonObject? = File(sync.root, "system.json").takeIf { it.isFile }
        ?.let { runCatching { Json.parseToJsonElement(it.readText()).jsonObject }.getOrNull() }

    private suspend fun fetch(url: String): ByteArray = withContext(Dispatchers.IO) {
        val c = URL(url).openConnection() as HttpURLConnection
        c.setRequestProperty("User-Agent", "nanomig-launcher (WHDLoad update check)")
        c.connectTimeout = 20_000
        c.readTimeout = 60_000
        try {
            if (c.responseCode != 200) throw IllegalStateException("$url: HTTP ${c.responseCode}")
            c.inputStream.use { it.readBytes() }
        } finally {
            c.disconnect()
        }
    }

    private suspend fun putFloppy(path: String, data: ByteArray) = withContext(Dispatchers.IO) {
        val ftp = FtpClient(host)
        try {
            ftp.connect()
            ftp.store(path, data)
            if (ftp.size(path) != data.size.toLong()) throw IllegalStateException("$path did not arrive whole on the card")
        } finally {
            ftp.close()
        }
    }

    /** Returns the offers' texts; [say] gets the progress lines. */
    suspend fun run(say: (String) -> Unit): List<String> {
        sync.sync(host)                                  // the list as it is now
        val sys = system() ?: throw IllegalStateException("this phone has no copy of the title list yet")
        val checked = ((sys["whdload"] as? JsonObject)?.get("checked") as? JsonPrimitive)?.content
            ?: throw IllegalStateException("the title list does not say when it was last checked (system.json " +
                "whdload.checked): run tools/refresh_whdload_installs.py --send on the PC once")
        val page = fetch(WhdCheck.CHANGES)
        val (newChecked, offers) = WhdCheck.plan(records(), checked, page, ::fetch, say)
        var bad = 0
        for (o in offers) {
            say("New slave: ${o.text}")
            val path = ((o.newRecord["whd"] as JsonObject)["update"] as JsonObject)["adf"].let { (it as JsonPrimitive).content }
            putFloppy(path, o.floppy)
            try {
                writer.put(CatalogTitle.fromRecord(o.rec.section, o.rec.letter, o.rec.entry, o.rec.rev, o.rec.record), o.newRecord)
            } catch (e: TitleListWriter.Changed) {
                bad++
                say("  not put (${e.message}): ${o.text}")
            }
        }
        if (bad > 0) {
            say("$bad title(s) changed on another device meanwhile: check again")
        } else if (newChecked != checked) {
            val now = system() ?: sys
            val w = (now["whdload"] as? JsonObject) ?: JsonObject(emptyMap())
            writer.putSystem(JsonObject(now + ("whdload" to JsonObject(w + ("checked" to JsonPrimitive(newChecked))))))
        }
        say("${offers.size - bad} new slave update(s) offered; checked up to ${if (bad > 0) checked else newChecked}")
        return offers.map { it.text }
    }
}
