package com.davidclark.retronano.sync

import java.text.NumberFormat

/** Where a sync of the title list is (LibrarySync). Kept from the phone data sync of before the title list (that
 *  downloader of `Launcher/phone` was removed in stage 6, 2026-12-10). */
sealed class SyncState {
    data object Idle : SyncState()
    data object Running : SyncState()
    /** A dropped connection: carrying on by itself at [at] (try [attempt] of [of]). */
    data class Retrying(val attempt: Int, val of: Int, val at: Long) : SyncState()
    data object Done : SyncState()
    /** Stopped part-way after the retries: everything fetched is kept. */
    data class Paused(val why: String) : SyncState()
    /** A real problem: the system cannot be reached at all, no title list, a bad format. */
    data class Failed(val why: String) : SyncState()
    data object Stopped : SyncState()
}

/** Numbers as the sync pages show them. */
object SyncText {
    fun duration(ms: Long): String {
        val s = (ms + 500) / 1000
        if (s < 60) return "$s s"
        val m = s / 60
        if (m < 60) return "$m min"
        return "${m / 60} h ${m % 60} min"
    }

    /** How long the rest takes at the speed so far; null while it is too early to say. */
    fun left(elapsedMs: Long, done: Long, rest: Long): Long? =
        if (elapsedMs < 5_000 || done <= 0 || rest < 0) null else (elapsedMs.toDouble() / done * rest).toLong()

    fun count(n: Int): String = NumberFormat.getIntegerInstance().format(n)

    fun mb(bytes: Long) = if (bytes < 1_000_000) "${bytes / 1000} KB" else "%.1f MB".format(bytes / 1_000_000.0)
}

/** A file path from the card is used only if it stays inside the folder. */
fun isSafePath(path: String) = path.isNotEmpty() && !path.startsWith("/") && '\\' !in path &&
    path.split("/").none { it == ".." || it == "." || it.isEmpty() }
