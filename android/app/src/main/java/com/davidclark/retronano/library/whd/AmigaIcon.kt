package com.davidclark.retronano.library.whd

/** The default tool and tooltypes of an Amiga .info icon (OS 1.x-3.1 DiskObject; NewIcons data lives in the tooltypes
 *  and is skipped by [whdloadArgs]). Port of tools/amiga_icon.py read() and whdload_args(). */
object AmigaIcon {
    data class Icon(val defaultTool: String?, val toolTypes: List<String>)

    private fun u32(b: ByteArray, o: Int): Long = ((b[o].toLong() and 0xFF) shl 24) or ((b[o + 1].toLong() and 0xFF) shl 16) or
        ((b[o + 2].toLong() and 0xFF) shl 8) or (b[o + 3].toLong() and 0xFF)
    private fun u16(b: ByteArray, o: Int): Int = ((b[o].toInt() and 0xFF) shl 8) or (b[o + 1].toInt() and 0xFF)

    private fun image(b: ByteArray, o: Int): Int {
        val w = u16(b, o + 4); val h = u16(b, o + 6); val depth = u16(b, o + 8)
        val hasData = u32(b, o + 10) != 0L
        return o + 20 + if (hasData) ((w + 15) / 16) * 2 * h * depth else 0
    }

    private fun string(b: ByteArray, o: Int): Pair<String, Int> {
        val n = u32(b, o).toInt()
        val raw = b.copyOfRange(o + 4, o + 4 + n)
        val end = raw.indexOf(0).let { if (it < 0) raw.size else it }
        return String(raw, 0, end, Charsets.ISO_8859_1) to o + 4 + n
    }

    /** The icon's default tool and tooltypes, or null if it is not an icon (or is cut short). */
    fun read(b: ByteArray): Icon? = try {
        if (b.size < 78 || (b[0].toInt() and 0xFF) != 0xE3 || (b[1].toInt() and 0xFF) != 0x10) null
        else {
            val gadgetRender = u32(b, 22); val selectRender = u32(b, 26)
            val defaultTool = u32(b, 50); val toolTypes = u32(b, 54)
            val drawer = u32(b, 66)
            var o = 78
            if (drawer != 0L) o += 56
            if (gadgetRender != 0L) o = image(b, o)
            if (selectRender != 0L) o = image(b, o)
            var tool: String? = null
            if (defaultTool != 0L) { val (s, n) = string(b, o); tool = s; o = n }
            val tts = ArrayList<String>()
            if (toolTypes != 0L) {
                val count = (u32(b, o) / 4 - 1).toInt()
                o += 4
                repeat(count) { val (s, n) = string(b, o); tts += s; o = n }
            }
            Icon(tool, tts)
        }
    } catch (e: IndexOutOfBoundsException) {
        null
    }

    /** Tooltypes as WHDLoad command line arguments: comments, disabled "(...)" entries, NewIcon image data and WHDLoad's
     *  own bookkeeping out. */
    fun whdloadArgs(toolTypes: List<String>): List<String> {
        val out = ArrayList<String>()
        for (raw in toolTypes) {
            val t = raw.trim()
            if (t.isEmpty() || t[0] in "(;*" || t.startsWith("IM1=") || t.startsWith("IM2=") || "DON'T EDIT" in t) continue
            val key = t.substringBefore('=').uppercase()
            if (key in setOf("SLAVE", "PRELOADSIZE", "CONFIG")) continue
            out += if ('=' !in t || ' ' !in t) t else "${t.substringBefore('=')}=\"${t.substringAfter('=')}\""
        }
        return out
    }
}
