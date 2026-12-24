package com.davidclark.retronano.library

import com.davidclark.retronano.play.ShellRunner
import com.davidclark.retronano.sync.FtpClient
import com.davidclark.retronano.sync.LibrarySync
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import java.util.Base64
import java.util.UUID

/**
 * Changes to the title list go through the Pico, as every client's do (docs/master-title-list-design-2026-12-07.md):
 * the record is uploaded to `incoming/` (FTP, or `lib write` pieces over the shell when there is no WiFi), then
 * `lib put <section>/<entry> <letter> <rev> <file>`. The Pico refuses it if the title changed since it was read
 * (`ERROR: CHANGED`): nothing is overwritten, the page shows the other device's change.
 */
class TitleListWriter(private val shell: ShellRunner, private val host: String?, private val sync: LibrarySync,
                      /** "lib acorn" for the Acorn list; the folder is [LibrarySync.remote]. */
                      private val lib: String = "lib") {
    private val REMOTE get() = sync.remote

    /** The card may be written now; the Pico answers before anything goes out. */
    private suspend fun mayWrite() { shell.writeBlock()?.let { throw IllegalStateException(it) } }

    /** Another device changed the title first. */
    class Changed(message: String) : Exception(message)

    /** What Edit changes (as the web launcher's Edit): the name, the text details and AGA. */
    data class Details(val title: String, val developer: String, val publisher: String, val year: String,
                       val description: String, val aga: Boolean,
                       /** Its own disks' names, in order (blank: its number, "Disk N"); null: left as they are. */
                       val diskNames: List<String>? = null)

    companion object {
        /** A `lib write` piece: its base64 fits the Pico's 256-character command line (as the screens). */
        const val PIECE = 150
        /** Where each section's own disks are on the card (web/addtitle.py PICO_DIRS). */
        val DISK_DIRS = mapOf("games" to "Games", "demos" to "Demos", "utils" to "Utils")

        const val ADF_SIZE = 901120
        /** The machines with Kickstart 1.3 and the one a Kickstart 2.0+ boot disk gets instead (librecord.py). */
        val KS13_PROFILES = setOf("A500", "A500 1MB")
        const val FFS_PROFILE = "A500+"

        /** The letter folder of a title (web/addtitle.py folder_of). */
        fun folderOf(title: String): String {
            val c = title.take(1).uppercase()
            return if (c.length == 1 && c[0] in 'A'..'Z') c else "0"
        }

        /** Its disks' file names: "Title.adf", or "Title_Disk1.adf"... */
        fun diskNames(title: String, n: Int) = if (n == 1) listOf("$title.adf") else (1..n).map { "${title}_Disk$it.adf" }

        /** A boot disk Kickstart 1.3 cannot boot ("DOS" + 1-7: FFS and its kin) on the default machine: [FFS_PROFILE];
         *  else null (the default stays). */
        fun machineFor(aga: Boolean, disk1: ByteArray): String? {
            val default = if (aga) "A1200" else "A500"
            val ks2 = disk1.size >= 4 && disk1[0] == 'D'.code.toByte() && disk1[1] == 'O'.code.toByte() &&
                disk1[2] == 'S'.code.toByte() && disk1[3] in 1..7
            return if (default in KS13_PROFILES && ks2) FFS_PROFILE else null
        }

        /** The ADFs in a chosen file: an .adf, an .adz (gzipped), or a .zip of them (in name order). */
        fun disksIn(name: String, data: ByteArray): List<Pair<String, ByteArray>> {
            val lower = name.lowercase()
            fun one(n: String, b: ByteArray): ByteArray {
                val adf = if (n.lowercase().endsWith(".adz")) java.util.zip.GZIPInputStream(b.inputStream()).readBytes() else b
                if (adf.size != ADF_SIZE) throw IllegalStateException("$n is ${adf.size} bytes, not an 880K ADF ($ADF_SIZE)")
                return adf
            }
            if (lower.endsWith(".zip")) {
                val out = mutableListOf<Pair<String, ByteArray>>()
                java.util.zip.ZipInputStream(data.inputStream()).use { z ->
                    while (true) {
                        val e = z.nextEntry ?: break
                        val n = e.name.substringAfterLast('/')
                        if (!e.isDirectory && (n.lowercase().endsWith(".adf") || n.lowercase().endsWith(".adz"))) {
                            out += n to one(n, z.readBytes())
                        }
                    }
                }
                if (out.isEmpty()) throw IllegalStateException("$name has no .adf or .adz in it")
                return out.sortedBy { it.first.lowercase() }
            }
            if (lower.endsWith(".adf") || lower.endsWith(".adz")) return listOf(name to one(name, data))
            throw IllegalStateException("$name: choose .adf, .adz or .zip files (LHA archives and program files: use the web launcher)")
        }

        /** The title's own disks on the card (not a shared Workbench it boots with). */
        fun ownDisks(t: CatalogTitle): List<String> {
            val top = DISK_DIRS[t.section] ?: return emptyList()
            return t.disks.orEmpty().map { it.path }.filter { it.startsWith("$top/") }
        }

        /** The OK/ERROR line of a reply (console messages around it are ignored). */
        fun answer(lines: List<String>): String? =
            lines.lastOrNull { val l = it.trim(); l.startsWith("OK") || l.startsWith("ERROR") }?.trim()

        /** A record with the machine chosen ([profile] null: its own again). */
        fun withMachine(rec: JsonObject, profile: String?): JsonObject =
            JsonObject(if (profile == null) rec - "machine" else rec + ("machine" to JsonPrimitive(profile)))

        /** A disk's name fits the small screen's buttons. */
        const val DISK_LABEL_MAX = 12
        private val BAD_NAME = Regex("[\\\\/:*?\"<>|;]")

        /** The cleaned details, or why they can't be saved (web/addtitle.py's rules). */
        fun check(d: Details): Pair<Details?, String?> {
            fun one(s: String) = s.trim().split(Regex("\\s+")).filter { it.isNotEmpty() }.joinToString(" ")
            val title = one(d.title)
            if (title.length !in 1..60 || BAD_NAME.containsMatchIn(title)) {
                return null to "A title is 1-60 characters, without \\ / : * ? \" < > | ;"
            }
            val year = one(d.year)
            if (year.isNotEmpty() && !Regex("^\\d{4}$").matches(year)) return null to "The year is four digits (or empty)."
            val names = d.diskNames?.map { one(it) }
            names?.firstOrNull { it.length > DISK_LABEL_MAX || BAD_NAME.containsMatchIn(it) }?.let {
                return null to "A disk name is up to $DISK_LABEL_MAX characters, without \\ / : * ? \" < > | ; ($it)"
            }
            return d.copy(title = title, developer = one(d.developer), publisher = one(d.publisher), year = year,
                description = d.description.trim(), diskNames = names) to null
        }

        /** The record with [d] (already checked): an empty field is taken out; the folder, key, disks and the rest stay. */
        fun withDetails(rec: JsonObject, d: Details): JsonObject {
            val m = LinkedHashMap<String, kotlinx.serialization.json.JsonElement>(rec)
            // a renamed title keeps its key (the web launcher knows a title by it)
            if (m["key"] == null) m["key"] = JsonPrimitive("${(rec["folder"] as? JsonPrimitive)?.content ?: ""}/${(rec["title"] as? JsonPrimitive)?.content ?: ""}")
            m["title"] = JsonPrimitive(d.title)
            m["aga"] = JsonPrimitive(d.aga)
            for ((k, v) in listOf("description" to d.description, "developer" to d.developer, "publisher" to d.publisher,
                    "year" to d.year)) {
                if (v.isEmpty()) m.remove(k) else m[k] = JsonPrimitive(v)
            }
            // disk names (web/addtitle.py, 2026-12-14): its own disks in order (a Workbench it boots first, "WB", is not
            // one); blank is its number
            val disks = m["disks"] as? JsonArray
            if (d.diskNames != null && disks != null) {
                var n = 0
                m["disks"] = JsonArray(disks.map { e ->
                    val o = e as? JsonObject ?: return@map e
                    if ((o["label"] as? JsonPrimitive)?.content == "WB") return@map e
                    n++
                    val name = d.diskNames.getOrNull(n - 1)?.ifEmpty { null } ?: "$n"
                    JsonObject(o + ("label" to JsonPrimitive(name)))
                })
            }
            return JsonObject(m)
        }

        /** A finished slave update recorded: "whd.update" becomes "whd.updated" (slave, from, to), as the screens and
         *  the web launcher do, so no device offers it again. Null if nothing is waiting. */
        fun withSlaveUpdated(rec: JsonObject): JsonObject? {
            val w = rec["whd"] as? JsonObject ?: return null
            val u = w["update"] as? JsonObject ?: return null
            val done = (u["slaves"] as? JsonArray ?: JsonArray(emptyList())).mapNotNull { s ->
                (s as? JsonObject)?.let { o -> JsonObject(o.filterKeys { it in setOf("slave", "from", "to") }) }
            }
            return JsonObject(rec + ("whd" to JsonObject(w - "update" + ("updated" to JsonArray(done)))))
        }
    }

    /** Puts [rec] (the title's whole record) at the rev [t] was read at. Returns the list's new version. */
    suspend fun put(t: CatalogTitle, rec: JsonObject): Int {
        mayWrite()
        val entry = t.entry ?: throw IllegalStateException("this title has no number in the list")
        val section = t.section
        val name = UUID.randomUUID().toString().replace("-", "").take(12) + ".json"
        val line = TitleList.compact(rec)
        upload(name, line.toByteArray(Charsets.UTF_8))
        val cmd = "$lib put $section/$entry ${t.libLetter ?: "-"} ${t.libRev ?: 0} $name"
        val r = shell.run(listOf(cmd))
        val reply = r.replies.firstOrNull() ?: throw IllegalStateException(r.failure?.description ?: "no answer from the system")
        val a = answer(reply.lines) ?: throw IllegalStateException("no answer to lib put: ${reply.lines.joinToString(" ").take(200)}")
        if (a.startsWith("ERROR: CHANGED") || a.startsWith("ERROR: EXISTS")) {
            host?.let { sync.syncSoon(it) }
            throw Changed("it was changed on another device")
        }
        if (!a.startsWith("OK ")) throw IllegalStateException(a)
        val v = a.removePrefix("OK ").trim().toIntOrNull() ?: throw IllegalStateException(a)
        val newLetter = TitleList.letter((rec["folder"] as? JsonPrimitive)?.content)
        val changes = mutableMapOf<String, Pair<Int, String?>>("$section/$newLetter" to (entry to "$entry\t$v\t$line"))
        t.libLetter?.takeIf { it != "-" && it != newLetter }?.let { changes["$section/$it"] = entry to null }
        val applied = sync.lock.withLock { sync.applyOwn(changes, v) }
        if (!applied) host?.let { sync.syncSoon(it) }
        return v
    }

    /** New pictures for [t] ([files] from [Pictures.files]) and its record with them: the files into its media folder on
     *  the card by FTP first (too big for the shell), then the record at the rev read; the phone's own sizes are kept in
     *  this phone's copy at once. A refused record leaves the new files unused on the card until a later save. */
    suspend fun putPictures(t: CatalogTitle, rec: JsonObject, files: Map<String, ByteArray>,
                            say: (String) -> Unit = {}): Int {
        mayWrite()
        val entry = t.entry ?: throw IllegalStateException("this title has no number in the list")
        val h = host ?: throw IllegalStateException("pictures go over WiFi: this system has no WiFi address")
        val dir = TitleList.mediaDir(t.section, entry)
        withContext(Dispatchers.IO) {
            val ftp = FtpClient(h)
            try {
                ftp.connect()
                if (t.libLetter != null) {         // a new title has nothing to revert to
                    say("Keeping the old pictures on this phone...")
                    keepForRevert(ftp, t, rec, dir, files.keys)
                }
                ftp.mkdirs("/$REMOTE/$dir")
                for ((i, e) in files.entries.withIndex()) {
                    val (name, data) = e
                    say("Sending the pictures to the card: ${i + 1} of ${files.size}...")
                    ftp.store("/$REMOTE/$dir/$name", data)
                    if (ftp.size("/$REMOTE/$dir/$name") != data.size.toLong()) {
                        throw IllegalStateException("$name did not arrive whole on the card")
                    }
                }
            } finally {
                ftp.close()
            }
        }
        say("Putting it in the title list...")
        val v = put(t, Pictures.withFiles(rec, dir, files))
        withContext(Dispatchers.IO) {
            val local = java.io.File(sync.root, dir).apply { mkdirs() }
            for ((name, data) in files) if (name.endsWith("-phone.jpg")) java.io.File(local, name).writeBytes(data)
        }
        sync.picturesChanged()
        return v
    }

    /** Where this phone keeps a title's pictures as they were before it first changed them (outside the list's copy,
     *  which "clear" deletes): `files/` the card's files it replaced, `absent.txt` the names that were not there,
     *  `media.json` the record's media then. Kept until Revert puts them back; a second change keeps the first's. */
    private fun undoDir(t: CatalogTitle) = java.io.File(sync.root.parentFile, "picture-undo/${t.section}/${t.entry}")

    fun canRevert(t: CatalogTitle) = t.entry != null && java.io.File(undoDir(t), "media.json").isFile

    private fun keepForRevert(ftp: FtpClient, t: CatalogTitle, rec: JsonObject, dir: String, names: Collection<String>) {
        val undo = undoDir(t)
        if (java.io.File(undo, "media.json").isFile) return
        val tmp = java.io.File(undo.path + ".tmp").apply { deleteRecursively(); java.io.File(this, "files").mkdirs() }
        val absent = mutableListOf<String>()
        for (name in names) {
            val size = ftp.size("/$REMOTE/$dir/$name")
            if (size == null) { absent += name; continue }
            val data = ftp.retrieveData("/$REMOTE/$dir/$name")
            if (data.size.toLong() != size) throw IllegalStateException("could not keep the old $name (nothing was changed)")
            java.io.File(tmp, "files/$name").writeBytes(data)
        }
        java.io.File(tmp, "absent.txt").writeText(absent.joinToString("\n"))
        java.io.File(tmp, "media.json").writeText((rec["media"] ?: kotlinx.serialization.json.JsonNull).toString())
        undo.deleteRecursively()
        undo.parentFile?.mkdirs()
        if (!tmp.renameTo(undo)) throw IllegalStateException("could not keep the old pictures (nothing was changed)")
    }

    /** The pictures as they were before this phone first changed them, put back: the kept files onto the card, the
     *  ones that were not there deleted, the record's media as it was (with a new stamp, so every copy fetches them
     *  again); [rec] is the record as it is now (its text details stay). Refused like any save if another device
     *  changed the title meanwhile; the kept pictures stay until a revert goes through. */
    suspend fun revertPictures(t: CatalogTitle, rec: JsonObject): Int {
        mayWrite()
        val entry = t.entry ?: throw IllegalStateException("this title has no number in the list")
        val h = host ?: throw IllegalStateException("pictures go over WiFi: this system has no WiFi address")
        val undo = undoDir(t)
        val dir = TitleList.mediaDir(t.section, entry)
        val (files, absent, oldMedia) = withContext(Dispatchers.IO) {
            val files = java.io.File(undo, "files").listFiles().orEmpty().filter { it.isFile }.associate { it.name to it.readBytes() }
            val absent = java.io.File(undo, "absent.txt").readText().lines().filter { it.isNotBlank() }
            val media = kotlinx.serialization.json.Json.parseToJsonElement(java.io.File(undo, "media.json").readText()) as? JsonObject
            Triple(files, absent, media)
        }
        withContext(Dispatchers.IO) {
            val ftp = FtpClient(h)
            try {
                ftp.connect()
                ftp.mkdirs("/$REMOTE/$dir")
                for ((name, data) in files) {
                    ftp.store("/$REMOTE/$dir/$name", data)
                    if (ftp.size("/$REMOTE/$dir/$name") != data.size.toLong()) {
                        throw IllegalStateException("$name did not arrive whole on the card")
                    }
                }
                for (name in absent) ftp.delete("/$REMOTE/$dir/$name")
            } finally {
                ftp.close()
            }
        }
        val m = LinkedHashMap<String, kotlinx.serialization.json.JsonElement>(rec)
        if (oldMedia == null) m.remove("media")
        else m["media"] = JsonObject(LinkedHashMap(oldMedia).apply { put("stamp", JsonPrimitive(Pictures.stamp(files + mapOf("revert" to absent.joinToString().toByteArray())))) })
        val v = put(t, JsonObject(m))
        withContext(Dispatchers.IO) {
            val local = java.io.File(sync.root, dir)
            for ((name, data) in files) if (name.endsWith("-phone.jpg")) { local.mkdirs(); java.io.File(local, name).writeBytes(data) }
            undo.deleteRecursively()
        }
        sync.picturesChanged()
        return v
    }

    /** Remove [t] (as the web launcher's Remove): refused, with nothing changed, when one of its disks is in a drive or
     *  another device changed it since it was read; else out of the list (the Pico also deletes its pictures, pad
     *  mapping and favourite), then its own disks deleted from the card. Returns what happened to the disks. */
    suspend fun remove(t: CatalogTitle): String {
        val entry = t.entry ?: throw IllegalStateException("this title has no number in the list")
        val letter = t.libLetter ?: throw IllegalStateException("this title is not in the list")
        val h = host ?: throw IllegalStateException("its disks are deleted over WiFi: this system has no WiFi address")
        val disks = ownDisks(t)
        if (disks.isNotEmpty()) {
            val d = shell.run(listOf("drives"))
            val reply = d.replies.firstOrNull() ?: throw IllegalStateException(d.failure?.description ?: "no answer from the system")
            val want = disks.associateBy { it.lowercase() }
            val busy = com.davidclark.retronano.play.Steps.parseDrives(reply.lines).filter { (_, p) -> p.trim('/').lowercase() in want }
            if (busy.isNotEmpty()) {
                throw IllegalStateException(busy.entries.joinToString(", ") { (n, p) ->
                    "${p.substringAfterLast('/')} is in ${if (n < 4) "DF$n" else "DH${n - 4}"}"
                } + ": eject it (or play something else) first. Nothing was changed.")
            }
        }
        val r = shell.run(listOf("$lib remove ${t.section}/$entry $letter ${t.libRev ?: 0}"))
        val reply = r.replies.firstOrNull() ?: throw IllegalStateException(r.failure?.description ?: "no answer from the system")
        val a = answer(reply.lines) ?: throw IllegalStateException("no answer to lib remove: ${reply.lines.joinToString(" ").take(200)}")
        if (a.startsWith("ERROR: CHANGED")) {
            sync.syncSoon(h)
            throw Changed("it was changed on another device")
        }
        if (!a.startsWith("OK ")) throw IllegalStateException(a)
        val v = a.removePrefix("OK ").trim().toIntOrNull() ?: throw IllegalStateException(a)
        val applied = sync.lock.withLock { sync.applyOwn(mapOf("${t.section}/$letter" to (entry to null)), v) }
        if (!applied) sync.syncSoon(h)
        withContext(Dispatchers.IO) { undoDir(t).deleteRecursively() }
        if (disks.isEmpty()) return "It had no disks of its own."
        return withContext(Dispatchers.IO) {
            val ftp = FtpClient(h)
            val gone = mutableListOf<String>(); val missing = mutableListOf<String>()
            try {
                ftp.connect()
                for (p in disks) if (ftp.delete("/$p")) gone += p else missing += p
                "${gone.size} disk(s) deleted from the card" + if (missing.isEmpty()) "." else "; ${missing.size} were not there."
            } catch (e: Exception) {
                "Removed from the list, but its disks could not all be deleted (${e.message}): ${disks.joinToString()}"
            } finally {
                ftp.close()
            }
        }
    }

    /** Add a new title (as the web launcher's Add): its disks onto the card (read back to check), a number from the
     *  Pico, its pictures in every size (or a drawn floppy icon), then its record. Refused, with nothing changed, when
     *  the section has a title of that name or the card already has a disk of that name. [say] reports each step.
     *  Returns the new title. */
    suspend fun add(section: String, d: Details, profile: String?, disks: List<ByteArray>, pictures: Map<String, ByteArray>,
                    existing: List<CatalogTitle>, say: (String) -> Unit,
                    /** A manual found by the look-up: its PDF's address and label (no page pictures: the 10" shows none). */
                    manual: Pair<String, String>? = null): CatalogTitle {
        mayWrite()
        val dirTop = DISK_DIRS[section] ?: throw IllegalStateException("only games, demos and utilities can be added")
        val h = host ?: throw IllegalStateException("disks go over WiFi: this system has no WiFi address")
        if (disks.isEmpty()) throw IllegalStateException("Choose its disks.")
        val letter = folderOf(d.title)
        val key = "$letter/${d.title}"
        existing.firstOrNull { it.key.equals(key, ignoreCase = true) || it.title.equals(d.title, ignoreCase = true) }?.let {
            throw IllegalStateException("${section.replaceFirstChar { c -> c.uppercase() }} already has ${it.title}: use its Edit.")
        }
        val names = diskNames(d.title, disks.size)
        val paths = names.map { "$dirTop/$letter/$it" }
        val machine = profile ?: machineFor(d.aga, disks[0])?.also { say("Disk 1 needs Kickstart 2.0 or later: machine $it") }
        withContext(Dispatchers.IO) {
            val ftp = FtpClient(h)
            val written = mutableListOf<String>()      // only what this add put there is ever deleted again
            try {
                ftp.connect()
                paths.firstOrNull { ftp.size("/$it") != null }?.let {
                    // someone else's disk: refused and left alone (before 2026-12-10 the catch below deleted it)
                    throw IllegalStateException("the card already has /$it: nothing was changed")
                }
                ftp.mkdirs("/$dirTop/$letter")
                for ((i, p) in paths.withIndex()) {
                    val of = "disk ${i + 1} of ${paths.size}"
                    val kb = disks[i].size / 1024
                    say("Copying $of to the card: 0 of $kb KB")
                    written.add(p)                     // before the copy: a half-copied disk is ours to delete too
                    ftp.store("/$p", disks[i]) { n ->
                        say(if (n < disks[i].size) "Copying $of to the card: ${n / 1024} of $kb KB"
                            else "Copying $of: waiting for the card to finish writing...")
                    }
                    say("Checking $of on the card...")
                    if (!ftp.retrieveData("/$p").contentEquals(disks[i])) throw IllegalStateException("/$p did not arrive whole on the card")
                }
            } catch (e: Exception) {
                runCatching { for (p in written) ftp.delete("/$p") }    // none left half-added
                throw e
            } finally {
                ftp.close()
            }
        }
        try {
            say("Getting its number in the title list...")
            val n = newEntry(section)
            val m = LinkedHashMap<String, kotlinx.serialization.json.JsonElement>()
            m["title"] = JsonPrimitive(d.title); m["entry"] = JsonPrimitive(n); m["section"] = JsonPrimitive(section)
            m["folder"] = JsonPrimitive(letter); m["key"] = JsonPrimitive(key); m["lang"] = JsonPrimitive("en")
            m["aga"] = JsonPrimitive(d.aga)
            machine?.let { m["profile"] = JsonPrimitive(it) }
            m["disks"] = JsonArray(paths.mapIndexed { i, p ->
                JsonObject(mapOf("label" to JsonPrimitive("${i + 1}"), "path" to JsonPrimitive(p)))
            })
            for ((k, v) in listOf("description" to d.description, "year" to d.year, "publisher" to d.publisher,
                    "developer" to d.developer)) if (v.isNotEmpty()) m[k] = JsonPrimitive(v)
            manual?.let { (url, label) -> m["manual"] = JsonObject(mapOf("url" to JsonPrimitive(url), "label" to JsonPrimitive(label))) }
            m["added"] = JsonPrimitive(true)
            val rec = JsonObject(m)
            val files = pictures.ifEmpty { Pictures.drawnIcons() }
            val t = CatalogTitle.fromRecord(section, letter, n, 0, rec).copy(libLetter = null, libRev = 0)
            putPictures(t, rec, files, say)
            say("Added as $section/$n")
            return t
        } catch (e: Exception) {
            withContext(Dispatchers.IO) {          // its disks off the card again: the title did not go in
                val ftp = FtpClient(h)
                try { ftp.connect(); for (p in paths) ftp.delete("/$p") } catch (_: Exception) {} finally { ftp.close() }
            }
            throw e
        }
    }

    /** Replaces the list's system.json (`lib system <file> <rev>`) at the version this phone's copy has; another
     *  device's change in between is refused ([Changed]). */
    suspend fun putSystem(sys: JsonObject): Int {
        mayWrite()
        val name = UUID.randomUUID().toString().replace("-", "").take(12) + ".json"
        upload(name, (sys.toString() + "\n").toByteArray(Charsets.UTF_8))
        val r = shell.run(listOf("$lib system $name ${sync.local().system}"))
        val reply = r.replies.firstOrNull() ?: throw IllegalStateException(r.failure?.description ?: "no answer from the system")
        val a = answer(reply.lines) ?: throw IllegalStateException("no answer to lib system")
        host?.let { sync.syncSoon(it) }
        if (a.startsWith("ERROR: CHANGED")) throw Changed("the system settings were changed on another device")
        if (!a.startsWith("OK ")) throw IllegalStateException(a)
        return a.removePrefix("OK ").trim().toIntOrNull() ?: throw IllegalStateException(a)
    }

    /** The next free number in [section] (`lib newentry`). */
    suspend fun newEntry(section: String): Int {
        val r = shell.run(listOf("$lib newentry $section"))
        val reply = r.replies.firstOrNull() ?: throw IllegalStateException(r.failure?.description ?: "no answer from the system")
        val a = answer(reply.lines) ?: throw IllegalStateException("no answer to lib newentry")
        if (!a.startsWith("OK ")) throw IllegalStateException(a)
        return a.removePrefix("OK ").trim().toIntOrNull() ?: throw IllegalStateException(a)
    }

    /** The record into `incoming/<name>` on the card: by FTP, else in pieces over the shell. */
    private suspend fun upload(name: String, body: ByteArray) {
        if (host != null) {
            val ok = withContext(Dispatchers.IO) {
                val ftp = FtpClient(host)
                try {
                    ftp.connect()
                    ftp.mkdirs("/$REMOTE/incoming")
                    ftp.store("/$REMOTE/incoming/$name", body)
                    ftp.size("/$REMOTE/incoming/$name") == body.size.toLong()
                } catch (_: Exception) {
                    false
                } finally {
                    ftp.close()
                }
            }
            if (ok) return
        }
        val pieces = (body.indices step PIECE).map { off ->
            "$lib write $name $off " + Base64.getEncoder().encodeToString(body.copyOfRange(off, minOf(body.size, off + PIECE)))
        }
        val r = shell.run(pieces) { reply -> answer(reply.lines)?.startsWith("OK") != true }
        if (r.replies.size != pieces.size || r.replies.any { answer(it.lines)?.startsWith("OK") != true }) {
            throw IllegalStateException("the record did not reach the card: ${r.failure?.description ?: r.replies.lastOrNull()?.lines?.joinToString(" ") ?: "no answer"}")
        }
    }
}
