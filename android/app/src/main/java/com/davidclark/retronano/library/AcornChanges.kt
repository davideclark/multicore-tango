package com.davidclark.retronano.library

import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import com.davidclark.retronano.link.BatchResult
import com.davidclark.retronano.link.CommandReply
import com.davidclark.retronano.play.Board
import com.davidclark.retronano.play.Cores
import com.davidclark.retronano.play.ShellRunner
import com.davidclark.retronano.sync.LibrarySync
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonNull
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import java.io.File

/**
 * This phone's changes to Acorn titles, shown at once and kept on the phone until the card has them (the web launcher's
 * launcher/acorn/cardlist.py, the same rules). Usually that is a second or two. They wait while the board is off, or while
 * the Atom runs, which a write restarts: then until the next Play, another machine or "Save now". If another launcher changed
 * the same thing meanwhile, theirs stays and the user is told.
 */
class AcornChanges(private val file: File, private val library: Library, private val sync: LibrarySync,
                   private val board: Board, private val scope: CoroutineScope, private val host: () -> String?) {
    /** [field]: one of the record's, or "fav". [base]: what the card had when it was first changed here. */
    data class Change(val id: String, val field: String, val value: JsonElement?, val base: JsonElement?)

    var pending by mutableStateOf(load())
        private set
    /** Why they wait: "atom", "acorn" (saving would restart it), or what went wrong; empty while being saved. */
    var why by mutableStateOf("")
        private set
    /** Something the user should hear (a change that lost against another launcher's). */
    var told by mutableStateOf<String?>(null)
    /** The card's favourites, as last read. */
    var cardFavourites by mutableStateOf(try { File(sync.root, FAVS).readLines().filter { it.isNotBlank() }.toSet() } catch (_: Exception) { emptySet() })
        private set
    private val saving = Mutex()

    companion object {
        private const val FAVS = "favorites.txt"
        val ON = JsonPrimitive(true)

        /** null, JSON null, "", {} and false are all "nothing". */
        fun norm(v: JsonElement?): JsonElement? = when {
            v == null || v is JsonNull -> null
            v is JsonObject && v.isEmpty() -> null
            v is JsonPrimitive && (v.content.isEmpty() || !v.isString && v.content == "false") -> null
            else -> v
        }

        fun withField(rec: JsonObject, field: String, value: JsonElement?): JsonObject =
            JsonObject(if (norm(value) == null) rec - field else rec + (field to value!!))

        /** Changes this launcher may put over what the card has now: untouched since, or the same already. */
        fun mayPut(c: Change, onCard: JsonElement?) = norm(onCard).let { it == norm(c.base) || it == norm(c.value) }

        /** [old] with one more change; one that goes back to what the card has falls out. */
        fun add(old: List<Change>, id: String, field: String, value: JsonElement?, onCard: JsonElement?): List<Change> {
            val was = old.firstOrNull { it.id == id && it.field == field }
            val base = if (was != null) was.base else onCard
            val rest = old - setOfNotNull(was)
            return if (norm(value) == norm(base)) rest else rest + Change(id, field, norm(value), norm(base))
        }
    }

    // ---- what the pages show
    fun view(t: CatalogTitle): CatalogTitle {
        val mine = pending.filter { it.id == AcornTitles.id(t) && it.field != "fav" }
        if (mine.isEmpty()) return t
        return t.copy(record = mine.fold(t.record ?: return t) { r, c -> withField(r, c.field, c.value) })
    }

    val favourites: Set<String>
        get() = pending.filter { it.field == "fav" }.fold(cardFavourites) { f, c -> if (c.value != null) f + c.id else f - c.id }

    // ---- changing
    fun change(t: CatalogTitle, field: String, value: JsonElement?) {
        val id = AcornTitles.id(t)
        val now = if (field == "fav") ON.takeIf { id in cardFavourites } else library.current(t)?.record?.get(field)
        pending = add(pending, id, field, value, now)
        store()
        saveSoon()
    }

    fun change(t: CatalogTitle, field: String, text: String?) = change(t, field, text?.let { JsonPrimitive(it) })

    /** Tries what waits, unless a Play or another save is going on. */
    fun saveSoon() {
        scope.launch {
            if (pending.isEmpty() || !board.job.tryLock()) return@launch
            try { flush(false) } finally { board.job.unlock() }
        }
    }

    /** Saves what waits; call it holding the board's job. [force]: even if that restarts the Atom. True: nothing waits. */
    suspend fun flush(force: Boolean): Boolean {
        if (!saving.tryLock()) return false
        try {
            if (pending.isEmpty()) return true
            why = ""
            val now = board.refresh()
            val block = Cores.writeBlock(now)
            if (block != null && !(force && now.running != null)) { why = block; return false }
            val h = host() ?: throw IllegalStateException("the board has no WiFi address yet")
            sync.sync(h, quiet = true)
            library.reloadIfChanged()
            readFavourites()
            for (id in pending.map { it.id }.distinct()) save(id, h)
        } catch (e: kotlinx.coroutines.CancellationException) {
            throw e
        } catch (e: Exception) {
            why = e.message ?: e.javaClass.simpleName
        } finally {
            library.reloadIfChanged()
            store()
            saving.unlock()
        }
        return pending.isEmpty()
    }

    /** The card's favourites, over whatever link there is (reading them restarts nothing). */
    suspend fun readFavourites() {
        val lines = board.run(listOf("fav acorn")).replies.firstOrNull()?.lines ?: return
        if (lines.none { it.startsWith("OK") }) throw IllegalStateException("the Pico needs an update for the Acorn list")
        keepFavourites(lines.filter { it.startsWith("fav ") }.map { it.removePrefix("fav ").trim() }.toSet())
    }

    private fun keepFavourites(f: Set<String>) {
        if (f == cardFavourites) return
        cardFavourites = f
        sync.root.mkdirs()
        File(sync.root, FAVS).writeText(f.joinToString("") { it + "\n" })
    }

    /** The card may be written: [flush] looked. */
    private val shell = object : ShellRunner {
        override suspend fun run(commands: List<String>, stopWhen: ((CommandReply) -> Boolean)?): BatchResult = board.run(commands, stopWhen)
    }

    private suspend fun save(id: String, host: String) {
        val mine = pending.filter { it.id == id }
        mine.firstOrNull { it.field == "fav" }?.let { c ->
            val r = board.run(listOf("fav acorn ${if (c.value != null) "add" else "remove"} $id"))
            val lines = r.replies.firstOrNull()?.lines ?: throw IllegalStateException(r.failure?.description ?: "no answer from the board")
            if (lines.none { it.startsWith("OK") }) throw IllegalStateException(lines.joinToString(" ").take(200))
            keepFavourites(if (c.value != null) cardFavourites + id else cardFavourites - id)
        }
        val fields = mine.filter { it.field != "fav" }
        for (attempt in 1..3) {
            if (fields.isEmpty()) break
            val section = id.substringBefore('/')
            val entry = id.substringAfter('/').toInt()
            val t = if (section == "disks") library.acornDisks[entry] else library.titles(section).firstOrNull { it.entry == entry }
            val rec = t?.record
            if (rec == null) { told = "A title you changed was removed on another launcher"; break }
            val (use, lost) = fields.partition { mayPut(it, rec[it.field]) }
            if (lost.isNotEmpty()) told = "${t.title}: ${lost.joinToString { it.field }} was changed on another launcher too. " +
                "Theirs is shown now; yours was not saved."
            if (use.isEmpty()) break
            try {
                TitleListWriter(shell, host, sync, "lib acorn").put(t, use.fold(rec) { r, c -> withField(r, c.field, c.value) })
                break
            } catch (e: TitleListWriter.Changed) {
                if (attempt == 3) throw IllegalStateException("this title keeps changing on another launcher")
                sync.sync(host, quiet = true)
                library.reloadIfChanged()
            }
        }
        // done, except what was changed here again meanwhile
        pending = pending.mapNotNull { c ->
            val m = mine.firstOrNull { it.id == c.id && it.field == c.field }
            when {
                m == null -> c
                m.value == c.value -> null
                else -> c.copy(base = m.value)
            }
        }
        store()
    }

    // ---- kept on the phone
    private fun load(): List<Change> = try {
        Json.parseToJsonElement(file.readText()).jsonArray.map { e ->
            val o = e.jsonObject
            Change((o["id"] as JsonPrimitive).content, (o["field"] as JsonPrimitive).content, norm(o["value"]), norm(o["base"]))
        }
    } catch (_: Exception) { emptyList() }

    private fun store() {
        val text = JsonArray(pending.map { c -> JsonObject(mapOf("id" to JsonPrimitive(c.id), "field" to JsonPrimitive(c.field),
            "value" to (c.value ?: JsonNull), "base" to (c.base ?: JsonNull))) }).toString()
        file.parentFile?.mkdirs()
        val tmp = File(file.path + ".new")
        tmp.writeText(text)
        if (!tmp.renameTo(file)) { file.delete(); tmp.renameTo(file) }
    }
}
