package com.davidclark.retronano.library

import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive

private fun p(s: String) = JsonPrimitive(s)
private fun p(n: Int) = JsonPrimitive(n)
private fun ByteArray.u(i: Int) = this[i].toInt() and 0xFF

/** The disk collection BEEB.MMB: parts of 511 disks, each an 8 KB table and the disks (the web launcher's mmb.py, adddisk.py). */
interface Mmb {
    val size: Long
    fun read(at: Long, n: Int): ByteArray
    fun write(at: Long, data: ByteArray)
}

class DiskProblem(message: String) : IllegalStateException(message)

/** DFS disk images: what is on one, how it starts, and which slot of the collection it can have. No network in here. */
object AcornDisk {
    const val DISK = 200 * 1024
    const val PART = 0x2000L + 511L * DISK
    private const val TRACK = 2560
    private val FREE = setOf(0xF0, 0xFF)
    private val FORMATTED = setOf(0x00, 0x0F)

    class File(val name: String, val size: Int, val load: Int, val exec: Int, val at: Int, val basic: Boolean)
    class Catalogue(val title: String, val opt: Int, val files: List<File>)
    /** One side in its slot; [first]/[second]: the other side's number. */
    class Side(val n: Int, val name: String, val bytes: ByteArray, val first: Int? = null, val second: Int? = null) {
        val catalogue = catalogue(bytes)
    }

    // ---- the image
    fun catalogue(side: ByteArray): Catalogue {
        val none = Catalogue("", 0, emptyList())
        if (side.size < 512) return none
        val count = side.u(256 + 5)
        if (count and 7 != 0 || count > 31 * 8) return none
        val files = (0 until count / 8).map { i ->
            val n = 8 + 8 * i
            val d = 256 + 8 + 8 * i
            val hi = side.u(d + 6)
            val name = String(CharArray(7) { (side.u(n + it) and 0x7F).toChar() }).trimEnd { it.isWhitespace() || it in '\u001c'..'\u001f' }
            val at = (side.u(d + 7) or ((hi and 3) shl 8)) * 256
            val basic = at + 4 <= side.size && side.u(at) == 0x0D && side.u(at + 1) < 0x80 && side.u(at + 3) >= 4
            File("${(side.u(n + 7) and 0x7F).toChar()}.$name", side.u(d + 4) or (side.u(d + 5) shl 8) or ((hi shr 4 and 3) shl 16),
                side.u(d) or (side.u(d + 1) shl 8), side.u(d + 2) or (side.u(d + 3) shl 8), at, basic)
        }
        val title = String(CharArray(12) { (side.u(if (it < 8) it else 256 + it - 8) and 0x7F).toChar() }).substringBefore('\u0000').trim()
        return Catalogue(title, side.u(256 + 6) shr 4 and 3, files)
    }

    /** The side(s) of an .ssd or .dsd, each padded to a whole disk. */
    fun sides(file: String, data: ByteArray): List<ByteArray> {
        val out = when (file.substringAfterLast('.', "").lowercase()) {
            "ssd" -> {
                if (data.size > DISK) throw DiskProblem("$file: ${data.size} bytes, more than a disk holds ($DISK)")
                listOf(data.copyOf(DISK))
            }
            "dsd" -> {
                if (data.size > 2 * DISK) throw DiskProblem("$file: ${data.size} bytes, more than two sides hold")
                val s = List(2) { ByteArray(DISK) }
                for (at in data.indices step TRACK) {
                    val t = at / TRACK
                    data.copyInto(s[t % 2], t / 2 * TRACK, at, minOf(data.size, at + TRACK))
                }
                s
            }
            else -> throw DiskProblem("$file: not an .ssd or .dsd")
        }
        if (catalogue(out[0]).files.isEmpty() && (0 until 512).none { out[0][it].toInt() != 0 }) throw DiskProblem("$file: no DFS catalogue on it")
        return out
    }

    fun clean(name: String) = name.replace(Regex("[^ -~]"), "").trim().replace(Regex(" +"), " ")

    /** The disk's own title, else the file's name. */
    fun defaultName(file: String, side: ByteArray) = clean(catalogue(side).title.ifEmpty { file.substringAfterLast('/').substringBeforeLast('.') })

    // ---- the slots
    fun entryAt(n: Int) = n / 511 * PART + 16 + 16 * (n % 511)
    fun diskAt(n: Int) = n / 511 * PART + 0x2000 + n % 511 * DISK.toLong()
    fun entry(name: String) = name.toByteArray(Charsets.ISO_8859_1).copyOf(12) + byteArrayOf(0, 0, 0, 0x0F)
    /** Only whole parts: a slot must lie inside the file. */
    fun tables(m: Mmb) = (0 until minOf(16, (m.size / PART).toInt())).map { m.read(it * PART, 0x2000) }
    private fun state(tabs: List<ByteArray>, n: Int) = tabs[n / 511].u(16 + 16 * (n % 511) + 15)

    /** The first free slot, or pair of slots: Beeb and Master below 511, Electron from 511 on. A pair only where MMFS's rule for
     *  the second side holds. */
    fun choose(tabs: List<ByteArray>, count: Int, electron: Boolean, taken: Set<Int>): Int {
        val total = tabs.size * 511
        val lo = if (electron) 511 else 1
        val hi = if (electron) total else minOf(511, total)
        for (n in lo..hi - count) {
            if ((0 until count).any { state(tabs, n + it) !in FREE || n + it in taken }) continue
            if (count == 2 && (n !in 20..766 || n in 299..352)) continue
            return n
        }
        throw DiskProblem("no ${if (count == 2) "pair of free slots" else "free slot"} for the ${if (electron) "Electron" else "BBC Micro"}")
    }

    fun plan(file: String, data: ByteArray, electron: Boolean, name: String?, tabs: List<ByteArray>, taken: Set<Int>): List<Side> {
        val s = sides(file, data)
        val nm = name?.let { clean(it) }?.ifEmpty { null } ?: defaultName(file, s[0])
        if (nm.isEmpty()) throw DiskProblem("the disk needs a name")
        val n = choose(tabs, s.size, electron, taken)
        return if (s.size == 1) listOf(Side(n, nm.take(12), s[0]))
        else listOf(Side(n, nm.take(11) + "0", s[0], second = n + 1), Side(n + 1, nm.take(11) + "1", s[1], first = n))
    }

    /** Onto the card: the disk, read back and compared, and only then its line in the catalogue. */
    fun put(m: Mmb, sides: List<Side>, say: (String) -> Unit) {
        for (s in sides) {
            if (m.read(entryAt(s.n), 16).u(15) !in FREE) throw DiskProblem("slot ${s.n} on the card is no longer free")
            say("Writing disk ${s.n} (${s.name}) to the card")
            m.write(diskAt(s.n), s.bytes)
            say("Checking disk ${s.n}")
            if (!m.read(diskAt(s.n), DISK).contentEquals(s.bytes)) throw DiskProblem("disk ${s.n} reads back different from the card")
            m.write(entryAt(s.n), entry(s.name))
        }
    }

    fun isThere(m: Mmb, n: Int) = m.read(entryAt(n), 16).u(15) in FORMATTED

    // ---- its records (records.py)
    private fun typed(commands: List<String>) = commands.joinToString(":") { if (it.startsWith("*")) "OS.\"${it.drop(1)}\"" else it }

    private fun insert(s: Side): List<String> =
        if (s.first != null) listOf("*DIN 0 ${s.first}", "*DIN 2 ${s.n}", "*DRIVE 2")
        else listOfNotNull("*DIN 0 ${s.n}", s.second?.let { "*DIN 2 $it" })

    /** "start", and "start_electron" where that differs. */
    fun starts(s: Side): Map<String, JsonElement> {
        fun one(lines: List<String>, shift: Boolean) =
            JsonObject(mapOf<String, JsonElement>("type" to JsonArray(listOf(p(typed(lines))))) + if (shift) mapOf("shift" to JsonPrimitive(true)) else emptyMap())
        val c = s.catalogue
        val ins = insert(s)
        if (c.opt == 0 || s.first != null)
            return mapOf("start" to one(ins + if (c.files.any { it.name.uppercase() == "$.!BOOT" }) "*EXEC !BOOT" else "*CAT", false))
        return mapOf("start" to one(ins, true),
            "start_electron" to one(ins + listOf("*LOAD !BOOT", "*RUN !BOOT", "*EXEC !BOOT")[c.opt - 1], false))
    }

    /** What a `disks` record has beside the usual fields. */
    fun fields(s: Side): Map<String, JsonElement> = buildMap {
        put("name", p(s.name)); put("opt", p(s.catalogue.opt))
        s.first?.let { put("first", p(it)) }
        s.second?.let { put("second", p(it)) }
        put("insert", p(typed(insert(s)))); put("drive", p(if (s.first == null) 0 else 2))
        put("files", JsonArray(s.catalogue.files.map { f ->
            JsonArray(listOf(p(f.name), p(f.size), p(f.load), p(f.exec), p(if (f.basic) 1 else 0)))
        }))
        putAll(starts(s))
    }

    /** The letter file of a disk is its hundreds: 360 -> 3, 1022 -> A. */
    fun diskFolder(n: Int) = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ"[n / 100].toString()

    // ---- its instructions: text files, and what its BASIC programs print (instructions.py, for a disk with one title)
    private val I = RegexOption.IGNORE_CASE
    private val TEXT_NAME = Regex("INST|README|READ_ME|HELP|DOC|NOTES|RULES|INFO|MANUAL", I)
    private val ABOUT = listOf("\\b(aim|object|objective) (of|is)\\b", "\\binstructions\\b", "\\bkeys?\\b|\\bjoysticks?\\b|\\bcursor\\b",
        "\\byou (must|have to|control|command|play|score|move|can|need|will|should)\\b", "\\byou are (a|an|the|in|on|given|required|to)\\b",
        "\\bpoints\\b|\\bbonus\\b", "\\bto (move|fire|steer|turn|jump|stop|shoot)\\b|\\b(up|left) .{0,20}\\b(down|right)\\b",
        "\\b(mission|task|quest)\\b", "\\b(this|the) (game|program)\\b", "\\bplayers?\\b", "\\bavoid|\\bcollect|\\bdestroy|\\bescape from").map { Regex(it, I) }
    private val DURING = Regex("\\bI (see|am|can't|don't)\\b|\\b(nothing happens|you (can't|cannot|see|found|died|fell|have (been|failed|won|lost|run|no))|" +
        "not enough|too dark|another g(ame|o)|well done|congratulations|exits|game over|your score|what next|are dead|is (locked|closed|open|here))\\b", I)
    private const val LIMIT = 6000

    private fun key(s: String) = s.lowercase().replace("&", " and ").replace(Regex("\\bthe\\b|\\band\\b"), "").replace(Regex("[^a-z0-9]"), "")

    private fun basicLines(d: ByteArray) = sequence {
        var at = 0
        while (at + 3 < d.size && d.u(at) == 13 && d.u(at + 1) < 0x80 && d.u(at + 3) >= 4) {
            yield(String(d, minOf(at + 4, d.size), maxOf(0, minOf(d.size, at + d.u(at + 3)) - at - 4), Charsets.ISO_8859_1))
            at += d.u(at + 3)
        }
    }

    private fun wordy(s: String): Boolean {
        val words = Regex("[A-Za-z']{2,12}").findAll(s).sumOf { it.value.length }
        return words > 0 && s.count { it.isLetter() || it == ' ' } > 0.75 * s.length && words > 0.6 * s.replace(" ", "").length
    }

    private fun explains(run: List<String>): Boolean {
        val text = run.joinToString(" ")
        return run.size >= 3 && text.length.toDouble() / run.size >= 18 && ABOUT.count { it.containsMatchIn(text) } >= 3 &&
            DURING.findAll(text).count() <= text.length / 400.0
    }

    /** Screen lines to paragraphs: a line goes on in the next unless it ends a sentence or is short. */
    private fun join(lines: List<String>): String {
        val t = StringBuilder()
        for (s in lines) {
            if (t.isNotEmpty()) t.append(if (t.last() in ".!?:" || t.length - t.lastIndexOf("\n") - 1 < 24) "\n" else " ")
            t.append(s)
        }
        return t.toString()
    }

    private fun printed(d: ByteArray): String {
        val runs = mutableListOf(mutableListOf<String>())
        var quiet = 0
        for (line in basicLines(d)) {
            val found = if (line.startsWith("\u00f4") || !('\u00f1' in line || '\u00dc' in line || "(\"" in line)) emptyList()
                else Regex("\"([^\"]*)\"").findAll(line).map { m ->
                    m.groupValues[1].map { if (it.code in 32..126) it else ' ' }.joinToString("").replace(Regex("\\s+"), " ").trim()
                }.filter { it.length >= 3 && wordy(it) }.toList()
            quiet = if (found.isNotEmpty()) 0 else quiet + 1
            if (quiet > 4 && runs.last().isNotEmpty()) runs += mutableListOf<String>()
            val before = runs.last().toSet()
            runs.last() += found.filter { it !in before }
        }
        return runs.filter { explains(it) }.joinToString("\n\n") { join(it) }
    }

    /** A text file, without printer commands and underlining; null when it isn't text. */
    private fun plain(d: ByteArray): String? {
        if (d.isEmpty() || d.count { val c = it.toInt() and 0xFF; c in 32..126 || c == 9 || c == 10 || c == 13 } < 0.97 * d.size) return null
        val out = mutableListOf<String>()
        val para = mutableListOf<String>()
        for (x in String(d, Charsets.ISO_8859_1).split(Regex("\r\n|\n\r|\r|\n")) + "") {
            val s = x.replace(Regex("\\s+"), " ").trim().replace(Regex("[-=_*]{4,}"), "").trim()
            if (s.isNotEmpty()) para += s
            else if (para.isNotEmpty()) { out += join(para); para.clear() }
        }
        return out.joinToString("\n\n")
    }

    private fun sentences(t: String) = Regex("\\b[a-z]{2,}\\b", I).findAll(t).count() >= 25 &&
        Regex("\\b(?:the|you|to|your|of|and|is|are)\\b", I).findAll(t).count() >= 4

    fun instructions(sides: List<Side>, title: String): String {
        val texts = mutableListOf<String>()
        val own = key(title)
        for (s in sides) for (f in s.catalogue.files.reversed().distinctBy { it.name }.reversed()) {
            if (f.size > 40000) continue
            val named = TEXT_NAME.containsMatchIn(f.name)
            if (!named && !f.basic) continue
            val d = s.bytes.copyOfRange(minOf(f.at, s.bytes.size), minOf(f.at + f.size, s.bytes.size))
            val text = if (f.basic) printed(d) else plain(d)
            if (text.isNullOrEmpty() || !sentences(text) || text in texts) continue
            if (named || own.length >= 5 && own in key(text.take(200))) texts += text
        }
        return texts.joinToString("\n\n").take(LIMIT)
    }
}

/** Adding a disk: the order of adddisk.py. A record marked "adding" takes the slot (another launcher then gets the next one), the
 *  disk goes in and is compared, then the finished records. Cut off, [finish] goes on from what is there. */
class AcornDiskAdder(private val list: Titles, private val mmb: Mmb, private val say: (String) -> Unit) {
    /** The card's title list, as far as adding needs it. */
    interface Titles {
        suspend fun sync()
        /** Every number with a `disks` record, those being added too. */
        fun taken(): Set<Int>
        fun disk(n: Int): JsonObject?
        /** New ([JsonObject] "entry" not in the list) or over the one read last; [TitleListWriter.Changed] when another was first. */
        suspend fun put(rec: JsonObject)
        suspend fun remove(section: String, n: Int)
        suspend fun newEntry(section: String): Int
    }

    private suspend fun <T> io(work: () -> T): T = kotlinx.coroutines.withContext(kotlinx.coroutines.Dispatchers.IO) { work() }

    /** Returns the new title's id. */
    suspend fun add(file: String, data: ByteArray, electron: Boolean, name: String?, today: String): String {
        val machine = if (electron) "electron" else "beeb"
        val mark = JsonObject(mapOf("file" to p(file), "day" to p(today)))
        list.sync()
        var sides = emptyList<AcornDisk.Side>()
        for (attempt in 1..4) {
            sides = io { AcornDisk.plan(file, data, electron, name, AcornDisk.tables(mmb), list.taken()) }
            val given = mutableListOf<Int>()
            try {
                for (s in sides) {
                    list.put(JsonObject(buildMap {
                        put("title", p(s.name)); put("entry", p(s.n)); put("section", p("disks")); put("folder", p(AcornDisk.diskFolder(s.n)))
                        put("profile", p(machine)); put("name", p(s.name)); put("added", mark); put("adding", JsonPrimitive(true))
                        s.first?.let { put("first", p(it)) }; s.second?.let { put("second", p(it)) }
                    }))
                    given += s.n
                }
                break
            } catch (e: TitleListWriter.Changed) {
                list.sync()
                for (n in given) list.remove("disks", n)
                if (attempt == 4) throw DiskProblem("another launcher keeps taking the free slots")
            }
        }
        io { AcornDisk.put(mmb, sides, say) }
        return records(sides, machine, mark)
    }

    private suspend fun records(sides: List<AcornDisk.Side>, machine: String, mark: JsonElement): String {
        say("Putting it in the title list")
        val d = sides[0]
        val title = if (sides.size == 2) d.name.dropLast(1) else d.name
        val text = try { AcornDisk.instructions(sides, title) } catch (_: Exception) { "" }     // an odd disk: then without
        val n = list.newEntry(machine)
        list.put(JsonObject(buildMap {
            put("title", p(title)); put("entry", p(n)); put("section", p(machine)); put("folder", p(TitleListWriter.folderOf(title)))
            put("profile", p(machine)); put("disk", p(d.n)); putAll(AcornDisk.starts(d))
            if (text.isNotEmpty()) put("instructions", p(text))
            put("added", mark)
        }))
        for (s in sides) list.put(JsonObject((list.disk(s.n) ?: throw DiskProblem("disk ${s.n} left the list")) - setOf("adding", "first", "second") + AcornDisk.fields(s)))
        return "$machine/$n"
    }

    /** A disk that was cut off: into the list if it is whole on the card, else its slot is given back (null). */
    suspend fun finish(numbers: List<Int>): String? {
        list.sync()
        val recs = numbers.map { list.disk(it) ?: throw DiskProblem("another launcher has dealt with it already") }
        val second = (recs[0]["second"] as? JsonPrimitive)?.content?.toIntOrNull()
        if ((second == null || second in numbers) && io { numbers.all { AcornDisk.isThere(mmb, it) } }) {
            val sides = numbers.zip(recs).map { (n, r) ->
                fun int(k: String) = (r[k] as? JsonPrimitive)?.content?.toIntOrNull()
                AcornDisk.Side(n, (r["name"] as JsonPrimitive).content, io { mmb.read(AcornDisk.diskAt(n), AcornDisk.DISK) }, int("first"), int("second"))
            }
            return records(sides, (recs[0]["profile"] as JsonPrimitive).content, recs[0]["added"] ?: JsonPrimitive(true))
        }
        for (n in numbers) list.remove("disks", n)
        return null
    }

    companion object {
        /** The disks whose adding was cut off, both sides together. */
        fun unfinished(adding: Map<Int, JsonObject>): List<List<Int>> {
            fun int(r: JsonObject, k: String) = (r[k] as? JsonPrimitive)?.content?.toIntOrNull()
            return adding.toSortedMap().filter { (_, r) -> int(r, "first") !in adding }.map { (n, r) -> listOfNotNull(n, int(r, "second")?.takeIf { it in adding }) }
        }
    }
}
