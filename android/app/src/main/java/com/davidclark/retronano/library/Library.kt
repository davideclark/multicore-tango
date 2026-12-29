package com.davidclark.retronano.library

import android.graphics.BitmapFactory
import android.util.LruCache
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asImageBitmap
import com.davidclark.retronano.play.ShellRunner
import com.davidclark.retronano.play.Steps
import com.davidclark.retronano.sync.isSafePath
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import java.io.File

/** A system's titles, read from this phone's copy of its title list (`Launcher/library/`, kept by LibrarySync). */
class Library(val root: File, val acorn: Boolean = false, private val demoWhd: () -> String? = { null }) {
    var index by mutableStateOf<CatalogIndex?>(null)
        private set
    var sections by mutableStateOf<Map<String, List<CatalogTitle>>>(emptyMap())
        private set
    /** The list's system.json: the machines, Play WHDLoad's machine. */
    var system by mutableStateOf(SystemInfo.NONE)
        private set
    var error by mutableStateOf<String?>(null)
        private set
    /** Changes when bundles arrive, so pictures shown as missing are looked for again. */
    var picturesGeneration by mutableIntStateOf(0)
        private set

    val isLoaded get() = index != null

    /** The Acorn list's system.json, and every disk's title by its number (the pages show only those marked "more"). */
    var acornSystem by mutableStateOf<com.davidclark.retronano.play.AcornSystem?>(null)
        private set
    var acornDisks by mutableStateOf<Map<Int, CatalogTitle>>(emptyMap())
        private set
    /** Disks being added, or whose adding was cut off. */
    var acornAdding by mutableStateOf<Map<Int, CatalogTitle>>(emptyMap())
        private set
    private class Loaded(val index: CatalogIndex, val sections: Map<String, List<CatalogTitle>>, val system: SystemInfo,
                         val acorn: com.davidclark.retronano.play.AcornSystem?, val disks: Map<Int, CatalogTitle>,
                         val adding: Map<Int, CatalogTitle>)

    private var loadedStamp: Long? = null
    private var loadedPackStamp: Map<String, Long> = emptyMap()
    @Volatile private var packed: Map<String, Triple<File, Long, Int>> = emptyMap()
    private val images = object : LruCache<String, ImageBitmap>(48 * 1024 * 1024) {
        override fun sizeOf(key: String, value: ImageBitmap) = value.width * value.height * 4
    }

    private fun packFiles(): List<File> =
        File(root, "packs").walkTopDown().filter { it.isFile && it.extension == "pack" }.toList()

    /** Reads the list again if the copy changed since the last load (version.txt is written last by every change),
     *  and the bundles' indexes if a bundle arrived. */
    suspend fun reloadIfChanged() {
        val stamp = withContext(Dispatchers.IO) { File(root, "version.txt").let { if (it.isFile) it.lastModified() else 0L } }
        if (stamp != loadedStamp) {
            load()
            loadedStamp = stamp
        }
        val ps = withContext(Dispatchers.IO) { packFiles().associate { it.path to it.lastModified() } }
        if (ps != loadedPackStamp) {
            val map = withContext(Dispatchers.IO) {
                val m = mutableMapOf<String, Triple<File, Long, Int>>()
                for (path in ps.keys.sorted()) {
                    val f = File(path)
                    val idx = try { PicturePack.readIndex(f) } catch (_: Exception) { continue }
                    for ((name, e) in idx.files) m[name] = Triple(f, idx.dataStart + e.offset, e.size)
                }
                m
            }
            packed = map
            images.evictAll()
            loadedPackStamp = ps
            picturesGeneration++
        }
    }

    /** Pictures that arrived as their own files (a sync): looked for again. */
    fun picturesArrived() { images.evictAll(); picturesGeneration++ }

    suspend fun load() {
        val r = withContext(Dispatchers.IO) {
            try {
                val vf = File(root, "version.txt")
                if (!vf.exists()) return@withContext Result.success(null)   // not synced yet
                val versions = TitleList.Versions.parse(vf.readText())
                val sysText = File(root, "system.json").takeIf { it.isFile }?.readText()
                val sys = sysText?.let { SystemInfo.parse(it) } ?: SystemInfo.NONE
                val disks = mutableMapOf<Int, CatalogTitle>()
                val adding = mutableMapOf<Int, CatalogTitle>()
                val secs = mutableMapOf<String, MutableList<CatalogTitle>>()
                for (key in versions.keys.keys) {
                    val f = File(root, "$key.txt")
                    if (!f.isFile) continue
                    val section = key.substringBefore('/')
                    val letter = key.substringAfter('/')
                    for (line in TitleList.parseLetterFile(f.readText())) {
                        val t = try { CatalogTitle.fromRecord(section, letter, line.entry, line.rev, line.record()) }
                        catch (_: Exception) { continue }
                        if (acorn) {
                            if (section == "disks" && AcornTitles.isAdding(t)) adding[line.entry] = t
                            val a = AcornTitles.forPages(t) ?: continue
                            if (section == "disks") a.entry?.let { disks[it] = a }
                            if (section == "disks" && !AcornTitles.isMore(a)) continue
                            secs.getOrPut(section) { mutableListOf() } += a
                            continue
                        }
                        secs.getOrPut(section) { mutableListOf() } += t
                    }
                }
                // the web launcher's order: by folder, then name; the demos (and Workbench) by number within a folder
                val known = if (acorn) null else demoWhd()?.let { DemoWhd.parse(it) }
                val sorted = (if (known == null) secs else DemoWhd.fill(secs, known)).mapValues { (sid, list) ->
                    if (sid == "demos" || sid == "workbench") list.sortedWith(compareBy({ it.folder ?: "" }, { it.entry ?: 0 }))
                    else list.sortedWith(compareBy({ it.folder ?: "" }, { it.title.lowercase() }))
                }
                val idx = CatalogIndex(1, sys.name, sys.host,
                    (if (acorn) TitleList.ACORN_SECTIONS else TitleList.SECTIONS).filter { (sid, _) -> sorted[sid]?.isNotEmpty() == true }
                        .map { (sid, name) -> CatalogIndex.Section(sid, name, sorted[sid]?.size ?: 0, "$sid") },
                    sys.profiles, sys.whd)
                Result.success(Loaded(idx, sorted, sys, sysText?.takeIf { acorn }?.let { com.davidclark.retronano.play.AcornSystem.parse(it) }, disks, adding))
            } catch (e: Exception) {
                Result.failure(e)
            }
        }
        r.onSuccess { v ->
            index = v?.index; sections = v?.sections ?: emptyMap(); system = v?.system ?: SystemInfo.NONE; error = null
            acornSystem = v?.acorn; acornDisks = v?.disks ?: emptyMap(); acornAdding = v?.adding ?: emptyMap()
            images.evictAll()
        }.onFailure { e ->
            error = "The title list could not be read: ${e.message}"
            index = null; sections = emptyMap()
        }
    }

    fun titles(section: String) = sections[section] ?: emptyList()

    /** The title as the list has it now (a page follows changes made on any device); null if it went. */
    fun current(t: CatalogTitle): CatalogTitle? =
        if (t.entry == null) t else if (t.section == "disks") acornDisks[t.entry] else titles(t.section).firstOrNull { it.entry == t.entry }

    /** A picture from storage, if it has been synced: from its bundle or its own file.
     *  [maxSide]: decode at about this many pixels on the longer side (grid cells use a smaller copy). */
    suspend fun image(rel: String?, maxSide: Int = 0): ImageBitmap? {
        if (rel == null || !isSafePath(rel)) return null
        val key = "$rel@$maxSide"
        images.get(key)?.let { return it }
        return withContext(Dispatchers.IO) {
            val bytes = packed[rel]?.let { (f, at, size) -> PicturePack.read(f, at, size) }
                ?: File(root, rel).takeIf { it.isFile }?.readBytes()
                ?: return@withContext null
            val opts = BitmapFactory.Options()
            if (maxSide > 0) {
                val b = BitmapFactory.Options().apply { inJustDecodeBounds = true }
                BitmapFactory.decodeByteArray(bytes, 0, bytes.size, b)
                var s = 1
                while (maxOf(b.outWidth, b.outHeight) / (s * 2) >= maxSide) s *= 2
                opts.inSampleSize = s
            }
            BitmapFactory.decodeByteArray(bytes, 0, bytes.size, opts)?.asImageBitmap()?.also { images.put(key, it) }
        }
    }

    /** Play WHDLoad's machine (system.json "whd"). */
    val whdMachine: CatalogIndex.WhdMachine? get() = system.whd

    fun search(q: String): List<CatalogTitle> {
        val k = TitleSearch.key(q)                 // the shared search rule (tools/search_cases.json)
        if (k.isEmpty()) return emptyList()
        return (index?.sections ?: emptyList()).flatMap { titles(it.id) }.filter { TitleSearch.matchesKey(it.title, k) }
    }
}

/**
 * What the Disks parts of the pages show, read from the Pico in one batch, as `web/server.py` `disks_state()`:
 * the floppies in DF0-DF3, how many drives the Amiga has now (`set` D=0-3), whether writing is enabled (`set` P=0),
 * and My disks (`ls Saved`).
 */
class DriveState {
    var drives by mutableStateOf(listOf("", "", "", ""))
        private set
    /** The drives the Amiga has now (D + 1). */
    var count by mutableIntStateOf(2)
        private set
    var writable by mutableStateOf(false)
        private set
    var myDisks by mutableStateOf<List<String>>(emptyList())
        private set
    var moreDisks by mutableStateOf(false)
        private set
    var loaded by mutableStateOf(false)
        private set
    var error by mutableStateOf<String?>(null)
        private set
    var busy by mutableStateOf(false)
        private set
    /** The drive the disk buttons act on. */
    var selected by mutableIntStateOf(0)

    suspend fun refresh(shell: ShellRunner) {
        busy = true
        try {
            val r = shell.run(listOf("ls ${Steps.SAVED_DIR}", "drives", "set"))
            if (r.failure != null || r.replies.size != 3) {
                error = r.failure?.description ?: "No answer from the system."
                return
            }
            val names = mutableListOf<String>()
            var more = false
            for (l in r.replies[0].lines) {
                if (l == "OK" || l.startsWith("OK ")) more = l.contains(" more")
                else if (l.lowercase().endsWith(".adf") && l.length > 4 && '/' !in l && ':' !in l) names += l.dropLast(4)
            }
            moreDisks = more
            myDisks = names.sortedWith(String.CASE_INSENSITIVE_ORDER)
            val inDrive = Steps.parseDrives(r.replies[1].lines)
            drives = (0..3).map { inDrive[it] ?: "" }
            val opts = Steps.parseOptions(r.replies[2].lines)
            count = ((opts["D"] ?: 1) + 1).coerceIn(1, 4)
            writable = opts["P"] == 0
            loaded = true
            error = null
        } finally {
            busy = false
        }
    }

    /** "empty", "my disk "Saves"", or the card path. */
    fun describe(drive: Int): String {
        val p = drives[drive]
        if (p.isEmpty()) return "empty"
        val prefix = Steps.SAVED_DIR + "/"
        if (p.startsWith(prefix) && p.lowercase().endsWith(".adf")) return "my disk \"${p.drop(prefix.length).dropLast(4)}\""
        return p
    }
}
