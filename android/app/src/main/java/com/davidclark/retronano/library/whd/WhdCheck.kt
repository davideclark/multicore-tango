package com.davidclark.retronano.library.whd

import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import java.security.MessageDigest

/**
 * The quick WHDLoad slave update check from whdload.de's list of its last 500 changes
 * (docs/whdload-update-check-design-2026-12-11.md). Port of tools/whdcheck.py with the parts of tools/whdslave.py
 * and tools/whdupdate.py it uses; tests/whdcheck checks that both give the same.
 */
object WhdCheck {
    const val CHANGES = "https://whdload.de/new500.html"
    /** [folder]: "games" or "demos", whdload.de's two folders. */
    fun installUrl(pkg: String, folder: String = "games") = "https://whdload.de/$folder/$pkg.lha"
    const val VOLUME = "WHDLAUNCH"
    const val DONE_FILE = "done"
    const val REPORTS_FILE = "reports"

    // ------------------------------------------------------------------ the change list
    private val LINE = Regex("""(\d{4}-\d\d-\d\d) [^<]*<a href="(games|demos)/([^"/]+)\.lha"""", RegexOption.IGNORE_CASE)
    private val DATE = Regex("""<LI>(\d{4}-\d\d-\d\d) """, RegexOption.IGNORE_CASE)

    data class Changes(val lines: List<Pair<String, String>>, val oldest: String?)

    /** The lines of one folder (date, package), newest first, and the oldest date on the page (any line). */
    fun changes(page: ByteArray, folder: String = "games"): Changes {
        val text = String(page, Charsets.UTF_8)
        return Changes(LINE.findAll(text).filter { it.groupValues[2].equals(folder, ignoreCase = true) }
            .map { it.groupValues[1] to it.groupValues[3] }.toList(),
            DATE.findAll(text).map { it.groupValues[1] }.minOrNull())
    }

    // ------------------------------------------------------------------ a slave's header (tools/whdslave.py)
    data class SlaveInfo(val version: Int, val currentDir: String, val info: String, val sha256: String)

    private fun be32(b: ByteArray, at: Int) = ((b[at].toLong() and 0xFF) shl 24) or ((b[at + 1].toLong() and 0xFF) shl 16) or
        ((b[at + 2].toLong() and 0xFF) shl 8) or (b[at + 3].toLong() and 0xFF)
    private fun be16(b: ByteArray, at: Int) = ((b[at].toInt() and 0xFF) shl 8) or (b[at + 1].toInt() and 0xFF)

    private fun code(b: ByteArray): ByteArray {
        if (be32(b, 0) != 0x3F3L) throw IllegalArgumentException("not an Amiga executable")
        var at = 4
        while (be32(b, at) != 0L) at += 4 + 4 * be32(b, at).toInt()
        at += 4
        val first = be32(b, at + 4).toInt()
        val last = be32(b, at + 8).toInt()
        at += 12 + 4 * (last - first + 1)
        while (at < b.size) {
            val kind = be32(b, at) and 0x3FFFFFFF
            val size = be32(b, at + 4).toInt() * 4
            if (kind == 0x3E9L) return b.copyOfRange(at + 8, at + 8 + size)
            throw IllegalArgumentException("first hunk is not code")
        }
        throw IllegalArgumentException("no code hunk")
    }

    private fun cstr(c: ByteArray, rptr: Int): String {
        if (rptr == 0 || rptr >= c.size) return ""
        var end = rptr
        while (end < c.size && c[end] != 0.toByte()) end++
        return String(c, rptr, end - rptr, Charsets.ISO_8859_1)
    }

    fun sha256(b: ByteArray): String = MessageDigest.getInstance("SHA-256").digest(b).joinToString("") { "%02x".format(it) }

    fun slaveInfo(b: ByteArray): SlaveInfo {
        val c = code(b)
        if (String(c, 4, 8, Charsets.ISO_8859_1) != "WHDLOADS") throw IllegalArgumentException("not a WHDLoad slave")
        val version = be16(c, 12)
        val info = if (version >= 10) cstr(c, be16(c, 40)) else ""
        return SlaveInfo(version, cstr(c, be16(c, 26)), info, sha256(b))
    }

    /** The slave's own version line ("Version 1.3 (2017-12-24)"), "" if it has none. */
    fun release(i: SlaveInfo): String {
        for (line in i.info.replace("\r", "\n").replace("ÿ", "\n").split("\n")) {
            if ("version" in line.lowercase()) return line.trim()
        }
        return ""
    }

    // ------------------------------------------------------------------ which release is newer (tools/whdupdate.py)
    private val VER = Regex("""version\s+(\d+(?:\.\d+)*)([a-z]?)""", RegexOption.IGNORE_CASE)
    private val YEAR = Regex("""(?<!\d)(19[89]\d|20[0-4]\d)(?!\d)""")
    private val YEAR2 = Regex("""\d{1,2}[-./][a-zà-ÿ]{3,5}\.?[-./](\d\d)(?!\d)""", RegexOption.IGNORE_CASE)

    private data class Parsed(val v: List<Int>?, val s: String, val y: Int?)

    private fun parse(release: String): Parsed {
        val m = VER.find(release)
        val y = YEAR.find(release)?.groupValues?.get(1)?.toInt()
            ?: YEAR2.find(release)?.groupValues?.get(1)?.toInt()?.let { it + if (it > 80) 1900 else 2000 }
        return Parsed(m?.groupValues?.get(1)?.split(".")?.map { it.toInt() }, m?.groupValues?.get(2)?.lowercase() ?: "", y)
    }

    private fun cmp(a: List<Int>, b: List<Int>): Int {
        for (i in 0 until minOf(a.size, b.size)) if (a[i] != b[i]) return a[i].compareTo(b[i])
        return a.size.compareTo(b.size)
    }

    /** Is [new] later than [old]? true, false, or null when it cannot be told. */
    fun newer(old: String, new: String): Boolean? {
        val o = parse(old)
        val n = parse(new)
        if (n.v == null) return if (o.v == null) null else false
        if (o.v == null) return true
        val c = cmp(n.v, o.v).takeIf { it != 0 } ?: n.s.compareTo(o.s)
        if (c != 0) return c > 0
        return if (n.y != null && o.y != null && n.y != o.y) n.y > o.y else null
    }

    // ------------------------------------------------------------------ the offer for one record
    data class Update(val slave: String, val from: String, val to: String, val ok: Boolean, val why: String,
                      val sha256: String, val data: ByteArray, val readme: ByteArray?)

    /** {slave name lower case: (name, bytes, ReadMe or null)}: the slaves one folder down in an unpacked install. */
    fun slavesOf(files: Map<String, ByteArray>): Map<String, Triple<String, ByteArray, ByteArray?>> {
        val out = LinkedHashMap<String, Triple<String, ByteArray, ByteArray?>>()
        for ((path, data) in files) {
            val parts = path.split("/")
            if (parts.size <= 2 && parts.last().lowercase().endsWith(".slave")) {
                val folder = parts.dropLast(1).joinToString("/")
                val readme = files[(if (folder.isNotEmpty()) "$folder/" else "") + "ReadMe"]
                out.getOrPut(parts.last().lowercase()) { Triple(parts.last(), data, readme) }
            }
        }
        return out
    }

    private fun JsonObject.s(k: String) = (this[k] as? JsonPrimitive)?.takeIf { it.isString }?.content

    /** The updates [rec]'s game gets from an install: one per slave that differs from the one on games.hdf (or the
     *  one it was last updated to). */
    fun offer(rec: JsonObject, files: Map<String, ByteArray>): List<Update> {
        val w = rec["whd"] as? JsonObject ?: return emptyList()
        val done = (w["updated"] as? JsonArray).orEmpty().mapNotNull { it as? JsonObject }
            .associate { (it.s("slave") ?: "").lowercase() to it.s("to") }
        val new = slavesOf(files)
        val ours = w["slaves"] as? JsonObject ?: return emptyList()
        val out = ArrayList<Update>()
        for ((name, curEl) in ours) {
            val cur = curEl as? JsonObject ?: continue
            val src = new[name.lowercase()] ?: if (ours.size == 1 && new.size == 1) new.values.first() else null
            if (src == null) continue
            val i = slaveInfo(src.second)
            val rel = release(i)
            if (i.sha256 == cur.s("sha256") || done[name.lowercase()] == rel) continue
            val have = done[name.lowercase()]?.takeIf { it.isNotEmpty() } ?: cur.s("release")?.takeIf { it.isNotEmpty() } ?: ""
            val later = newer(have, rel)
            if (later == false) continue
            val curDir = cur.s("dir") ?: ""
            val why = when {
                !i.currentDir.equals(curDir, ignoreCase = true) ->
                    "the new slave wants its data in '${i.currentDir.ifEmpty { "(the drawer)" }}', " +
                        "the installed one in '${curDir.ifEmpty { "(the drawer)" }}'"
                later == null -> "cannot tell from the version lines which one is newer"
                else -> ""
            }
            out += Update(name, have.ifEmpty { "older version" }, rel.ifEmpty { "?" }, why.isEmpty(), why, i.sha256,
                src.second, src.third)
        }
        return out
    }

    // ------------------------------------------------------------------ the update floppy (tools/whdupdate.py)
    fun diskPath(section: String, entry: Int) = "Launcher/whdupdate/$section-${"%04d".format(entry)}.adf"

    fun script(directory: String, updates: List<Update>, start: Pair<String, List<String>>?): ByteArray {
        fun q(s: String) = "\"$s\""
        val lines = arrayListOf("; NanoMig: WHDLoad slave update, made by the web launcher (tools/whdupdate.py)", "FailAt 21",
            "cd ${q("DH1:$directory")}", "Echo ${q("Updating the WHDLoad slave in DH1:$directory ...")}")
        for (u in updates) {
            val s = u.slave
            lines += listOf("If NOT EXISTS ${q("$s.old")}", "  Copy ${q(s)} ${q("$s.old")} CLONE QUIET", "EndIf",
                "Copy ${q("WHDLAUNCH:new/$s")} ${q(s)} CLONE QUIET",
                "If WARN", "  Echo ${q("*** $s could not be copied: the update did not work ***")}",
                "  Echo ${q("(the old slave is $s.old)")}", "  Wait 60", "  Quit", "EndIf",
                "Echo ${q("$s: ${u.from} -> ${u.to}")}")
        }
        if (updates.any { it.readme != null }) lines += "Copy \"WHDLAUNCH:new/ReadMe\" \"ReadMe\" QUIET"
        val done = updates.joinToString("; ") { "${it.slave}: ${it.from} -> ${it.to}" }.replace("\"", "'")
        lines += "Echo >$VOLUME:$DONE_FILE ${q(done)}"
        lines += listOf("Echo \"Done. The old slave is kept as .old in the drawer.\"", "Wait 4")
        if (start != null) lines += "WHDLoad SLAVE=${q(start.first)}" + start.second.joinToString("") { " $it" }
        return latin1(lines.joinToString("\n") + "\n")
    }

    /** As Python's .encode("latin-1", "replace"): a character outside Latin-1 becomes '?'. */
    private fun latin1(s: String) = ByteArray(s.length) { i -> s[i].code.let { if (it < 256) it.toByte() else '?'.code.toByte() } }

    fun disk(directory: String, updates: List<Update>, start: Pair<String, List<String>>?): ByteArray {
        val files = arrayListOf("launch" to script(directory, updates, start),
            REPORTS_FILE to latin1("This floppy records a finished update in the file 'done' (tools/whdupdate.py).\n"))
        for (u in updates) files += "new/${u.slave}" to u.data
        updates.firstOrNull { it.readme != null }?.let { files += "new/ReadMe" to it.readme!! }
        return Ofs.make(VOLUME, files)
    }

    // ------------------------------------------------------------------ the whole check
    data class Rec(val section: String, val letter: String, val entry: Int, val rev: Int, val record: JsonObject)
    data class Offer(val rec: Rec, val newRecord: JsonObject, val floppy: ByteArray, val text: String)
    class TooOld(message: String) : Exception(message)

    /** [records] of the list, [checked] its system.json whdload.checked, [page] the change list, [get] a download.
     *  Returns the new checked date and the offers. */
    suspend fun plan(records: List<Rec>, checked: String, page: ByteArray, get: suspend (String) -> ByteArray,
                     say: (String) -> Unit = {}): Pair<String, List<Offer>> {
        val (games, oldest) = changes(page)
        val lines = games.map { Triple(it.first, "games", it.second) } +
            changes(page, "demos").lines.map { Triple(it.first, "demos", it.second) }
        if (oldest != null && oldest > checked) {
            throw TooOld("whdload.de's list of changes only goes back to $oldest, the last check was $checked: " +
                "use the full check (tools/refresh_whdload_installs.py on the PC)")
        }
        val byPkg = LinkedHashMap<String, MutableList<Rec>>()
        for (r in records) {
            val w = r.record["whd"] as? JsonObject ?: continue
            // a demo's record names whdload.de's package ("site": LSD_JesusOnEs); without it there is nothing to compare
            val name = (if (r.section == "demos") w.s("site") else w.s("title")) ?: continue
            if ((w["slaves"] as? JsonObject).isNullOrEmpty() || (w["launch"] as? JsonArray).isNullOrEmpty()) continue
            byPkg.getOrPut((if (r.section == "demos") "demos/" else "games/") + name.lowercase()) { ArrayList() } += r
        }
        val wanted = ArrayList<Pair<String, String>>()           // folder, package
        for ((date, folder, pkg) in lines) {
            if (date >= checked && "$folder/${pkg.lowercase()}" in byPkg &&
                wanted.none { it.first == folder && it.second.equals(pkg, ignoreCase = true) }) wanted += folder to pkg
        }
        say("${lines.size} changes on whdload.de's list; ${wanted.size} since $checked for titles in the list" +
            if (wanted.isNotEmpty()) ": " + wanted.joinToString(", ") { it.second } else "")
        val out = ArrayList<Offer>()
        for ((folder, pkg) in wanted) {
            val files = Lha.unpack(get(installUrl(pkg, folder)))
            for (r in byPkg.getValue("$folder/${pkg.lowercase()}")) {
                val all = offer(r.record, files)
                for (u in all) if (!u.ok) say("  $pkg: ${u.slave} ${u.to} not offered: ${u.why}")
                val ups = all.filter { it.ok }
                if (ups.isEmpty()) continue
                val w = r.record["whd"] as JsonObject
                val x = (w["launch"] as JsonArray)[0] as JsonObject
                val args = (x["args"] as? JsonArray).orEmpty().mapNotNull { (it as? JsonPrimitive)?.content }
                val dir = w.s("dir") ?: continue
                val adf = disk(dir, ups, (x.s("slave") ?: "") to args)
                val update = JsonObject(mapOf("adf" to JsonPrimitive(diskPath(r.section, r.entry)),
                    "slaves" to JsonArray(ups.map { u -> JsonObject(mapOf("slave" to JsonPrimitive(u.slave),
                        "from" to JsonPrimitive(u.from), "to" to JsonPrimitive(u.to))) })))
                val nw = JsonObject(w + ("update" to update))
                val text = "$dir (${r.record.s("title")}): " + ups.joinToString(", ") { "${it.slave} ${it.from} -> ${it.to}" }
                out += Offer(r, JsonObject(r.record + ("whd" to nw)), adf, text)
            }
        }
        val newest = lines.maxOfOrNull { it.first } ?: checked
        return maxOf(newest, checked) to out
    }
}
