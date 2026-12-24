package com.davidclark.retronano.library.whd

import com.davidclark.retronano.library.TitleListWriter
import com.davidclark.retronano.sync.FtpClient
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import java.io.File
import java.net.HttpURLConnection
import java.net.URL
import java.util.zip.CRC32

/**
 * Adding a WHDLoad game from a ready-made pack (docs/whdload-add-game-design-2026-12-11.md), port of tools/whdpack.py.
 * A pack is a .lha with the whole installed game: one drawer (slave, icons, data already imaged) and its icon, as
 * Retroplay's packs on ftp.grandis.nu are. This reads a pack, finds and fetches packs on grandis, makes the install
 * floppy (the Amiga, booted into the Networking Workbench with it in DF0, fetches the pack from the Pico over PPP,
 * checks it, unpacks it into Games:<letter>/ with LhA, checks every file and writes its result on the floppy) and
 * reads the result back.
 */
object WhdPack {
    class Error(message: String) : Exception(message)

    const val PPP_ADDR = "192.168.253.1"                 // the Pico, as the Amiga sees it over PPP
    const val CARD_DIR = "Launcher/whdinstall"
    const val CARD_PACK = "$CARD_DIR/pack.lha"            // the pack being installed (one at a time)
    const val CARD_FLOPPY = "$CARD_DIR/install.adf"       // its install floppy
    const val AMIGA_PACK = "Games:whdinstall.lha"         // where the Amiga puts the pack before unpacking
    const val DONE_FILE = "done"                          // "OK" or "FAILED <why>", written by the Amiga
    const val CHECK_LOG = "check.log"                     // crc -c's output when the unpacked files did not check out
    const val GRANDIS = "ftp.grandis.nu"
    const val GRANDIS_DIR = "/Retroplay WHDLoad Packs/Commodore_Amiga_-_WHDLoad_-_Games"
    const val LHA_URL = "https://aminet.net/util/arc/lha_68k.lha"
    const val LHA_MEMBER = "lha_68k"
    /** The Workbench the install boots (server.py WHD_NET_WORKBENCH): Roadshow's PPP to the Pico. */
    const val NET_WORKBENCH = "Workbench 3.1 Networking"

    data class Slave(val release: String, val sha256: String, val dir: String)
    data class Launch(val label: String, val slave: String, val args: List<String>)
    data class Pack(val name: String, val drawer: String, val files: Map<String, ByteArray>, val slaves: Map<String, Slave>,
                    val launch: List<Launch>, val aga: Boolean, val size: Int, val crc: Long, val dataSize: Long)

    /** whdload.de's package name from a Retroplay file name: Xenon2_v1.13_2Disk_0297.lha -> Xenon2. */
    fun packageName(filename: String): String =
        filename.substringAfterLast('/').replace(Regex("\\.lha$", RegexOption.IGNORE_CASE), "").split(Regex("_v\\d"))[0]

    fun crc32(b: ByteArray): Long = CRC32().apply { update(b) }.value

    /** What a pack holds. Throws [Error] if it is not a WHDLoad pack of one drawer. */
    fun read(archive: ByteArray, filename: String = ""): Pack {
        val files = try { Lha.unpack(archive) } catch (e: Lha.Error) { throw Error("cannot unpack: ${e.message}") }
        val tops = files.keys.filter { '/' in it }.map { it.substringBefore('/') }.toSortedSet()
        if (tops.size != 1) throw Error("a pack should hold one drawer, this one has ${tops.size}: ${tops.joinToString(", ").ifEmpty { "none" }}")
        val drawer = tops.first()
        val loose = files.keys.filter { '/' !in it && !it.equals("$drawer.info", ignoreCase = true) }
        if (loose.isNotEmpty()) throw Error("files outside the drawer: ${loose.take(5).joinToString(", ")}")
        val inside = files.filterKeys { it.startsWith("$drawer/") }.mapKeys { it.key.removePrefix("$drawer/") }
        val slaveNames = inside.keys.filter { '/' !in it && it.lowercase().endsWith(".slave") }.associateBy { it.lowercase() }
        if (slaveNames.isEmpty()) throw Error("no .slave in the drawer: not a WHDLoad pack")
        val slaves = LinkedHashMap<String, Slave>()
        for (n in slaveNames.values) {
            val i = try { WhdCheck.slaveInfo(inside.getValue(n)) } catch (e: Exception) { throw Error("$n: ${e.message}") }
            slaves[n] = Slave(WhdCheck.release(i), i.sha256, i.currentDir)
        }
        val launch = ArrayList<Launch>()
        for (n in inside.keys.sorted()) {
            if ('/' in n || !n.lowercase().endsWith(".info")) continue
            val icon = AmigaIcon.read(inside.getValue(n)) ?: continue
            if (icon.defaultTool?.lowercase()?.contains("whdload") != true) continue
            val slave = icon.toolTypes.firstOrNull { it.uppercase().startsWith("SLAVE=") }?.substringAfter('=')?.trim()
            val real = slave?.let { slaveNames[it.lowercase()] } ?: continue
            launch += Launch(n.dropLast(5), real, AmigaIcon.whdloadArgs(icon.toolTypes))
        }
        if (launch.isEmpty()) throw Error("no WHDLoad icon in the drawer names one of its slaves")
        val name = if (filename.isNotEmpty()) packageName(filename) else drawer
        val aga = Regex("(^|_)AGA(_|$)", RegexOption.IGNORE_CASE).containsMatchIn(filename.substringAfterLast('/')) ||
            "AGA" in drawer.uppercase()
        return Pack(name, drawer, files, slaves, launch, aga, archive.size, crc32(archive), files.values.sumOf { it.size.toLong() })
    }

    /** The folder on games.hdf a title goes in (as the phone's Add and tools/build_hdd.py). */
    fun letterOf(title: String) = TitleListWriter.folderOf(title)

    /** The Pico's `whd` line for a start (tools/whdlaunch.py pico_command). */
    fun picoCommand(directory: String, slave: String, args: List<String>): String {
        fun q(s: String) = "\"" + s.replace("\\", "\\\\").replace("\"", "\\\"") + "\""
        val plain = Regex("[^\\s\"\\\\]+")
        return (listOf("whd", q(directory), q(slave)) + args.map { if (plain.matches(it)) it else q(it) }).joinToString(" ")
    }

    /** The title's whd block for this pack installed in DH1:<letter>/<drawer>. */
    fun whdBlock(p: Pack, letter: String): JsonObject {
        val d = "$letter/${p.drawer}"
        return JsonObject(mapOf(
            "title" to JsonPrimitive(p.name), "dir" to JsonPrimitive(d), "aga" to JsonPrimitive(p.aga),
            "launch" to JsonArray(p.launch.map { x ->
                JsonObject(mapOf("label" to JsonPrimitive(x.label), "slave" to JsonPrimitive(x.slave),
                    "args" to JsonArray(x.args.map { JsonPrimitive(it) }),
                    "command" to JsonPrimitive(picoCommand("DH1:$d", x.slave, x.args))))
            }),
            "slaves" to JsonObject(p.slaves.mapValues { (_, s) ->
                JsonObject(mapOf("release" to JsonPrimitive(s.release), "sha256" to JsonPrimitive(s.sha256), "dir" to JsonPrimitive(s.dir)))
            }),
        ))
    }

    // ------------------------------------------------------------------------------------------------ grandis
    private fun grandis() = FtpClient(GRANDIS, user = "ftp", password = "amiga", trustPasvAddress = false).apply { connect() }

    data class Found(val path: String, val name: String, val size: Long)

    /** Packs on grandis whose name contains every word of [text] (case ignored), in its letter folder. Blocking. */
    fun grandisFind(text: String): List<Found> {
        val words = text.lowercase().split(Regex("\\W+")).filter { it.isNotEmpty() }
        if (words.isEmpty()) return emptyList()
        val letter = letterOf(text.trim())
        val folder = "$GRANDIS_DIR/$letter"          // A..Z, and "0" for the titles that start with a digit
        val f = grandis()
        try {
            f.cwd(folder)                    // the folder names hold [ ] etc.: change into it, then list it plainly
            return f.list().mapNotNull { line ->
                val parts = line.trim().split(Regex("\\s+"), limit = 9)
                if (parts.size != 9 || !parts[0].startsWith("-")) return@mapNotNull null
                val name = parts[8]
                if (!name.lowercase().endsWith(".lha") || !words.all { it in name.lowercase() }) return@mapNotNull null
                Found("$folder/$name", name, parts[4].toLongOrNull() ?: 0)
            }.sortedBy { it.path }
        } finally {
            f.close()
        }
    }

    /** A pack's bytes from grandis. Blocking; [got] hears the bytes so far. */
    fun grandisGet(path: String, got: (Long) -> Unit = {}): ByteArray {
        if (!path.startsWith("$GRANDIS_DIR/")) throw Error("not a grandis pack")
        val f = grandis()
        try {
            f.cwd(path.substringBeforeLast('/'))
            val out = java.io.ByteArrayOutputStream()
            f.retrieve(path.substringAfterLast('/')) { b, n -> out.write(b, 0, n); got(out.size().toLong()) }
            return out.toByteArray()
        } finally {
            f.close()
        }
    }

    // ------------------------------------------------------------------------------------------------ the floppy
    /** LhA for the floppy ("LhA Freeware Version", Aminet util/arc/lha_68k.lha): fetched once, kept in [cache]. */
    fun lhaTool(cache: File): ByteArray {
        val p = File(cache, LHA_MEMBER)
        if (p.isFile && p.length() > 0) return p.readBytes()
        val c = URL(LHA_URL).openConnection() as HttpURLConnection
        c.setRequestProperty("User-Agent", "nanomig-launcher")
        c.connectTimeout = 20_000; c.readTimeout = 60_000
        val archive = try {
            if (c.responseCode != 200) throw Error("$LHA_URL: HTTP ${c.responseCode}")
            c.inputStream.use { it.readBytes() }
        } finally { c.disconnect() }
        val data = Lha.unpack(archive)[LHA_MEMBER] ?: throw Error("$LHA_URL has no $LHA_MEMBER")
        cache.mkdirs()
        p.writeBytes(data)
        return data
    }

    /** files.crc: every unpacked file as "crc32 size Games:<letter>/<path>" (tools/amiga/crc.c -c). */
    fun crcList(p: Pack, letter: String): ByteArray =
        (p.files.toSortedMap().map { (path, d) -> "%08x %d Games:%s/%s".format(crc32(d), d.size, letter, path) }
            .joinToString("\n") + "\n").toByteArray(Charsets.ISO_8859_1)

    /** The install floppy's launch script (run by S:User-Startup, as the update floppies are). */
    fun script(p: Pack, letter: String, title: String, start: Boolean = true): ByteArray {
        fun q(s: String) = "\"" + s.replace('"', '\'') + "\""
        val target = "Games:$letter/${p.drawer}"
        fun done(text: String) = "Echo >WHDLAUNCH:$DONE_FILE ${q(text)}"
        val packLine = "%08x %d %s".format(p.crc, p.size, AMIGA_PACK)
        val lines = mutableListOf(
            "; NanoMig: add a WHDLoad game, made by the phone app (WhdPack.kt, as tools/whdpack.py)", "FailAt 21",
            "Echo ${q("Adding $title (WHDLoad) as $target")}",
            "Echo \"Waiting for the network...\"",
            "Set n 0", "Lab waitnet",
            "ping -c 1 $PPP_ADDR >NIL:",
            "If VAL \$RC GT 0",
            "  Set n `Eval \$n + 1`",
            "  If VAL \$n GT 90", "    " + done("FAILED no network after 90 s"), "    Skip fail", "  EndIf",
            "  Wait 1", "  Skip waitnet BACK",
            "EndIf",
            "If EXISTS ${q(target)}", "  " + done("FAILED $target is already there"), "  Skip fail", "EndIf",
            "Echo ${q("Fetching the pack (${p.size / 1024} KB, about ${maxOf(1, p.size / 9000 / 60)} min)...")}",
            "Delete >NIL: $AMIGA_PACK QUIET",
            "wget -nv --tries=3 --timeout=60 -o RAM:wget.log -O $AMIGA_PACK ftp://$PPP_ADDR/$CARD_PACK",
            "Echo >RAM:pack.crc ${q(packLine)}",
            "WHDLAUNCH:crc -c RAM:pack.crc",
            "If WARN", "  " + done("FAILED the pack did not arrive whole"), "  Skip cleanup", "EndIf",
            "If NOT EXISTS Games:$letter", "  MakeDir Games:$letter", "EndIf",
            "Echo \"Unpacking...\"",
            "WHDLAUNCH:lha -N -m -q x $AMIGA_PACK Games:$letter/",
            "If WARN", "  " + done("FAILED LhA could not unpack it (disk full?)"), "  Skip undo", "EndIf",
            "Echo \"Checking the files...\"",
            "WHDLAUNCH:crc -c WHDLAUNCH:files.crc >RAM:$CHECK_LOG",
            "If WARN", "  Copy RAM:$CHECK_LOG WHDLAUNCH:$CHECK_LOG QUIET",
            "  " + done("FAILED some files differ after unpacking"), "  Skip undo", "EndIf",
            "Delete >NIL: $AMIGA_PACK QUIET",
            done("OK"),
            "Echo ${q("Done: $title is installed in $target.")}",
        )
        val x = p.launch[0]
        if (start) lines += listOf("Echo \"Starting it...\"", "Wait 3", "cd ${q(target)}",
            "WHDLoad SLAVE=${q(x.slave)}" + x.args.joinToString("") { " $it" })
        lines += listOf("Skip end",
            "Lab undo", "Delete >NIL: ${q(target)} ${q("$target.info")} ALL QUIET",
            "Lab cleanup", "Delete >NIL: $AMIGA_PACK QUIET",
            "Lab fail", "Echo \"*** The install did not work (see above). Nothing was added. ***\"", "Wait 30",
            "Lab end")
        return (lines.joinToString("\n") + "\n").toByteArray(Charsets.ISO_8859_1)
    }

    /** The install floppy's bytes (OFS, volume WHDLAUNCH). [crcTool]: tools/amiga/crc (the app's asset). */
    fun disk(p: Pack, letter: String, title: String, crcTool: ByteArray, lhaTool: ByteArray, start: Boolean = true): ByteArray =
        Ofs.make(WhdCheck.VOLUME, listOf(
            "launch" to script(p, letter, title, start),
            WhdCheck.REPORTS_FILE to "This floppy records the install's result in the file 'done' (WhdPack.kt).\n".toByteArray(),
            "crc" to crcTool,
            "lha" to lhaTool,
            "files.crc" to crcList(p, letter),
        ))

    /** The install's result from the floppy: null while not done, true, or false with why (and check.log). */
    fun result(adf: ByteArray): Pair<Boolean?, String> {
        val text = Ofs.readFile(adf, DONE_FILE)?.toString(Charsets.ISO_8859_1)?.trim() ?: return null to ""
        if (text.startsWith("OK")) return true to ""
        val log = Ofs.readFile(adf, CHECK_LOG)?.toString(Charsets.ISO_8859_1)
        return false to text.replaceFirst("FAILED ", "") + (log?.let { "\n$it" } ?: "")
    }
}
