package com.davidclark.retronano.library.whd

import java.time.LocalDate
import java.time.temporal.ChronoUnit

/**
 * An 880K OFS floppy with a few files and folders (the slave update floppies). Port of tools/ofs.py, which says how
 * the blocks are laid out; the same files and date give the same bytes (tests/whdcheck).
 */
object Ofs {
    private const val BLOCK = 512
    private const val BLOCKS = 1760
    private const val ROOT = 880
    private const val BITMAP = 881
    private const val HT = 72
    private const val DATA = BLOCK - 24
    private const val T_HEADER = 2
    private const val T_DATA = 8
    private const val T_LIST = 16
    private const val ST_ROOT = 1
    private const val ST_USERDIR = 2
    private const val ST_FILE = -3

    fun nameHash(name: String): Int {
        var h = name.length
        for (ch in name) {
            val o = ch.code
            h = (h * 13 + (if (o in 97..122) o - 32 else o)) and 0x7FF
        }
        return h % HT
    }

    /** The bytes of a file in an OFS floppy's root folder (as the Amiga wrote it, e.g. an install's result), or null if
     *  there is no such file. Follows the hash chain and the data blocks' own chain (tools/ofs.py read_file). */
    fun readFile(adf: ByteArray, name: String): ByteArray? {
        fun long(block: Int, at: Int): Long {
            val o = block * BLOCK + at
            if (o + 4 > adf.size) return 0
            return ((adf[o].toLong() and 0xFF) shl 24) or ((adf[o + 1].toLong() and 0xFF) shl 16) or
                ((adf[o + 2].toLong() and 0xFF) shl 8) or (adf[o + 3].toLong() and 0xFF)
        }
        fun blockName(block: Int): String {
            val n = adf[block * BLOCK + 432].toInt() and 0xFF
            return String(adf, block * BLOCK + 433, minOf(n, 30), Charsets.ISO_8859_1)
        }
        if (adf.size < BLOCKS * BLOCK) return null
        var b = long(ROOT, 24 + 4 * nameHash(name)).toInt()
        val seen = HashSet<Int>()
        while (b in 1 until BLOCKS && seen.add(b)) {
            if (blockName(b).equals(name, ignoreCase = true)) {
                if (long(b, 508).toInt() != ST_FILE) return null
                val size = long(b, 324).toInt()
                val out = java.io.ByteArrayOutputStream()
                var d = long(b, 16).toInt()
                val chain = HashSet<Int>()
                while (d in 1 until BLOCKS && out.size() < size && chain.add(d)) {
                    val n = minOf(long(d, 12).toInt(), DATA)
                    out.write(adf, d * BLOCK + 24, n)
                    d = long(d, 16).toInt()
                }
                return out.toByteArray().copyOf(minOf(size, out.size()))
            }
            b = long(b, 496).toInt()                     // next in the hash chain
        }
        return null
    }

    private class Disk {
        val img = ByteArray(BLOCKS * BLOCK)
        val free = ArrayDeque((ROOT + 2 until BLOCKS) + (2 until ROOT))
        val used = ArrayList<Int>()

        fun alloc(): Int {
            val b = free.removeFirstOrNull() ?: throw IllegalStateException("the floppy is full")
            used += b
            return b
        }

        fun long(block: Int, at: Int, v: Long) {
            val p = block * BLOCK + at
            img[p] = (v ushr 24).toByte(); img[p + 1] = (v ushr 16).toByte(); img[p + 2] = (v ushr 8).toByte(); img[p + 3] = v.toByte()
        }

        fun get(block: Int, at: Int): Long {
            val p = block * BLOCK + at
            return ((img[p].toLong() and 0xFF) shl 24) or ((img[p + 1].toLong() and 0xFF) shl 16) or
                ((img[p + 2].toLong() and 0xFF) shl 8) or (img[p + 3].toLong() and 0xFF)
        }

        fun name(block: Int, name: String) {
            val raw = name.toByteArray(Charsets.ISO_8859_1).let { it.copyOfRange(0, minOf(30, it.size)) }
            img[block * BLOCK + 432] = raw.size.toByte()
            raw.copyInto(img, block * BLOCK + 433)
        }

        fun stamp(block: Int, at: Int, days: Long) {
            long(block, at, days); long(block, at + 4, 0); long(block, at + 8, 0)
        }

        fun checksum(block: Int, at: Int = 20) {
            long(block, at, 0)
            var s = 0L
            for (i in 0 until 128) s += get(block, i * 4)
            long(block, at, (-s) and 0xFFFFFFFFL)
        }

        fun link(parent: Int, block: Int, name: String) {
            val slot = 24 + 4 * nameHash(name)
            var cur = get(parent, slot).toInt()
            if (cur == 0) { long(parent, slot, block.toLong()); return }
            while (get(cur, 496) != 0L) cur = get(cur, 496).toInt()
            long(cur, 496, block.toLong())
        }
    }

    /** [files]: (path "a/b/name", bytes); folders made as needed, in that order. [date] for every stamp (midnight). */
    fun make(volume: String, files: List<Pair<String, ByteArray>>, date: LocalDate = LocalDate.of(2026, 1, 1)): ByteArray {
        val days = ChronoUnit.DAYS.between(LocalDate.of(1978, 1, 1), date)
        val d = Disk()
        "DOS".toByteArray().copyInto(d.img, 0)
        d.long(0, 8, ROOT.toLong())
        d.long(ROOT, 0, T_HEADER.toLong())
        d.long(ROOT, 12, HT.toLong())
        d.long(ROOT, 312, 0xFFFFFFFFL)
        d.long(ROOT, 316, BITMAP.toLong())
        d.stamp(ROOT, 420, days)
        d.name(ROOT, volume)
        d.stamp(ROOT, 472, days)
        d.stamp(ROOT, 484, days)
        d.long(ROOT, 508, ST_ROOT.toLong())
        val dirs = HashMap<String, Int>().apply { put("", ROOT) }

        fun folder(path: String): Int {
            dirs[path]?.let { return it }
            val parentPath = path.substringBeforeLast('/', "")
            val name = path.substringAfterLast('/')
            val parent = folder(parentPath)
            val b = d.alloc()
            d.long(b, 0, T_HEADER.toLong())
            d.long(b, 4, b.toLong())
            d.stamp(b, 420, days)
            d.name(b, name)
            d.long(b, 500, parent.toLong())
            d.long(b, 508, ST_USERDIR.toLong() and 0xFFFFFFFFL)
            d.link(parent, b, name)
            dirs[path] = b
            return b
        }

        for ((path, data) in files) {
            val parent = folder(path.substringBeforeLast('/', ""))
            val name = path.substringAfterLast('/')
            val head = d.alloc()
            val n = (data.size + DATA - 1) / DATA
            val tables = arrayListOf(head)
            val blocks = ArrayList<Int>()
            for (i in 0 until n) {
                if (i != 0 && i % HT == 0) tables += d.alloc()
                blocks += d.alloc()
            }
            for ((i, b) in blocks.withIndex()) {
                val from = i * DATA
                val len = minOf(DATA, data.size - from)
                d.long(b, 0, T_DATA.toLong())
                d.long(b, 4, head.toLong())
                d.long(b, 8, (i + 1).toLong())
                d.long(b, 12, len.toLong())
                d.long(b, 16, if (i + 1 < n) blocks[i + 1].toLong() else 0)
                data.copyInto(d.img, b * BLOCK + 24, from, from + len)
                d.checksum(b)
            }
            for ((t, tb) in tables.withIndex()) {
                val mine = blocks.subList(minOf(blocks.size, t * HT), minOf(blocks.size, (t + 1) * HT))
                for ((k, b) in mine.withIndex()) d.long(tb, 308 - 4 * k, b.toLong())
                d.long(tb, 0, (if (t == 0) T_HEADER else T_LIST).toLong())
                d.long(tb, 4, tb.toLong())
                d.long(tb, 8, mine.size.toLong())
                d.long(tb, 16, if (mine.isNotEmpty() && t == 0) mine[0].toLong() else 0)
                d.long(tb, 504, if (t + 1 < tables.size) tables[t + 1].toLong() else 0)
                d.long(tb, 508, ST_FILE.toLong() and 0xFFFFFFFFL)
                if (t != 0) d.long(tb, 500, head.toLong())
            }
            d.long(head, 324, data.size.toLong())
            d.stamp(head, 420, days)
            d.name(head, name)
            d.long(head, 500, parent.toLong())
            d.link(parent, head, name)
        }
        for (b in listOf(ROOT) + d.used) {
            val type = d.get(b, 0).toInt()
            if (type == T_HEADER || type == T_LIST) d.checksum(b)
        }
        val used = HashSet<Int>().apply { addAll(listOf(0, 1, ROOT, BITMAP)); addAll(d.used) }
        for (blk in 2 until BLOCKS) {
            if (blk in used) continue
            val bit = blk - 2
            val at = 4 + (bit / 32) * 4
            d.long(BITMAP, at, d.get(BITMAP, at) or (1L shl (bit % 32)))
        }
        d.checksum(BITMAP, 0)
        return d.img
    }
}
