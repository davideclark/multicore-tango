package com.davidclark.retronano.library

import com.davidclark.retronano.sync.FtpClient
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

/** Has the Amiga finished a slave update? The update floppy's script writes a file "done" onto the floppy itself after
 *  the copy worked (tools/whdupdate.py, docs/whdupdate-done-2026-12-03.md). One FTP read of the floppy's root block
 *  tells: "done" and "reports" (put on at build: this floppy records it) each have their own hash slot there.
 *  Port of ios/RetroNano Library/UpdateFloppy.swift. */
object UpdateFloppy {
    enum class Done { DONE, NOT_DONE, /** An older floppy without the marker, or the card could not be read. */ UNKNOWN }

    const val ROOT_BLOCK = 880
    const val DONE_FILE = "done"
    const val REPORTS_FILE = "reports"

    /** The root block's hash slot of a file name (OFS, not international mode), as tools/whdupdate.py amiga_hash(). */
    fun hashSlot(name: String): Int {
        var h = name.length
        for (c in name.uppercase()) h = (h * 13 + c.code) and 0x7FF
        return h % 72
    }

    fun state(b: ByteArray): Done {
        if (b.size < 512) return Done.UNKNOWN
        fun long(at: Int) = ((b[at].toLong() and 0xFF) shl 24) or ((b[at + 1].toLong() and 0xFF) shl 16) or
            ((b[at + 2].toLong() and 0xFF) shl 8) or (b[at + 3].toLong() and 0xFF)
        if (long(0) != 2L || long(508) != 1L) return Done.UNKNOWN   // T_HEADER, ST_ROOT
        fun present(name: String) = long(24 + 4 * hashSlot(name)) != 0L
        if (!present(REPORTS_FILE)) return Done.UNKNOWN
        return if (present(DONE_FILE)) Done.DONE else Done.NOT_DONE
    }

    /** Reads the root block of [adf] (a path on the card) from the Pico by FTP. */
    suspend fun check(host: String, adf: String): Done = withContext(Dispatchers.IO) {
        val ftp = FtpClient(host)
        try {
            ftp.connect()
            state(ftp.retrieveRange(adf, ROOT_BLOCK * 512L, 512))
        } catch (e: Exception) {
            Done.UNKNOWN
        } finally {
            ftp.close()
        }
    }
}
