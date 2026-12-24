package com.davidclark.retronano.library

import com.davidclark.retronano.sync.FtpClient
import com.davidclark.retronano.sync.FtpError
import java.io.ByteArrayInputStream
import java.security.MessageDigest
import java.util.zip.ZipInputStream

/** One game: the files in the card's C64 folder with one name, its quickest form first (docs/card-format-c64.md). */
data class C64Game(val title: String, val files: List<String>, val picture: String?, val original: String? = null) {
    val key get() = C64Games.key(title)
}

class C64Problem(message: String) : IllegalStateException(message)

/** The web launcher's launcher/c64 (server.py, addgame.py, gamepics.py): the rules, without the network. */
object C64Games {
    const val FOLDER = "C64"
    const val PICTURES = "Launcher/c64/pictures"
    /** The first picture of each game that was changed since. */
    const val ORIGINALS = "Launcher/c64/originals"
    const val REMOVED = "Launcher/c64/removed"
    const val PART = "adding.tmp"                       // not a game's ending, so no list shows it
    const val MOST_IN = 64 shl 20                       // a download
    private const val MOST_FILE = 2 shl 20
    private const val MOST_FOUND = 40
    val KINDS = linkedMapOf("crt" to "Cartridge", "d64" to "Disk", "g64" to "Disk", "prg" to "Program")
    private val DRIVES = mapOf("crt" to 1, "d64" to 0, "g64" to 0, "prg" to 2)
    private val ORDER = KINDS.keys.toList()
    private val CARTRIDGES = setOf(0, 1, 3, 4, 5, 7, 8, 9, 10, 13, 15, 17, 18, 19, 20, 21, 22, 28, 32, 33, 36, 43, 54, 57, 60, 83, 85, 99)
    private val D64 = setOf(174848, 175531, 196608, 197376)
    private val NAME = Regex("[A-Za-z0-9!&'(),+_-]([A-Za-z0-9 !&'(),.+_-]{0,58}[A-Za-z0-9!&'()+_-])?")
    private val DEVICES = Regex("(con|prn|aux|nul|com\\d|lpt\\d)(\\..*)?", RegexOption.IGNORE_CASE)
    private val CARD_NAME = Regex("(.+)\\.([0-9a-f]{8})\\.webp")

    fun ext(name: String) = name.substringAfterLast('.', "").lowercase().takeIf { it in KINDS } ?: ""
    fun kind(file: String) = KINDS[ext(file)] ?: "?"

    fun games(names: List<String>, pictures: List<String>, originals: List<String> = emptyList()): List<C64Game> {
        val pics = onCard(pictures)
        val firsts = onCard(originals)
        return names.filter { ext(it).isNotEmpty() && it.contains('.') && it.substringBeforeLast('.').isNotEmpty() }
            .groupBy { it.substringBeforeLast('.').lowercase() }.values.map { files ->
                val f = files.sortedWith(compareBy({ ORDER.indexOf(ext(it)) }, { it }))
                val title = f[0].substringBeforeLast('.')
                C64Game(title, f, pics[key(title)], firsts[key(title)])
            }.sortedBy { it.title.lowercase() }
    }

    // ---- pictures
    fun key(title: String): String = buildString {
        for (b in title.lowercase().toByteArray(Charsets.UTF_8)) {
            val c = (b.toInt() and 0xFF).toChar()
            if (c in 'a'..'z' || c in 'A'..'Z' || c in '0'..'9' || c in " !&'(),+-_.~") append(c) else append("%%%02X".format(c.code))
        }
    }
    fun pictureName(title: String, data: ByteArray) =
        "${key(title)}.${MessageDigest.getInstance("SHA-1").digest(data).joinToString("") { "%02x".format(it) }.take(8)}.webp"
    /** A game's key -> its picture's file name; of two (two launchers at once) every launcher takes the last. */
    fun onCard(names: List<String>): Map<String, String> =
        names.sorted().mapNotNull { n -> CARD_NAME.matchEntire(n)?.let { it.groupValues[1] to n } }.toMap()

    // ---- a downloaded file
    class Found(val from: String, val title: String, val ext: String, val data: ByteArray, val problem: String)

    fun wrong(ext: String, d: ByteArray): String = when (ext) {
        "crt" -> {
            val kind = if (d.size > 0x18) (d[0x16].toInt() and 0xFF shl 8) or (d[0x17].toInt() and 0xFF) else -1
            if (d.size < 0x50 || String(d, 0, 16, Charsets.ISO_8859_1) != "C64 CARTRIDGE   " ||
                "CHIP" !in String(d, 0x20, minOf(d.size, 0x110) - 0x20, Charsets.ISO_8859_1)) "not a C64 cartridge file"
            else if (kind !in CARTRIDGES) "a cartridge of type $kind, which this C64 can't run" else ""
        }
        "d64" -> if (d.size in D64) "" else "not a whole 1541 disk (${d.size} bytes)"
        "g64" -> if (d.size >= 8 && String(d, 0, 8, Charsets.ISO_8859_1) == "GCR-1541") "" else "not a G64 disk"
        else -> if (d.size in 3..65538) "" else "too short or too long for a program"
    }

    /** A game's name out of a file's: ouch_run_v1.2 -> Ouch Run */
    fun title(name: String): String {
        fun String.ends() = trim(' ', '.', ',')
        var t = name.replace(Regex("[^A-Za-z0-9!&'(),.+-]+"), " ").trim()
        t = t.replace(Regex("[ -]v?\\d+(\\.\\d+)+$", RegexOption.IGNORE_CASE), "").ends().take(50).ends()
        if (t == t.lowercase()) t = Regex("[a-z]+").replace(t) { it.value.replaceFirstChar { c -> c.uppercaseChar() } }
        return t.ifEmpty { "Game" }
    }

    fun look(file: String, data: ByteArray): List<Found> {
        val name = file.replace('\\', '/').substringAfterLast('/')
        val files = mutableListOf<Pair<String, ByteArray>>()
        if (name.lowercase().endsWith(".zip")) {
            try {
                ZipInputStream(ByteArrayInputStream(data), Charsets.ISO_8859_1).use { z ->
                    while (true) {
                        val e = z.nextEntry ?: break
                        if (e.isDirectory || ext(e.name).isEmpty() || "__MACOSX" in e.name) continue
                        if (files.size == MOST_FOUND) throw C64Problem("more than $MOST_FOUND games in one zip: unpack it and add the ones you want")
                        val out = java.io.ByteArrayOutputStream()       // (the size a zip states can be wrong)
                        val buf = ByteArray(65536)
                        while (out.size() <= MOST_FILE) { val n = z.read(buf); if (n < 0) break; out.write(buf, 0, n) }
                        files += e.name.replace('\\', '/').substringAfterLast('/') to out.toByteArray()
                    }
                }
            } catch (e: C64Problem) {
                throw e
            } catch (e: Exception) {
                throw C64Problem("this zip can't be read: ${e.message ?: e.javaClass.simpleName}")
            }
        } else if (ext(name).isNotEmpty()) files += name to data
        if (files.isEmpty()) throw C64Problem("no .crt, .d64, .g64 or .prg file in it")
        return files.map { (n, d) ->
            Found(n, title(n.substringBeforeLast('.')), ext(n), d, if (d.size > MOST_FILE) "too large for a C64 game" else wrong(ext(n), d))
        }
    }

    /** The new files' names; a [C64Problem] when one can't be a name or is [there] already. */
    fun names(wanted: List<Pair<Found, String>>, there: List<String>): List<String> {
        val out = wanted.map { (f, t) ->
            val title = t.trim().replace(Regex("\\s+"), " ")
            if (!NAME.matches(title) || DEVICES.matches(title))
                throw C64Problem("\"$title\" can't be a name here: use letters, numbers, spaces and - ' ! & ( ), up to 60")
            if (f.problem.isNotEmpty()) throw C64Problem("${f.from}: ${f.problem}")
            "$title.${f.ext}"
        }
        if (out.isEmpty() || out.map { it.lowercase() }.distinct().size != out.size)
            throw C64Problem("choose at least one, and give each file of the same kind its own name")
        val have = there.map { it.lowercase() }
        out.firstOrNull { it.lowercase() in have }?.let { throw C64Problem("$it is on the card already: choose another name") }
        return out
    }

    // ---- playing
    private const val SHIFT = 0xE1
    private val PLAIN = mapOf(' ' to 0x2C, '\n' to 0x28, ',' to 0x36, ':' to 0x33, '*' to 0x30)
    /** Loads the disk's first program and starts it: R, shift-U and Enter wait in the C64's own keyboard buffer (keys.py). */
    private const val RUN = "POKE631,82:POKE632,213:POKE633,13:POKE198,3:LOAD\"*\",8,1"
    const val BOOT_MS = 4000

    fun typing(line: String = RUN): List<String> = buildList {
        for (c in line + "\n") {
            val shift = c == '"'
            val usage = when (c) { in 'A'..'Z' -> 0x04 + (c - 'A'); in '1'..'9' -> 0x1E + (c - '1'); '0' -> 0x27; '"' -> 0x1F; else -> PLAIN.getValue(c) }
            if (shift) { add("key %02x down".format(SHIFT)); add("pause 30") }
            add("key %02x down".format(usage)); add("pause 60"); add("key %02x up".format(usage))
            if (shift) add("key %02x up".format(SHIFT))
            add("pause 40")
        }
        add("key release")
    }

    /** From a running C64 to the game: a cartridge or a game that runs would keep the C64 to itself, so out with it first. */
    fun playCommands(file: String): List<String> = when (val drive = DRIVES.getValue(ext(file))) {
        1 -> listOf("mount 1 $FOLDER/$file")
        0 -> listOf("mount 0 $FOLDER/$file", "eject 1", "pause $BOOT_MS") + typing()
        else -> listOf("eject 1", "pause $BOOT_MS", "mount $drive $FOLDER/$file")
    }
}

/** The card's files, as far as the C64 needs them. */
interface CardFiles {
    /** Name -> size; empty when the folder isn't there. */
    fun list(folder: String): Map<String, Long>
    fun get(path: String): ByteArray
    fun put(path: String, data: ByteArray)
    /** False: the card didn't take it (the new name exists, or the file is in a drive). */
    fun rename(from: String, to: String): Boolean
    fun delete(path: String): Boolean
    fun mkdirs(path: String)
}

class FtpCard(private val f: FtpClient) : CardFiles {
    private val line = Regex("([d-])\\S*\\s+\\d+\\s+\\S+\\s+\\S+\\s+(\\d+)\\s+\\S+\\s+\\d+\\s+\\S+ (.+)")
    override fun list(folder: String): Map<String, Long> {
        try { f.cwd("/$folder") } catch (e: FtpError.Reply) { if (e.code == 550) return emptyMap() else throw e }
        return f.list().mapNotNull { line.matchEntire(it) }.filter { it.groupValues[1] == "-" }.associate { it.groupValues[3] to it.groupValues[2].toLong() }
    }
    override fun get(path: String) = f.retrieveData("/$path")
    override fun put(path: String, data: ByteArray) = f.store("/$path", data)
    override fun rename(from: String, to: String) = f.rename("/$from", "/$to")
    override fun delete(path: String) = f.delete("/$path")
    override fun mkdirs(path: String) = f.mkdirs("/$path")
}

/** Changing the card: a new file goes there under a name no list shows, is read back, and only then gets its own. */
class C64Editor(private val card: CardFiles, private val say: (String) -> Unit) {
    private fun place(folder: String, name: String, data: ByteArray) {
        val part = "$folder/${C64Games.PART}"
        for (go in 1..2) {
            card.put(part, data)
            if (card.get(part).contentEquals(data)) break
            if (go == 2) throw C64Problem("$name doesn't read back right from the card: not added")
        }
        if (!card.rename(part, "$folder/$name")) throw C64Problem("the card didn't take the name $name: is there one already?")
    }

    fun add(wanted: List<Pair<C64Games.Found, String>>) {
        val names = C64Games.names(wanted, card.list(C64Games.FOLDER).keys.toList())
        card.mkdirs(C64Games.FOLDER)
        for ((w, n) in wanted.zip(names)) {
            say("Copying $n (${w.first.data.size / 1024} KB)")
            place(C64Games.FOLDER, n, w.first.data)
        }
    }

    /** [files] must be out of the drives. They are moved on the card, not deleted. */
    fun remove(files: List<String>) {
        card.mkdirs(C64Games.REMOVED)
        val there = card.list(C64Games.REMOVED).keys.map { it.lowercase() }.toMutableSet()
        for (n in files) {
            val base = n.substringBeforeLast('.')
            val to = generateSequence(1) { it + 1 }.map { if (it == 1) n else "$base ($it).${n.substringAfterLast('.')}" }.first { it.lowercase() !in there }
            say("Removing $n")
            if (!card.rename("${C64Games.FOLDER}/$n", "${C64Games.REMOVED}/$to")) throw C64Problem("the card didn't let $n go")
            there += to.lowercase()
        }
    }

    /** [data]: the picture as it is kept; null takes it away. Returns its name. The new one is there before the old one goes. */
    fun picture(title: String, data: ByteArray?): String? {
        val name = data?.let { C64Games.pictureName(title, it) }
        val there = card.list(C64Games.PICTURES).keys
        if (name != null && name !in there) {
            say("Sending the picture to the card")
            card.mkdirs(C64Games.PICTURES)
            place(C64Games.PICTURES, name, data)
        }
        clear(title, there, name, keepFirst = true)
        return name
    }

    /** Back to the first picture, which the card kept. */
    fun original(title: String) {
        val there = card.list(C64Games.PICTURES).keys
        val first = C64Games.onCard(card.list(C64Games.ORIGINALS).keys.toList())[C64Games.key(title)]
            ?: throw C64Problem("this game's original picture isn't on the card")
        say("Putting the original picture back")
        if (first in there) card.delete("${C64Games.ORIGINALS}/$first")         // it is the present one already
        else if (!card.rename("${C64Games.ORIGINALS}/$first", "${C64Games.PICTURES}/$first")) throw C64Problem("the card didn't move the original picture")
        clear(title, there, first, keepFirst = false)
    }

    /** The game's other pictures go; the first one it ever had stays among the originals. */
    private fun clear(title: String, there: Set<String>, but: String?, keepFirst: Boolean) {
        val mine = C64Games.key(title)
        val old = ofKey(mine, there).filter { it != but }.sorted().toMutableList()
        if (keepFirst && old.isNotEmpty() && ofKey(mine, card.list(C64Games.ORIGINALS).keys).isEmpty()) {
            card.mkdirs(C64Games.ORIGINALS)
            if (card.rename("${C64Games.PICTURES}/${old.last()}", "${C64Games.ORIGINALS}/${old.last()}")) old.removeAt(old.lastIndex)
        }
        for (n in old) card.delete("${C64Games.PICTURES}/$n")
    }
    private fun ofKey(key: String, names: Set<String>) = names.filter { C64Games.onCard(listOf(it)).containsKey(key) }
}
