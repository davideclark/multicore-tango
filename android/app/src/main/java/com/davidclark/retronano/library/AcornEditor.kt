package com.davidclark.retronano.library

import android.graphics.Bitmap
import android.graphics.BitmapFactory
import com.davidclark.retronano.link.BatchResult
import com.davidclark.retronano.link.CommandReply
import com.davidclark.retronano.play.Board
import com.davidclark.retronano.play.ShellRunner
import com.davidclark.retronano.sync.FtpClient
import com.davidclark.retronano.sync.LibrarySync
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import java.io.File
import java.time.LocalDate

/** Changes to the Acorn list that need files on the card: a title's picture, and adding a disk. Call them holding the board's
 *  job, when the card may be written. */
class AcornEditor(board: Board, private val host: String, private val library: Library, private val sync: LibrarySync) {
    private val shell = object : ShellRunner {
        override suspend fun run(commands: List<String>, stopWhen: ((CommandReply) -> Boolean)?): BatchResult = board.run(commands, stopWhen)
    }
    private val writer = TitleListWriter(shell, host, sync, "lib acorn")

    private suspend fun fresh() { sync.sync(host, quiet = true); library.reloadIfChanged() }
    private suspend fun <T> ftp(work: (FtpClient) -> T): T = withContext(Dispatchers.IO) {
        val f = FtpClient(host)
        try { f.connect(); work(f) } finally { f.close() }
    }

    sealed class Picture {
        class New(val bitmap: Bitmap) : Picture()
        data object None : Picture()
        data object Original : Picture()
    }

    companion object {
        private val SCREEN = listOf("shot-s.jpg", "shot-l.jpg", "icon-s.565", "icon-l.565")

        fun hasOriginal(rec: JsonObject) = ((rec["media"] as? JsonObject)?.get("first") as? JsonPrimitive)?.content == "true"

        /** The record's new "media" (docs/card-format-acorn.md, "Pictures"). [shot]: the full picture's file name, null = no picture;
         *  [first]: an original stays beside it. */
        fun media(dir: String, shot: String?, first: Boolean, stamp: String): JsonObject = JsonObject(buildMap<String, JsonElement> {
            fun names(l: List<String>) = JsonArray(l.map { JsonPrimitive(it) })
            if (shot == null) put("none", JsonPrimitive(true))
            else { put("shot", JsonPrimitive("$dir/$shot")); put("phone_files", names(listOf("shot-phone.jpg"))); put("screen", names(SCREEN)) }
            if (first) put("first", JsonPrimitive(true))
            put("stamp", JsonPrimitive(stamp))
        })
    }

    /** The original stays on the card when a picture first replaces it, so that any launcher can go back to it. */
    suspend fun setPicture(title: CatalogTitle, what: Picture, say: (String) -> Unit) {
        fresh()
        val t = library.current(title) ?: throw IllegalStateException("this title is no longer in the list")
        val rec = t.record ?: throw IllegalStateException("this title has no record")
        val dir = TitleList.mediaDir(t.section, t.entry!!)
        val base = "/${sync.remote}"
        val old = rec["media"] as? JsonObject
        val oldShot = (old?.get("shot") as? JsonPrimitive)?.content?.ifEmpty { null }
        val first = hasOriginal(rec)
        val files = LinkedHashMap<String, ByteArray>()
        fun sizes(b: Bitmap) = Pictures.files(t.section, null, b).filterKeys { !it.startsWith("cover") }
        var shot: String? = null
        var keep = first || oldShot != null
        when (what) {
            Picture.Original -> {
                if (!first) throw IllegalStateException("the original picture isn't on the card")
                say("Fetching the original picture")
                val data = ftp { it.retrieveData("$base/$dir/first.webp") }
                val b = BitmapFactory.decodeByteArray(data, 0, data.size) ?: throw IllegalStateException("the original picture could not be read")
                files += withContext(Dispatchers.Default) { sizes(b) } - "shot.jpg"
                shot = "shot.webp"; files[shot] = data
                keep = false
            }
            is Picture.New -> { files += withContext(Dispatchers.Default) { sizes(what.bitmap) }; shot = "shot.jpg" }
            Picture.None -> {}
        }
        if (what != Picture.Original && !first && oldShot != null) {
            say("Keeping the original picture on the card")
            files["first.webp"] = ftp { it.retrieveData("$base/$oldShot") }
        }
        if (files.isNotEmpty()) ftp { f ->
            f.mkdirs("$base/$dir")
            files.entries.forEachIndexed { i, (name, data) ->
                say("Sending the picture to the card: ${i + 1} of ${files.size}")
                f.store("$base/$dir/$name", data)
                if (f.size("$base/$dir/$name") != data.size.toLong()) throw IllegalStateException("$name did not arrive whole on the card")
            }
        }
        say("Saving it in the title list")
        val stamp = Pictures.stamp(files.ifEmpty { mapOf("none" to System.currentTimeMillis().toString().toByteArray()) })
        writer.put(t, JsonObject(rec + ("media" to media(dir, shot, keep, stamp))))
        withContext(Dispatchers.IO) {
            val local = File(sync.root, dir)
            local.deleteRecursively()
            files["shot-phone.jpg"]?.let { local.mkdirs(); File(local, "shot-phone.jpg").writeBytes(it) }
        }
        // what the record no longer names; left behind it would only take room
        val gone = listOfNotNull(oldShot?.takeIf { it.startsWith("$dir/") }?.substringAfterLast('/'), "first.webp".takeIf { what == Picture.Original })
            .filter { it !in files }
        if (gone.isNotEmpty()) try { ftp { f -> gone.forEach { f.delete("$base/$dir/$it") } } } catch (_: Exception) { }
        sync.picturesChanged()
        library.reloadIfChanged()
    }

    // ---- disks
    private class CardMmb(private val f: FtpClient) : Mmb {
        override val size = f.size("/BEEB.MMB") ?: throw DiskProblem("no BEEB.MMB on the card")
        override fun read(at: Long, n: Int): ByteArray = f.retrieveRange("/BEEB.MMB", at, n).also {
            if (it.size != n) throw DiskProblem("the card gave ${it.size} of $n bytes")
        }
        override fun write(at: Long, data: ByteArray) {
            if (at + data.size > size) throw DiskProblem("would write past the end of BEEB.MMB")
            f.store("/BEEB.MMB", data, at)
            if (f.size("/BEEB.MMB") != size) throw DiskProblem("BEEB.MMB changed its size on the card: stop and look at the card")
        }
    }

    private val titles = object : AcornDiskAdder.Titles {
        override suspend fun sync() = fresh()
        override fun taken() = library.acornDisks.keys + library.acornAdding.keys
        private fun find(section: String, n: Int) =
            if (section == "disks") library.acornDisks[n] ?: library.acornAdding[n] else library.titles(section).firstOrNull { it.entry == n }
        override fun disk(n: Int) = find("disks", n)?.record
        override suspend fun put(rec: JsonObject) {
            val section = (rec["section"] as JsonPrimitive).content
            val n = (rec["entry"] as JsonPrimitive).content.toInt()
            val t = find(section, n)
                ?: CatalogTitle.fromRecord(section, TitleList.letter((rec["folder"] as JsonPrimitive).content), n, 0, rec).copy(libLetter = null, libRev = 0)
            writer.put(t, rec)
            library.reloadIfChanged()
            if (find(section, n) == null) fresh()
        }
        override suspend fun remove(section: String, n: Int) {
            find(section, n)?.let { writer.remove(it) }
            library.reloadIfChanged()
        }
        override suspend fun newEntry(section: String) = writer.newEntry(section)
    }

    /** The free slots, as the card has them now. */
    suspend fun tables(): List<ByteArray> { fresh(); return ftp { AcornDisk.tables(CardMmb(it)) } }

    private suspend fun <T> withDisks(say: (String) -> Unit, work: suspend (AcornDiskAdder) -> T): T {
        val f = FtpClient(host)
        try {
            val m = withContext(Dispatchers.IO) { f.connect(); CardMmb(f) }
            return work(AcornDiskAdder(titles, m, say))
        } finally {
            withContext(kotlinx.coroutines.NonCancellable + Dispatchers.IO) { f.close() }
        }
    }

    suspend fun addDisk(file: String, data: ByteArray, electron: Boolean, name: String?, say: (String) -> Unit): String =
        withDisks(say) { it.add(file, data, electron, name, LocalDate.now().toString()) }

    suspend fun finishDisk(numbers: List<Int>, say: (String) -> Unit): String? = withDisks(say) { it.finish(numbers) }
}
