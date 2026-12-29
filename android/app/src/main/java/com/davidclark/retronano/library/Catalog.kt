package com.davidclark.retronano.library

import com.davidclark.retronano.play.PlayTitle
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.booleanOrNull
import kotlinx.serialization.json.intOrNull
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import java.io.File
import java.io.RandomAccessFile

/* The phone data's lists (docs/phone-data-format.md). Port of ios/RetroNano Library/Catalog.swift. */

private fun JsonObject.str(k: String) = (this[k] as? JsonPrimitive)?.takeIf { it.isString }?.content
private fun JsonObject.int(k: String) = (this[k] as? JsonPrimitive)?.intOrNull
private fun JsonObject.bool(k: String) = (this[k] as? JsonPrimitive)?.booleanOrNull
private fun JsonObject.strings(k: String) = (this[k] as? JsonArray)?.mapNotNull { (it as? JsonPrimitive)?.content }
private fun JsonObject.intMap(k: String) = (this[k] as? JsonObject)?.mapNotNull { (key, v) ->
    (v as? JsonPrimitive)?.intOrNull?.let { key to it }
}?.toMap()

/** `catalog/index.json`. */
data class CatalogIndex(
    val format: Int,
    val system: String?,
    val host: String?,
    val sections: List<Section>,
    val profiles: List<String>?,
    /** Play WHDLoad's machine: the hard-disk Workbench and the launch floppy. */
    val whd: WhdMachine?,
) {
    data class Section(val id: String, val name: String, val count: Int, val file: String)
    data class WhdMachine(val workbench: String, val profile: String, val options: Map<String, Int>?, val hdd: List<String>,
                          val adf: String)

    companion object {
        fun parse(text: String): CatalogIndex {
            val o = Json.parseToJsonElement(text).jsonObject
            val secs = (o["sections"] as? JsonArray ?: JsonArray(emptyList())).map { e ->
                val s = e.jsonObject
                Section(s.str("id") ?: error("section without id"), s.str("name") ?: s.str("id")!!, s.int("count") ?: 0,
                    s.str("file") ?: error("section without file"))
            }
            val whd = (o["whd"] as? JsonObject)?.let { w ->
                WhdMachine(w.str("workbench") ?: "", w.str("profile") ?: "A1200", w.intMap("options"),
                    w.strings("hdd") ?: emptyList(), w.str("adf") ?: "Launcher/whdlaunch.adf")
            }
            return CatalogIndex(o.int("format") ?: 1, o.str("system"), o.str("host"), secs, o.strings("profiles"), whd)
        }
    }
}

/** One title of `catalog/<section>.json`. */
data class CatalogTitle(
    val key: String,
    val title: String,
    val section: String,
    val entry: Int? = null,
    val folder: String? = null,
    val lang: String? = null,
    val aga: Boolean? = null,
    val profile: String? = null,
    val kickstart: String? = null,
    val disks: List<Disk>? = null,
    val hdd: List<String>? = null,
    val options: Map<String, Int>? = null,
    val unsupported: String? = null,
    val about: String? = null,
    val description: String? = null,
    val year: String? = null,
    val publisher: String? = null,
    val developer: String? = null,
    val added: Boolean? = null,
    val system: Boolean? = null,
    val whd: Whd? = null,
    val cover: String? = null,
    val shot: String? = null,
    /** The machine chosen for it, shared by every device (the list's "machine"); null = its own. */
    val machine: String? = null,
    /** A note shown on its page (the list's "warn"). */
    val warn: String? = null,
    val manualUrl: String? = null,
    val manualLabel: String? = null,
    /** The phone pictures' bundle on the card (`packs/<section>/<L>.pack`), if its pictures are in one. */
    val pack: String? = null,
    /** Where it is in the list and the rev it was read at: a change goes back with them (lib put). */
    val libLetter: String? = null,
    val libRev: Int? = null,
    /** The record as the list has it, to change and put back. */
    val record: JsonObject? = null,
) {
    data class Disk(val label: String, val path: String)

    data class Whd(val title: String?, val dir: String?, val launch: List<Launch>?,
                   /** A newer slave: its update floppy on the card and "slave: old -> new" (phone data `update`). */
                   val update: Update? = null,
                   /** The title's own disks and machine letters, for one that isn't on the games disk (the demos). */
                   val hdd: List<String>? = null, val options: Map<String, Int>? = null) {
        fun disks(m: CatalogIndex.WhdMachine) = hdd?.takeIf { it.isNotEmpty() } ?: m.hdd
        fun letters(m: CatalogIndex.WhdMachine) = (m.options ?: emptyMap()) + (options ?: emptyMap())

        data class Update(val adf: String, val text: String)

        data class Launch(val label: String?, val slave: String?, val args: List<String>?,
                          /** The Pico's ready-made `whd "DH1:<dir>" "<slave>" ...` line. */
                          val command: String?)

        /** The start's whd command: the catalogue's, or made here as `tools/whdlaunch.py` `pico_command()` does. */
        fun command(x: Launch): String? {
            x.command?.let { return it }
            val dir = dir ?: return null
            val slave = x.slave ?: return null
            fun q(s: String) = "\"" + s.replace("\\", "\\\\").replace("\"", "\\\"") + "\""
            val plain = (x.args ?: emptyList()).map { a ->
                if (a.isNotEmpty() && a.none { it.isWhitespace() || it == '"' || it == '\\' }) a else q(a)
            }
            return (listOf("whd", q("DH1:$dir"), q(slave)) + plain).joinToString(" ")
        }

        companion object {
            fun parse(w: JsonObject) = Whd(w.str("title"), w.str("dir"), (w["launch"] as? JsonArray)?.map { e ->
                val x = e.jsonObject
                Launch(x.str("label"), x.str("slave"), x.strings("args"), x.str("command"))
            }, (w["update"] as? JsonObject)?.let { u -> u.str("adf")?.let { Update(it, u.str("text") ?: "") } },
                w.strings("hdd"), w.intMap("options"))
        }
    }

    val id get() = "$section/$key"
    val isWorkbench get() = system == true || section == "workbench"
    /** PLAY / BOOT only for something it can boot: floppy disks, its own hard disk, or a Workbench (as the web launcher
     *  and the screens). A WHDLoad-only title ("disks": []) has Play WHDLoad only: PLAY booted an empty A500 to the
     *  Kickstart screen (Steve's "Dizzy: Spellbound", 2026-12-18). */
    val canPlay get() = isWorkbench || !disks.isNullOrEmpty() || !hdd.isNullOrEmpty()

    /** The machine it plays on: the one chosen for it, else its own, else by chipset (server.py profile_of). */
    val machineName: String get() = if (isWorkbench) profile ?: "A500" else machine ?: profile ?: if (aga == true) "A1200" else "A500"

    /** What Play needs. */
    fun playTitle() = PlayTitle(title = title, section = section, entry = entry, profile = machineName, aga = aga ?: false,
        options = options ?: emptyMap(), disks = (disks ?: emptyList()).map { it.path }, hdd = hdd ?: emptyList(),
        unsupported = unsupported)

    /** Play WHDLoad for one of the title's starts: the WHDLoad machine and disks, the launch floppy in DF0 after the
     *  Pico's `whd` command has written the start line, and the game's own pad mapping (as the screens). */
    /** Update slave: the WHDLoad machine with the update floppy in DF0. At boot it keeps the old slave as .old, copies
     *  the new one into the game's drawer on DH1 and starts the game (tools/whdupdate.py), as the screens do. */
    fun whdUpdatePlayTitle(m: CatalogIndex.WhdMachine): PlayTitle? {
        val w = whd ?: return null
        val u = w.update ?: return null
        // writable (P 0): the Amiga writes "done" on the floppy when the copy worked (UpdateFloppy)
        return PlayTitle(title = "$title (slave update)", section = section, entry = entry, profile = m.profile, aga = true,
            options = w.letters(m) + ("P" to 0), disks = listOf(u.adf), hdd = w.disks(m), save = false)
    }

    fun whdPlayTitle(launch: Whd.Launch, m: CatalogIndex.WhdMachine): PlayTitle? {
        val w = whd ?: return null
        val cmd = w.command(launch) ?: return null
        if (!cmd.startsWith("whd ")) return null
        return PlayTitle(title = "$title (WHDLoad)", section = section, entry = entry, profile = m.profile, aga = true,
            options = w.letters(m), disks = listOf(m.adf), hdd = w.disks(m), prep = listOf("eject 0", cmd))
    }

    val subtitle: String
        get() = if (isWorkbench) listOfNotNull(profile, kickstart?.let { "Kickstart $it" }).joinToString(" · ")
        else listOfNotNull(developer, year).filter { it.isNotEmpty() }.joinToString(", ")

    companion object {
        fun parse(o: JsonObject): CatalogTitle {
            val hdd: List<String>? = when (val h = o["hdd"]) {
                is JsonPrimitive -> if (h.isString) listOf(h.content) else null   // one path or a list (workbench.json)
                is JsonArray -> h.mapNotNull { (it as? JsonPrimitive)?.content }
                else -> null
            }
            val year = (o["year"] as? JsonPrimitive)?.let { if (it.isString) it.content else it.intOrNull?.toString() }
            return CatalogTitle(
                key = o.str("key") ?: error("title without key"), title = o.str("title") ?: error("title without title"),
                section = o.str("section") ?: error("title without section"), entry = o.int("entry"),
                folder = o.str("folder"), lang = o.str("lang"), aga = o.bool("aga"), profile = o.str("profile"),
                kickstart = o.str("kickstart"),
                disks = (o["disks"] as? JsonArray)?.map { e ->
                    val d = e.jsonObject; Disk(d.str("label") ?: "", d.str("path") ?: "")
                },
                hdd = hdd, options = o.intMap("options"), unsupported = o.str("unsupported"), about = o.str("about"),
                description = o.str("description"), year = year, publisher = o.str("publisher"),
                developer = o.str("developer"), added = o.bool("added"), system = o.bool("system"),
                whd = (o["whd"] as? JsonObject)?.let { Whd.parse(it) }, cover = o.str("cover"), shot = o.str("shot"),
            )
        }

        /** A section file: {"titles": [...]}. */
        fun parseFile(text: String): List<CatalogTitle> =
            (Json.parseToJsonElement(text).jsonObject["titles"] as? JsonArray ?: JsonArray(emptyList()))
                .map { parse(it.jsonObject) }

        fun parseElement(e: JsonElement) = parse(e.jsonObject)
    }
}

/**
 * A picture bundle (docs/phone-data-format.md, format 2): b"RNPACK1\n", a 4-byte big-endian header length, the
 * header JSON {"files": {"<path>": [offset, size]}}, then the files; offsets count from the end of the header.
 */
object PicturePack {
    val magic = "RNPACK1\n".toByteArray(Charsets.US_ASCII)

    data class Entry(val offset: Long, val size: Int)
    data class Index(val dataStart: Long, val files: Map<String, Entry>)

    class PackError(message: String) : Exception(message)

    fun readIndex(file: File): Index {
        RandomAccessFile(file, "r").use { f ->
            val head = ByteArray(magic.size + 4)
            if (f.read(head) != head.size || !head.copyOf(magic.size).contentEquals(magic)) throw PackError("not a bundle")
            var len = 0
            for (i in magic.size until head.size) len = (len shl 8) or (head[i].toInt() and 0xff)
            if (len <= 0 || len >= 64 shl 20) throw PackError("bad header")
            val json = ByteArray(len)
            f.readFully(json)
            val files = mutableMapOf<String, Entry>()
            val o = Json.parseToJsonElement(String(json, Charsets.UTF_8)).jsonObject["files"]?.jsonObject
                ?: throw PackError("bad header")
            for ((name, v) in o) {
                val a = v.jsonArray
                if (a.size == 2) files[name] = Entry((a[0] as JsonPrimitive).content.toLong(), (a[1] as JsonPrimitive).content.toInt())
            }
            return Index((magic.size + 4 + len).toLong(), files)
        }
    }

    fun read(file: File, at: Long, size: Int): ByteArray? = try {
        RandomAccessFile(file, "r").use { f ->
            f.seek(at)
            ByteArray(size).also { f.readFully(it) }
        }
    } catch (_: Exception) {
        null
    }
}
