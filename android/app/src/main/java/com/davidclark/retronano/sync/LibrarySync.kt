package com.davidclark.retronano.sync

import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import com.davidclark.retronano.library.TitleList
import com.davidclark.retronano.library.TitleList.Versions
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import java.io.File
import java.io.FileOutputStream
import java.util.concurrent.atomic.AtomicLong

/**
 * This phone's copy of a system's title list (`Launcher/library/` on the Tang's card), kept by FTP as the web
 * launcher's web/cardlib.py does (docs/master-title-list-design-2026-12-07.md):
 *
 * * `version.txt` first: the same version, nothing to do. Otherwise `system.json` when its line changed, and each
 *   letter file whose version changed; letter files gone from the list are deleted; `version.txt` is written last, so a
 *   sync cut off is simply done again.
 * * Then the phone-size pictures the copy has no file for: the base library's bundles (`packs/<section>/<L>.pack`,
 *   about 100 MB in all, once) and a later title's own `cover-phone.jpg` / `shot-phone.jpg`. A picture cut off is
 *   resumed (FTP REST) next time.
 * * This phone's own changes go into the copy straight away ([applyOwn]) when nothing else changed in between.
 */
class LibrarySync(val root: File, private val scope: CoroutineScope? = null, val remote: String = TitleList.REMOTE,
                  /** False while the board runs an Acorn that a look at the card would restart (an old core). */
                  private val allowed: () -> Boolean = { true }) {
    private val REMOTE get() = remote

    var state by mutableStateOf<SyncState>(SyncState.Idle)
        private set
    var filesTotal by mutableIntStateOf(0)
        private set
    var filesDone by mutableIntStateOf(0)
        private set
    var bytesTotal by mutableLongStateOf(0)
        private set
    private var bytesCompleted by mutableLongStateOf(0)
    private val bytesCurrentAtomic = AtomicLong(0)
    val bytesDone get() = bytesCompleted + bytesCurrentAtomic.get()
    var current by mutableStateOf<String?>(null)
        private set
    var startedAt by mutableStateOf<Long?>(null)
        private set
    var finishedAt by mutableStateOf<Long?>(null)
        private set
    var log by mutableStateOf<List<String>>(emptyList())
        private set
    /** The version of the copy (0: none yet). Changes whenever the copy does: the pages read it again. */
    var version by mutableIntStateOf(0)
        private set
    /** Bumped when pictures arrive, so pictures shown as missing are looked for again. */
    var picturesGeneration by mutableIntStateOf(0)
        private set
    /** Pictures this phone made and put in the copy itself (an edit's new pictures). */
    fun picturesChanged() { picturesGeneration++ }
    /** When the card was last asked (a quick check every [CHECK_EVERY_MS] while a page is open). */
    private var checkedAt = 0L

    /** Held while the copy is written: a sync and this phone's own change never write it at once. */
    val lock = Mutex()
    @Volatile private var stopRequested = false
    @Volatile private var ftp: FtpClient? = null

    companion object {
        const val MAX_RETRIES = 5
        const val RETRY_DELAY_MS = 5000L
        const val CHECK_EVERY_MS = 15_000L
        private const val PICTURES_DONE = "pictures.txt"
        private val PACK = Regex("\"phone\":\"(packs/[^\"]+)\"")
    }

    init { version = local().top }

    val isActive get() = state is SyncState.Running || state is SyncState.Retrying
    val isProblem get() = state is SyncState.Failed
    val hasCopy get() = File(root, "version.txt").isFile

    fun local(): Versions = try { Versions.parse(File(root, "version.txt").readText()) } catch (_: Exception) { Versions.NONE }

    fun elapsedMs(now: Long = System.currentTimeMillis()): Long? = startedAt?.let { (finishedAt ?: now) - it }

    private fun addLog(s: String) { log = (log + s).takeLast(200) }

    fun stop() {
        stopRequested = true
        val f = ftp
        if (f != null) Thread { f.abort() }.start()
    }

    /** A quick look at the card at most every 15 s (the pages call it while open); a change is fetched at once.
     *  It runs in the app's scope, never the page's: leaving the page must not cut a download off half-way. */
    fun check(host: String) {
        if (!allowed() || running.get() || checking || System.currentTimeMillis() - checkedAt < CHECK_EVERY_MS) return
        syncSoon(host)
    }

    /** A quiet sync now, in the app's scope (after this phone's own change, when the copy could not be patched). */
    fun syncSoon(host: String) {
        val s = scope ?: return
        if (checking) return
        checking = true
        s.launch { try { sync(host, quiet = true) } finally { checking = false } }
    }
    @Volatile private var checking = false

    /**
     * Brings the copy up to the card's list. [quiet]: a routine check, shown only if it finds work. True if the copy
     * changed.
     */
    suspend fun sync(host: String, quiet: Boolean = false): Boolean {
        // one at a time, quiet checks included (two fetched the same bundle side by side)
        if (!running.compareAndSet(false, true)) return false
        try { return syncOnce(host, quiet) } finally { running.set(false) }
    }
    private val running = java.util.concurrent.atomic.AtomicBoolean(false)

    /** The last try could not reach the system at all (no connection made), not a connection cut off part-way. */
    @Volatile var unreachable = false
        private set

    private suspend fun syncOnce(host: String, quiet: Boolean): Boolean {
        stopRequested = false
        filesTotal = 0; filesDone = 0; bytesTotal = 0; bytesCompleted = 0; bytesCurrentAtomic.set(0)
        current = null; stepFrom = null; pictureStep = "Fetching pictures"
        if (!quiet) {
            state = SyncState.Running
            startedAt = System.currentTimeMillis(); finishedAt = null
            log = emptyList()
        }
        var failures = 0
        var changed = false
        try {
            while (true) {
                val client = FtpClient(host)
                ftp = client
                var connected = false
                try {
                    lock.withLock {
                        withContext(Dispatchers.IO) { root.mkdirs(); client.connect() }
                        connected = true
                        unreachable = false
                        checkedAt = System.currentTimeMillis()
                        changed = lists(client, quiet) || changed
                    }
                    pictures(client)
                    break
                } catch (e: CancellationException) {
                    throw e
                } catch (e: Exception) {
                    withContext(Dispatchers.IO) { client.close() }
                    checkedAt = System.currentTimeMillis()
                    unreachable = !connected
                    if (stopRequested) break
                    failures++
                    val retry = isRetryable(e) && failures <= MAX_RETRIES && !(quiet && state !is SyncState.Running)
                    if (!retry) {
                        if (quiet && state !is SyncState.Running) return changed   // a routine check: quietly
                        state = if (!connected && isRetryable(e))
                            SyncState.Failed("Can't reach the system over WiFi ($host). Is the phone on the same WiFi network as the system?")
                        else if (!isRetryable(e)) SyncState.Failed(explain(e, host))
                        else SyncState.Paused("The connection kept dropping ($MAX_RETRIES tries).")
                        addLog(e.message ?: e.toString())
                        return changed
                    }
                    addLog((if (connected) "Connection dropped" else "Can't reach the system at $host") +
                        " (${e.message}); trying again in ${RETRY_DELAY_MS / 1000} s, try $failures of $MAX_RETRIES")
                    state = SyncState.Retrying(failures, MAX_RETRIES, System.currentTimeMillis() + RETRY_DELAY_MS)
                    val until = System.currentTimeMillis() + RETRY_DELAY_MS
                    while (System.currentTimeMillis() < until && !stopRequested) delay(200)
                    if (stopRequested) break
                    state = SyncState.Running
                }
            }
            if (stopRequested) {
                state = SyncState.Stopped
                addLog("Stopped. Everything fetched is kept: Carry on continues from here.")
            } else if (!quiet || state is SyncState.Running) {
                state = SyncState.Done
                addLog("Up to date (version $version).")
            }
            return changed
        } finally {
            val f = ftp
            ftp = null
            if (f != null) withContext(NonCancellable + Dispatchers.IO) { f.close() }
            current = null
            // never left "running" with nothing running (a cancelled sync): the next one may start
            if (isActive) state = SyncState.Stopped
            if (!quiet || startedAt != null && finishedAt == null) finishedAt = System.currentTimeMillis()
        }
    }

    /** version.txt, system.json and the letter files. True if the copy changed. */
    private suspend fun lists(client: FtpClient, quiet: Boolean): Boolean = withContext(Dispatchers.IO) {
        val vtext = try {
            String(client.retrieveData("/$REMOTE/version.txt"), Charsets.UTF_8)
        } catch (e: FtpError.Reply) {
            if (e.code == 550) throw FtpError.Protocol("this system's card has no title list yet (/$REMOTE)")
            throw e
        }
        val remote = Versions.parse(vtext)
        if (remote.top <= 0) throw FtpError.Protocol("the title list's version.txt could not be read")
        val local = local()
        if (remote.top == local.top && hasCopy) return@withContext false
        val again = remote.top < local.top          // a different (older) card: take everything again
        val wanted = buildList {
            if (again || remote.system != local.system || !File(root, "system.json").isFile) add("system.json")
            for ((k, v) in remote.keys) if (again || local.keys[k] != v || !File(root, "$k.txt").isFile) add("$k.txt")
        }
        if (quiet && state !is SyncState.Running) {
            withContext(Dispatchers.Main) { state = SyncState.Running; startedAt = System.currentTimeMillis(); finishedAt = null }
        }
        withContext(Dispatchers.Main) { filesTotal += wanted.size }
        val media = MediaWatch()
        for (rel in wanted) {
            if (stopRequested) throw FtpError.Closed()
            withContext(Dispatchers.Main) { current = rel }
            val data = client.retrieveData("/$REMOTE/$rel")
            if (rel != "system.json") media.before(rel)
            write(rel, data)
            if (rel != "system.json") media.after(rel)
            withContext(Dispatchers.Main) { filesDone++ }
        }
        media.dropReplaced()
        for (k in local.keys.keys) if (k !in remote.keys) File(root, "$k.txt").delete()
        write("version.txt", vtext.toByteArray(Charsets.UTF_8))           // last: a sync cut off is done again
        withContext(Dispatchers.Main) {
            version = remote.top
            addLog("Title list: version ${local.top} -> ${remote.top}, ${wanted.size} file(s) fetched")
        }
        true
    }

    /** Titles whose pictures were replaced while letter files were written: their phone pictures in the copy go, so
     *  the next picture check fetches them again (a replaced picture keeps its file name; its record's media changes). */
    private inner class MediaWatch {
        private val before = HashMap<String, MutableMap<Int, String>>()
        private val after = HashMap<String, MutableMap<Int, String>>()
        private fun read(rel: String) = File(root, rel).takeIf { it.isFile }?.let { TitleList.mediaOf(it.readText()) } ?: emptyMap()
        fun before(rel: String) { before.getOrPut(rel.substringBefore('/')) { HashMap() } += read(rel) }
        fun after(rel: String) { after.getOrPut(rel.substringBefore('/')) { HashMap() } += read(rel) }
        fun dropReplaced() {
            var any = false
            for ((section, now) in after) {
                for (e in TitleList.picturesChanged(before[section] ?: emptyMap(), now)) {
                    File(root, TitleList.mediaDir(section, e)).deleteRecursively()
                    any = true
                }
            }
            if (any) File(root, PICTURES_DONE).delete()
        }
    }

    /** The phone-size pictures the copy has no file for yet. */
    private suspend fun pictures(client: FtpClient) {
        val top = local().top
        val done = File(root, PICTURES_DONE)
        if (done.isFile && done.readText().trim() == top.toString()) return
        val wanted = withContext(Dispatchers.IO) {
            // leftovers of a download whose file is in place (two syncs at once, before 2026-12-09)
            root.walkTopDown().filter { it.name.endsWith(".part") && File(it.path.removeSuffix(".part")).isFile }.forEach { it.delete() }
            picturesWanted().filter { !File(root, it).isFile }
        }
        if (wanted.isNotEmpty()) {
            if (state !is SyncState.Running) {
                state = SyncState.Running; startedAt = System.currentTimeMillis(); finishedAt = null
            }
            // the bundles first: they hold most of the pictures. A single picture's size is asked only when it is fetched:
            // asking for all 2,449 at once took over 4 minutes with nothing to show for it (2026-12-24)
            val (bundles, singles) = wanted.partition { it.startsWith("packs/") }
            if (bundles.isNotEmpty()) fetchAll("Fetching picture bundles", bundles, top, client, sizesFirst = true, showEvery = 1)
            if (singles.isNotEmpty()) fetchAll("Fetching later pictures", singles, top, client, sizesFirst = false, showEvery = 100)
            runs.clear()
            picturesGeneration++
        }
        withContext(Dispatchers.IO) { done.writeText("$top\n") }
    }

    /** One kind of picture files, with its own count: "Fetching picture bundles: 12 of 55". [showEvery]: so many files
     *  arrived, the pages look for their pictures again. */
    private suspend fun fetchAll(name: String, wanted: List<String>, top: Int, client: FtpClient, sizesFirst: Boolean, showEvery: Int) {
        // a run cut off (connection dropped, then tried again; or Stop, then Carry on) carries on counting:
        // "250 of 1691", not back to "0 of 1441" (2026-12-16: looked like the download had started again)
        val run = runs[name]?.takeIf { it.top == top && it.files.containsAll(wanted) }
            ?: PictureRun(top, wanted.toSet()).also { runs[name] = it }
        filesTotal = 0; filesDone = 0; bytesTotal = 0; bytesCompleted = 0
        pictureStep = name
        if (sizesFirst) withContext(Dispatchers.IO) {
            for (rel in run.files) if (rel !in run.sizes) {
                if (stopRequested) throw FtpError.Closed()
                run.sizes[rel] = client.size("/$REMOTE/$rel")
            }
        }
        val have = run.files.filter { File(root, it).isFile }.toSet()
        filesTotal = run.files.size
        filesDone = have.size
        if (sizesFirst) {
            bytesTotal = run.sizes.values.sumOf { it ?: 0L }
            bytesCompleted = have.sumOf { run.sizes[it] ?: 0L }
        }
        stepFrom = Progress(System.currentTimeMillis(), filesDone, bytesCompleted)
        addLog("$name: ${filesTotal - filesDone} to fetch" + if (sizesFirst) " (${SyncText.mb(bytesTotal - bytesCompleted)})" else "")
        for (rel in run.files) {
            if (rel in have) continue
            if (stopRequested) throw FtpError.Closed()
            current = rel
            val size = if (rel in run.sizes) run.sizes[rel] else withContext(Dispatchers.IO) { client.size("/$REMOTE/$rel") }.also { run.sizes[rel] = it }
            if (size != null) fetch(rel, size, client)          // null: not on the card
            filesDone++
            if (filesDone % showEvery == 0) picturesGeneration++
        }
    }

    /** The files one step set out to fetch, kept until all steps finish; [sizes] null = not on the card. */
    private class PictureRun(val top: Int, val files: Set<String>) {
        val sizes = HashMap<String, Long?>()
    }
    private val runs = HashMap<String, PictureRun>()
    /** What the page calls the step that runs. */
    private var pictureStep by mutableStateOf("Fetching pictures")
    /** Where the step started, for the time left. */
    private class Progress(val at: Long, val files: Int, val bytes: Long)
    private var stepFrom: Progress? = null

    private fun timeLeft(now: Long): String? {
        val f = stepFrom ?: return null
        val left = SyncText.left(now - f.at, if (bytesTotal > 0) bytesDone - f.bytes else (filesDone - f.files).toLong(),
            if (bytesTotal > 0) bytesTotal - bytesDone else (filesTotal - filesDone).toLong()) ?: return null
        return "about ${SyncText.duration(left)} left"
    }

    /** Every picture file the copy's records name: bundles and later titles' own phone pictures. */
    fun picturesWanted(): List<String> {
        val out = linkedSetOf<String>()
        for ((key, _) in local().keys) {
            val f = File(root, "$key.txt")
            if (!f.isFile) continue
            val section = key.substringBefore('/')
            for (line in TitleList.parseLetterFile(f.readText())) {
                // a text match, not a parse of every record (this runs after every change)
                PACK.find(line.json)?.let { out += it.groupValues[1] }
                if (line.json.contains("\"phone_files\"")) {
                    val media = (try { line.record() } catch (_: Exception) { continue })["media"] as? JsonObject ?: continue
                    (media["phone_files"] as? JsonArray)?.forEach { n ->
                        (n as? JsonPrimitive)?.content?.let { out += "${TitleList.mediaDir(section, line.entry)}/$it" }
                    }
                }
            }
        }
        return out.filter { isSafePath(it) }
    }

    private suspend fun fetch(rel: String, size: Long, client: FtpClient) {
        withContext(Dispatchers.IO) {
            val final = File(root, rel)
            val part = File(final.path + ".part")
            if (final.isFile && final.length() == size) { part.delete(); return@withContext }
            final.parentFile?.mkdirs()
            var offset = if (part.isFile) part.length() else 0L
            if (offset > size) { part.delete(); offset = 0 }
            bytesCurrentAtomic.set(offset)
            try {
                if (offset < size) FileOutputStream(part, true).use { out ->
                    client.retrieve("/$REMOTE/$rel", offset) { b, n -> out.write(b, 0, n); bytesCurrentAtomic.addAndGet(n.toLong()) }
                }
                if (part.length() != size) { part.delete(); throw FtpError.Protocol("$rel: got ${part.length()} bytes, the card has $size") }
                if (final.exists()) final.delete()
                if (!part.renameTo(final)) throw FtpError.Protocol("could not move $rel into place")
            } finally {
                bytesCurrentAtomic.set(0)
            }
        }
        bytesCompleted += size
    }

    private fun write(rel: String, data: ByteArray) {
        val f = File(root, rel)
        f.parentFile?.mkdirs()
        val tmp = File(f.path + ".tmp")
        tmp.writeBytes(data)
        if (!tmp.renameTo(f)) { f.delete(); if (!tmp.renameTo(f)) throw FtpError.Protocol("could not write $rel") }
    }

    /**
     * This phone's own change, into the copy without reading anything back: the Pico answered version [v] and the copy
     * is at v - 1 (nothing else changed in between), so the new lines are known exactly (cardlib.py `_apply_own`).
     * [changes]: letter file key ("games/A") -> (entry, its new line, or null when it left that file). False: the caller
     * syncs instead. Call it holding [lock].
     */
    suspend fun applyOwn(changes: Map<String, Pair<Int, String?>>, v: Int): Boolean = withContext(Dispatchers.IO) {
        val local = local()
        if (local.top != v - 1 || !changes.all { (k, c) -> k in local.keys || c.second != null }) return@withContext false
        val keys = LinkedHashMap(local.keys)
        val media = MediaWatch()
        for ((key, c) in changes) {
            val f = File(root, "$key.txt")
            val old = if (f.isFile) f.readText() else ""
            media.before("$key.txt")
            write("$key.txt", TitleList.replaceLine(old, c.first, c.second).toByteArray(Charsets.UTF_8))
            media.after("$key.txt")
            keys[key] = v
        }
        media.dropReplaced()
        write("version.txt", Versions(v, keys, local.system).text().toByteArray(Charsets.UTF_8))
        withContext(Dispatchers.Main) { version = v }
        true
    }

    private fun isRetryable(e: Throwable) = when (e) {
        is FtpError.Connect, is FtpError.Timeout, is FtpError.Closed -> true
        is FtpError.Reply -> e.code == 421 || e.code == 425 || e.code == 426
        is FtpError.Protocol -> e.text.contains("got ") && e.text.contains(" bytes")
        else -> false
    }

    private fun explain(e: Throwable, host: String): String {
        if (e is FtpError.Connect || e is FtpError.Timeout || e is FtpError.Closed) {
            return "Can't reach the system over WiFi ($host). Is the phone on the same network as the system?"
        }
        if (e is FtpError.Protocol) return e.text.replaceFirstChar { it.uppercase() }
        return e.message ?: e.toString()
    }

    fun clearCache() {
        root.deleteRecursively()
        runs.clear()
        version = 0
        state = SyncState.Idle
        log = listOf("Copy cleared.")
        picturesGeneration++
    }

    // Words for the screen

    fun headline(now: Long = System.currentTimeMillis()): String = when (val s = state) {
        SyncState.Idle -> if (hasCopy) "Title list on this phone (version $version)" else "No title list on this phone yet"
        SyncState.Running -> when {
            filesTotal == 0 -> if (current == null) "Checking the system for changes..." else "Looking which pictures are missing..."
            current?.endsWith(".txt") == true || current == "system.json" ->
                "Fetching the title list: ${SyncText.count(filesDone)} of ${SyncText.count(filesTotal)} files"
            else -> "$pictureStep: ${SyncText.count(filesDone)} of ${SyncText.count(filesTotal)}"
        }
        is SyncState.Retrying -> if (unreachable)
            "Can't reach the system: is the phone on the same WiFi? Trying again in ${maxOf(0, (s.at - now + 999) / 1000)} s (try ${s.attempt} of ${s.of})"
        else "Connection dropped, carrying on in ${maxOf(0, (s.at - now + 999) / 1000)} s... (try ${s.attempt} of ${s.of})"
        SyncState.Done -> "Up to date (version $version)"
        is SyncState.Paused -> "Paused at ${SyncText.count(filesDone)} of ${SyncText.count(filesTotal)}. ${s.why}"
        SyncState.Stopped -> "Stopped at ${SyncText.count(filesDone)} of ${SyncText.count(filesTotal)}"
        is SyncState.Failed -> s.why
    }

    fun detail(): String? = when (state) {
        SyncState.Running, is SyncState.Retrying -> {
            val t = elapsedMs()
            if (filesTotal <= 0 || t == null) null
            else listOfNotNull(if (bytesTotal > 0) "${SyncText.mb(bytesDone)} of ${SyncText.mb(bytesTotal)}" else null,
                timeLeft(System.currentTimeMillis()) ?: "${SyncText.duration(t)} so far", "you can browse while this runs").joinToString(" · ")
        }
        SyncState.Done -> elapsedMs()?.takeIf { filesTotal > 0 }?.let {
            "Fetched in ${SyncText.duration(it)}."
        }
        is SyncState.Paused, SyncState.Stopped -> "Everything fetched is kept: Carry on continues from here."
        else -> null
    }

    val actionLabel: String
        get() = when (state) {
            is SyncState.Paused, SyncState.Stopped -> "Carry on"
            is SyncState.Failed -> "Try again"
            else -> if (hasCopy) "Check for changes" else "Get the title list"
        }
}
