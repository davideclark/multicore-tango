package com.davidclark.retronano.library.whd

import android.content.Context
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import com.davidclark.retronano.library.CatalogTitle
import com.davidclark.retronano.library.Library
import com.davidclark.retronano.library.TitleListWriter
import com.davidclark.retronano.library.UpdateFloppy
import com.davidclark.retronano.library.fromRecord
import com.davidclark.retronano.play.ShellRunner
import com.davidclark.retronano.play.Steps
import com.davidclark.retronano.sync.FtpClient
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.withContext
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import java.io.File

/**
 * New WHDLoad game / Add WHDLoad version on the phone (web/server.py whdpack_prepare / whdpack_install /
 * whdpack_state): one install at a time per system, kept in its session so leaving the page doesn't lose it.
 * Read a pack (from grandis or a file on the phone), then Install: the pack and its install floppy to the card, the
 * Networking Workbench booted with the floppy in DF0; the Amiga fetches the pack over PPP and unpacks it onto
 * games.hdf. When the floppy says done, the title gets its whd block (a new game: a new record).
 */
class WhdPackJob {
    enum class Phase { IDLE, READING, READY, INSTALLING, RUNNING, DONE, FAILED }

    var phase by mutableStateOf(Phase.IDLE)
        private set
    /** What is happening now / what happened (the last line matters). */
    var status by mutableStateOf("")
        private set
    var pack by mutableStateOf<WhdPack.Pack?>(null)
        private set
    /** The title it is for (Add WHDLoad version), or null with [newName] (New WHDLoad game). */
    var title by mutableStateOf<CatalogTitle?>(null)
        private set
    var newName by mutableStateOf<String?>(null)
        private set
    var letter = ""
        private set
    var startedAt = 0L
        private set
    /** The title's key once done (to open its page). */
    var doneKey by mutableStateOf<String?>(null)
        private set
    private var data: ByteArray? = null
    private var fileName = ""

    val busy get() = phase == Phase.READING || phase == Phase.INSTALLING || phase == Phase.RUNNING
    val dir get() = pack?.let { "$letter/${it.drawer}" } ?: ""
    val minutes get() = pack?.let { maxOf(1, Math.round(it.size / 9000.0 / 60 + 0.5).toInt()) } ?: 0
    val name get() = title?.title ?: newName ?: ""

    fun forTitle(t: CatalogTitle?, newName: String?) {
        if (busy) return
        if (t?.id != title?.id || newName != this.newName) { pack = null; data = null; phase = Phase.IDLE; status = "" }
        title = t; this.newName = newName
    }

    fun reset() { if (!busy) { phase = Phase.IDLE; status = ""; pack = null; data = null; doneKey = null } }

    /** The checks web/server.py whdpack_title / whdpack_prepare make; null when fine. */
    private fun refuse(library: Library, t: CatalogTitle?, newName: String?): String? {
        if (t == null) {
            val n = newName?.trim().orEmpty()
            if (n.isEmpty() || n.length > 80 || n.any { it in "/:\\\"" }) return "Give the game a name (no / : \\ or \")."
            if (library.titles("games").any { it.title.equals(n, ignoreCase = true) })
                return "$n is already in the list: use Add WHDLoad version on its page."
        } else if (t.whd != null) return "${t.title} already has a WHDLoad version (${t.whd.dir})."
        return null
    }

    /** Reads a pack: [path] on grandis, or [bytes] of a file chosen on the phone ([fileName]). */
    suspend fun prepare(library: Library, path: String?, bytes: ByteArray?, chosenName: String?) {
        if (busy) return
        refuse(library, title, newName)?.let { phase = Phase.FAILED; status = it; return }
        phase = Phase.READING; pack = null
        try {
            val (b, n) = withContext(Dispatchers.IO) {
                if (path != null) {
                    status = "Fetching ${path.substringAfterLast('/')} from grandis..."
                    WhdPack.grandisGet(path) { got -> status = "Fetching ${path.substringAfterLast('/')}: ${got / 1024} KB" } to
                        path.substringAfterLast('/')
                } else (bytes ?: throw WhdPack.Error("no pack given")) to (chosenName ?: "")
            }
            status = "Reading the pack..."
            val p = withContext(Dispatchers.Default) { WhdPack.read(b, n) }
            val l = title?.folder ?: WhdPack.letterOf(name)
            val d = "$l/${p.drawer}"
            val clash = library.index?.sections.orEmpty().flatMap { library.titles(it.id) }
                .filter { it.whd?.dir?.equals(d, ignoreCase = true) == true }.map { it.title }
            if (clash.isNotEmpty()) throw WhdPack.Error("DH1:$d is already used by ${clash.joinToString(", ")}")
            data = b; fileName = n; letter = l; pack = p
            phase = Phase.READY; status = ""
        } catch (e: Exception) {
            phase = Phase.FAILED; status = (if (e is WhdPack.Error) "" else "Could not read it: ") + (e.message ?: e.toString())
        }
    }

    /** Sends the pack and its floppy to the card and boots the Networking Workbench with it; then watches for the
     *  result every 10 s (up to 40 minutes) and writes the whd block. */
    suspend fun install(context: Context, library: Library, shell: ShellRunner, writer: TitleListWriter, host: String,
                        machines: Map<String, Map<String, Int>>) {
        val p = pack ?: return
        val b = data ?: return
        if (busy) return
        val net = library.titles("workbench").firstOrNull { it.title == WhdPack.NET_WORKBENCH }
            ?: run { phase = Phase.FAILED; status = "This system has no '${WhdPack.NET_WORKBENCH}' in its Workbench list."; return }
        phase = Phase.INSTALLING
        try {
            status = "Making the install floppy..."
            val adf = withContext(Dispatchers.IO) {
                val crc = context.assets.open("amiga/crc").use { it.readBytes() }
                val lha = WhdPack.lhaTool(File(context.filesDir, "amiga-tools"))
                WhdPack.disk(p, letter, name, crc, lha)
            }
            // the floppy's file may be in DF0 from a last install: hold the Amiga and eject it before replacing it
            status = "Holding the Amiga, DF0 out..."
            val r = shell.run(listOf("reset hold", "eject 0"))
            if (r.failure != null || r.replies.size != 2 || r.replies.any(Steps::failed)) {
                shell.run(listOf("reset release"))
                throw IllegalStateException("the system did not take 'reset hold' / 'eject 0': nothing was changed")
            }
            try {
                withContext(Dispatchers.IO) {
                    val ftp = FtpClient(host)
                    try {
                        ftp.connect()
                        ftp.mkdirs("/${WhdPack.CARD_DIR}")
                        for ((path, bytes, what) in listOf(Triple(WhdPack.CARD_PACK, b, "the pack"), Triple(WhdPack.CARD_FLOPPY, adf, "the install floppy"))) {
                            val kb = bytes.size / 1024
                            ftp.store("/$path", bytes) { n -> status = if (n < bytes.size) "Copying $what to the card: ${n / 1024} of $kb KB" else "Copying $what: waiting for the card..." }
                            if (ftp.size("/$path") != bytes.size.toLong()) throw IllegalStateException("$path did not arrive whole on the card")
                        }
                    } finally {
                        ftp.close()
                    }
                }
            } catch (e: Exception) {
                shell.run(listOf("reset release"))          // never left held
                throw e
            }
            status = "Booting ${WhdPack.NET_WORKBENCH} with the install floppy..."
            val game = net.playTitle().copy(title = "${name} (WHDLoad install)", entry = null,
                disks = listOf(WhdPack.CARD_FLOPPY), options = (net.options ?: emptyMap()) + ("P" to 0), save = false)
            val log = Steps.play(game, shell, machines)
            if (!log.ok) throw IllegalStateException("Play failed: " + log.lines.takeLast(3).joinToString(" "))
            phase = Phase.RUNNING; startedAt = System.currentTimeMillis()
            status = "The Amiga fetches the pack over the network and unpacks it into DH1:$dir (about $minutes min plus the " +
                "boot): watch its screen. The game starts when it is done."
        } catch (e: Exception) {
            phase = Phase.FAILED; status = e.message ?: e.toString(); return
        }
        watch(library, writer, host)
    }

    private suspend fun watch(library: Library, writer: TitleListWriter, host: String) {
        val until = startedAt + 40 * 60_000L
        while (phase == Phase.RUNNING && System.currentTimeMillis() < until) {
            delay(10_000)
            if (UpdateFloppy.check(host, WhdPack.CARD_FLOPPY) != UpdateFloppy.Done.DONE) continue
            val adf = try {
                withContext(Dispatchers.IO) { FtpClient(host).run { try { connect(); retrieveData("/${WhdPack.CARD_FLOPPY}") } finally { close() } } }
            } catch (e: Exception) { continue }
            val (ok, why) = WhdPack.result(adf)
            if (ok == null) continue
            if (!ok) { phase = Phase.FAILED; status = "The install did not work: $why"; return }
            try {
                status = "Installed: putting it in the title list..."
                finish(library, writer)
                phase = Phase.DONE; status = "Installed in DH1:$dir. Play WHDLoad is on its page."
            } catch (e: Exception) {
                phase = Phase.FAILED
                status = "Installed in DH1:$dir, but not put in the title list: ${e.message}. Try Add WHDLoad version again " +
                    "later (it will say the drawer is there) or add it from the web launcher."
            }
            return
        }
        if (phase == Phase.RUNNING) { phase = Phase.FAILED; status = "No result from the Amiga after 40 minutes: look at its screen." }
    }

    private suspend fun finish(library: Library, writer: TitleListWriter) {
        val p = pack ?: return
        val block = WhdPack.whdBlock(p, letter)
        val t = title
        if (t == null) {
            // a new game: its record (no disks of its own, only the WHDLoad version), as a title added on this system
            val n = newName!!.trim()
            val entry = writer.newEntry("games")
            val key = "$letter/$n"
            val rec = JsonObject(linkedMapOf("title" to JsonPrimitive(n), "entry" to JsonPrimitive(entry),
                "section" to JsonPrimitive("games"), "folder" to JsonPrimitive(letter), "key" to JsonPrimitive(key),
                "lang" to JsonPrimitive("en"), "aga" to JsonPrimitive(p.aga), "disks" to JsonArray(emptyList()),
                "added" to JsonPrimitive(true), "whd" to block))
            writer.put(CatalogTitle.fromRecord("games", letter, entry, 0, rec).copy(libLetter = null, libRev = 0), rec)
            doneKey = key
        } else {
            val now = library.current(t) ?: t
            val rec = now.record ?: throw IllegalStateException("${t.title} has no record in the list")
            writer.put(now, JsonObject(rec + ("whd" to block)))
            doneKey = t.key
        }
        library.reloadIfChanged()
    }
}
