package com.davidclark.retronano.library

import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.intOrNull
import kotlinx.serialization.json.jsonObject

/*
 * The master title list on the Tang's card (docs/master-title-list-design-2026-12-07.md, "As built"):
 * `Launcher/library/` holds `version.txt`, `system.json` and one letter file per section and folder
 * (`games/A.txt`), each line `<entry> TAB <rev> TAB <record>`. The Pico alone writes it; this phone keeps a copy.
 * The same rules as the web launcher (web/cardlib.py) and the screens (esp32/src/libsync.cpp).
 */
object TitleList {
    const val REMOTE = "Launcher/library"
    /** The sections in the order the pages show them. */
    val SECTIONS = listOf("workbench" to "Workbench", "games" to "Games", "demos" to "Demos", "utils" to "Utilities")
    /** The Acorn list beside it, in the same format (docs/card-format-acorn.md); "disks" shows only those marked "more". */
    const val ACORN_REMOTE = "Launcher/acorn"
    val ACORN_SECTIONS = listOf("beeb" to "Beeb games", "electron" to "Electron games", "atom" to "Atom", "disks" to "Demos, magazines and more")
    private val KEY = Regex("^(games|demos|utils|workbench|beeb|electron|atom|disks)/([0-9A-Z_])$")

    /** `version.txt`: the list's version, each letter file's version, and the `system` line (0 if none). */
    data class Versions(val top: Int, val keys: Map<String, Int>, val system: Int) {
        fun text(): String = buildString {
            append(top).append('\n')
            for ((k, v) in keys) append(k).append(' ').append(v).append('\n')
            if (system > 0) append("system ").append(system).append('\n')
        }

        companion object {
            val NONE = Versions(0, emptyMap(), 0)

            fun parse(text: String): Versions {
                val lines = text.lines()
                val top = lines.firstOrNull()?.trim()?.toIntOrNull() ?: 0
                val keys = linkedMapOf<String, Int>()
                var system = 0
                for (l in lines.drop(1)) {
                    val p = l.trim().split(Regex("\\s+"))
                    if (p.size != 2) continue
                    val v = p[1].toIntOrNull() ?: continue
                    if (p[0] == "system") system = v
                    else if (KEY.matches(p[0])) keys[p[0]] = v
                }
                return Versions(top, keys, system)
            }
        }
    }

    /** One line of a letter file. */
    data class Line(val entry: Int, val rev: Int, val json: String) {
        fun record(): JsonObject = Json.parseToJsonElement(json).jsonObject
        fun text() = "$entry\t$rev\t$json"
    }

    /** entry -> its record's "media" as text, for one letter file. */
    fun mediaOf(text: String): Map<Int, String> = parseLetterFile(text).associate { l ->
        l.entry to (try { l.record()["media"]?.toString() } catch (_: Exception) { null } ?: "")
    }

    /** Titles whose pictures were replaced: in both and their "media" differs (a replaced picture keeps its file
     *  names; the record's "stamp" changes). A title only moving letter file is not one. */
    fun picturesChanged(before: Map<Int, String>, after: Map<Int, String>): List<Int> =
        after.filter { (e, m) -> before[e] != null && before[e] != m }.keys.toList()

    fun parseLetterFile(text: String): List<Line> = text.lineSequence().mapNotNull { l ->
        val a = l.indexOf('\t')
        val b = if (a > 0) l.indexOf('\t', a + 1) else -1
        if (b < 0) return@mapNotNull null
        val entry = l.substring(0, a).toIntOrNull() ?: return@mapNotNull null
        val rev = l.substring(a + 1, b).toIntOrNull() ?: return@mapNotNull null
        Line(entry, rev, l.substring(b + 1).trimEnd('\r'))
    }.toList()

    /** A letter file with one title's line replaced, added at the end (as the Pico does) or, [line] null, left out. */
    fun replaceLine(text: String, entry: Int, line: String?): String {
        val out = mutableListOf<String>()
        var done = false
        for (l in text.lines()) {
            if (l.isEmpty()) continue
            if (l.substringBefore('\t') == entry.toString()) {
                if (line != null && !done) out += line
                done = true
            } else out += l
        }
        if (line != null && !done) out += line
        return out.joinToString("") { it + "\n" }
    }

    /** The letter file a title is in: its folder (0, A..Z), "_" for none (tools/librecord.py letter()). */
    fun letter(folder: String?): String {
        val f = (folder ?: "").uppercase()
        return if (f.length == 1 && (f[0].isDigit() || f[0] in 'A'..'Z')) f else "_"
    }

    /** A title's own folder of pictures on the card, relative to `Launcher/library/`. */
    fun mediaDir(section: String, entry: Int) = "media/$section/${"%02d".format(entry / 100)}/$entry"

    /** A record as one line of compact JSON (the Pico takes one line; key order kept). */
    fun compact(o: JsonObject): String = o.toString()
}

private fun JsonObject.str(k: String) = (this[k] as? JsonPrimitive)?.takeIf { it.isString }?.content
private fun JsonObject.strings(k: String) = (this[k] as? JsonArray)?.mapNotNull { (it as? JsonPrimitive)?.content }
private fun JsonObject.intMap(k: String) = (this[k] as? JsonObject)?.mapNotNull { (key, v) ->
    (v as? JsonPrimitive)?.intOrNull?.let { key to it }
}?.toMap()

/** The list's `system.json`: the system's name, its machines, Kickstarts and Play WHDLoad's machine. */
data class SystemInfo(
    val name: String?,
    val host: String?,
    /** The machines in the order they are offered. */
    val profiles: List<String>,
    /** Each machine's `set` letters (T cpu, Z turbo, C chipset, K kickstart, Y chip, X slow, Q fast). */
    val machines: Map<String, Map<String, Int>>,
    val whd: CatalogIndex.WhdMachine?,
    /** The machines that run on another core than the normal Amiga's ("a500"), and the card's Kickstarts by slot. */
    val cores: Map<String, String> = emptyMap(),
    val kickstarts: Map<String, String> = emptyMap(),
) {
    companion object {
        val NONE = SystemInfo(null, null, emptyList(), emptyMap(), null)

        fun parse(text: String): SystemInfo {
            val o = Json.parseToJsonElement(text).jsonObject
            val defs = (o["machines"] as? JsonObject)?.mapNotNull { (name, v) ->
                (v as? JsonObject)?.let { m -> name to m.mapNotNull { (k, x) -> (x as? JsonPrimitive)?.intOrNull?.let { k to it } }.toMap() }
            }?.toMap() ?: emptyMap()
            // the order: "profiles" where it names a machine, then any other machine
            val order = (o.strings("profiles") ?: emptyList()).filter { it in defs } + defs.keys.filter { it !in (o.strings("profiles") ?: emptyList()) }
            val whd = (o["whd"] as? JsonObject)?.let { w ->
                CatalogIndex.WhdMachine(w.str("workbench") ?: "", w.str("profile") ?: "A1200", w.intMap("options"),
                    w.strings("hdd") ?: emptyList(), w.str("adf") ?: "Launcher/whdlaunch.adf")
            }
            return SystemInfo(o.str("system"), o.str("host"), order, order.associateWith { defs.getValue(it) }, whd,
                com.davidclark.retronano.play.Machines.cores(o), com.davidclark.retronano.play.Machines.kickstarts(o))
        }
    }
}

/** A record of the list as a title for the pages and Play. */
fun CatalogTitle.Companion.fromRecord(section: String, letter: String, entry: Int, rev: Int, rec: JsonObject): CatalogTitle {
    val base = parse(JsonObject(rec + mapOf("section" to JsonPrimitive(section), "entry" to JsonPrimitive(entry)) +
        (if (rec["key"] == null) mapOf("key" to JsonPrimitive("${rec.str("folder") ?: ""}/${rec.str("title") ?: ""}")) else emptyMap())))
    val media = rec["media"] as? JsonObject
    val dir = TitleList.mediaDir(section, entry)
    val phoneFiles = media?.strings("phone_files") ?: emptyList()
    val pack = media?.str("phone")
    /** The phone-size picture: its own file (a title added later), else its place in the letter's bundle. */
    fun picture(kind: String): String? = when {
        "$kind-phone.jpg" in phoneFiles -> "$dir/$kind-phone.jpg"
        pack != null && media.str(kind) != null ->
            if (TitleList.ACORN_SECTIONS.any { it.first == section }) "$section/$entry/$kind-phone.jpg" else "media/$section/$entry/$kind.jpg"
        else -> null
    }
    val w = rec["whd"] as? JsonObject
    val update = (w?.get("update") as? JsonObject)?.let { u ->
        val slaves = (u["slaves"] as? JsonArray)?.mapNotNull { it as? JsonObject } ?: emptyList()
        u.str("adf")?.let { adf ->
            CatalogTitle.Whd.Update(adf, slaves.joinToString("; ") { s -> "${s.str("slave") ?: "?"}: ${s.str("from") ?: "?"} -> ${s.str("to") ?: "?"}" })
        }
    }
    val manual = rec["manual"] as? JsonObject
    return base.copy(
        whd = base.whd?.copy(update = update),
        cover = picture("cover"), shot = picture("shot"),
        machine = rec.str("machine"), warn = rec.str("warn"),
        manualUrl = manual?.str("url"), manualLabel = manual?.str("label")?.ifEmpty { null },
        pack = pack, libLetter = letter, libRev = rev, record = rec,
    )
}
