package com.davidclark.retronano.library

import android.content.Context
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import com.davidclark.retronano.play.ShellRunner

/**
 * Favourite titles, shared by every client: the Pico's list (`fav`, Pico ble2b50+, src/favs.c), titles named as the
 * pad mappings name them ("games/1583"). A Pico without it (older firmware, e.g. a friend's system not yet updated):
 * this phone's own list per system instead. A change shows at once and is put back only if the Pico refuses it.
 */
class Favourites(context: Context, systemId: String, private val command: String = "fav") {
    private val prefs = context.getSharedPreferences((if (command == "fav") "favourites." else "favourites.acorn.") + systemId, Context.MODE_PRIVATE)
    /** "games/1583" ... */
    var titles by mutableStateOf(prefs.getStringSet("local", emptySet())!!.toSet())
        private set
    /** True once the Pico has answered `fav` (or said it has no such command). */
    var loaded by mutableStateOf(false)
        private set
    private var local = false

    fun ref(t: CatalogTitle) = t.entry?.let { "${t.section}/$it" }
    fun isFav(t: CatalogTitle) = ref(t)?.let { it in titles } == true

    /** Reads the Pico's list. Quietly keeps what is known if the Pico cannot be reached. */
    suspend fun fetch(shell: ShellRunner) {
        val r = shell.run(listOf(command))
        val lines = r.replies.firstOrNull()?.lines ?: return
        if (lines.any { "unknown command" in it }) {
            local = true
            titles = prefs.getStringSet("local", emptySet())!!.toSet()
        } else {
            local = false
            // "fav games/1583" (a reply's first line can lose "fav" as if it were our echo: so also bare)
            titles = lines.map { it.removePrefix("fav ").trim() }.filter { isTitle(it) }.toSet()
        }
        loaded = true
    }

    /** Marks or unmarks [t]: shown at once; null when it stuck, else why it was put back. */
    suspend fun set(t: CatalogTitle, on: Boolean, shell: ShellRunner): String? {
        val ref = ref(t) ?: return "this title has no card entry number"
        val before = titles
        titles = if (on) titles + ref else titles - ref
        if (local) { saveLocal(); return null }
        val r = shell.run(listOf("$command ${if (on) "add" else "remove"} $ref"))
        val reply = r.replies.firstOrNull()
        val why = when {
            reply == null -> r.failure?.description ?: "No answer from the system."
            reply.lines.any { "unknown command" in it } -> { local = true; saveLocal(); return null }
            else -> reply.lines.firstOrNull { it.startsWith("ERROR") }
        }
        if (why != null) titles = before
        return why
    }

    private fun saveLocal() = prefs.edit().putStringSet("local", titles).apply()

    private fun isTitle(s: String): Boolean {
        val slash = s.indexOf('/')
        return slash > 0 && slash < s.length - 1 && s.substring(0, slash).all { it in 'a'..'z' } &&
            s.substring(slash + 1).all { it in '0'..'9' }
    }
}
