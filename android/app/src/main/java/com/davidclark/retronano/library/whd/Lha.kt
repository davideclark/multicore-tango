package com.davidclark.retronano.library.whd

/**
 * Reading LHA archives: -lh0- (stored), -lh5-/-lh6-/-lh7-, -lhd- (a folder); header levels 0, 1, 2.
 * Port of tools/lha.py (the reference; tests/whdcheck checks both). The Huffman codes are canonical and read one bit
 * at a time, as there.
 */
object Lha {
    class Error(message: String) : Exception(message)

    data class Entry(val path: String, val method: String, val packed: ByteArray, val size: Int, val crc: Int)

    private const val NC = 510
    private const val NT = 19
    private const val THRESHOLD = 3
    /** dictionary bits, np, pbit */
    private val METHODS = mapOf("-lh5-" to Triple(13, 14, 4), "-lh6-" to Triple(15, 16, 5), "-lh7-" to Triple(16, 17, 5))

    fun crc16(data: ByteArray): Int {
        var crc = 0
        for (b in data) {
            crc = crc xor (b.toInt() and 0xFF)
            repeat(8) { crc = if (crc and 1 != 0) (crc ushr 1) xor 0xA001 else crc ushr 1 }
        }
        return crc
    }

    private class Bits(val data: ByteArray) {
        var pos = 0L
        fun get(n: Int): Int {
            var v = 0
            repeat(n) {
                val byte = (pos ushr 3).toInt()
                val bit = if (byte < data.size) (data[byte].toInt() ushr (7 - (pos and 7).toInt())) and 1 else 0
                v = (v shl 1) or bit
                pos++
            }
            return v
        }
    }

    private class Huffman(lengths: IntArray, val single: Int? = null) {
        private val codes = HashMap<Long, Int>()
        init {
            var code = 0L
            for (length in 1..16) {
                for (sym in lengths.indices) if (lengths[sym] == length) { codes[(length.toLong() shl 32) or code] = sym; code++ }
                code = code shl 1
            }
        }
        fun read(bits: Bits): Int {
            single?.let { return it }
            var code = 0L
            for (length in 1..16) {
                code = (code shl 1) or bits.get(1).toLong()
                codes[(length.toLong() shl 32) or code]?.let { return it }
            }
            throw Error("bad Huffman code")
        }
    }

    private fun readPtLen(bits: Bits, nn: Int, nbit: Int, special: Int): Huffman {
        val n = bits.get(nbit)
        if (n == 0) return Huffman(IntArray(nn), single = bits.get(nbit))
        val lengths = IntArray(nn)
        var i = 0
        while (i < n) {
            var c = bits.get(3)
            if (c == 7) while (bits.get(1) == 1) c++
            lengths[i++] = c
            if (i == special) repeat(bits.get(2)) { lengths[i++] = 0 }
        }
        return Huffman(lengths)
    }

    private fun readCLen(bits: Bits, pt: Huffman): Huffman {
        val n = bits.get(9)
        if (n == 0) return Huffman(IntArray(NC), single = bits.get(9))
        val lengths = IntArray(NC)
        var i = 0
        while (i < n) {
            val c = pt.read(bits)
            if (c <= 2) i += when (c) { 0 -> 1; 1 -> bits.get(4) + 3; else -> bits.get(9) + 20 }
            else lengths[i++] = c - 2
        }
        return Huffman(lengths)
    }

    fun decode(data: ByteArray, size: Int, method: String): ByteArray {
        val (_, np, pbit) = METHODS[method] ?: throw Error("method $method not supported")
        val bits = Bits(data)
        val out = ByteArray(size)
        var n = 0
        var left = 0
        var cCode: Huffman? = null
        var pCode: Huffman? = null
        while (n < size) {
            if (left == 0) {
                left = bits.get(16)
                val pt = readPtLen(bits, NT, 5, 3)
                cCode = readCLen(bits, pt)
                pCode = readPtLen(bits, np, pbit, -1)
            }
            left--
            val c = cCode!!.read(bits)
            if (c < 256) { out[n++] = c.toByte(); continue }
            val length = c - 256 + THRESHOLD
            var p = pCode!!.read(bits)
            if (p > 1) p = (1 shl (p - 1)) + bits.get(p - 1)
            val start = n - p - 1
            if (start < 0) throw Error("a match before the start of the file")
            for (k in 0 until length) {
                if (n >= size) throw Error("unpacked to the wrong size")
                out[n++] = out[start + k]
            }
        }
        return out
    }

    private fun u16(b: ByteArray, at: Int) = (b[at].toInt() and 0xFF) or ((b[at + 1].toInt() and 0xFF) shl 8)
    private fun u32(b: ByteArray, at: Int) = (u16(b, at).toLong() or (u16(b, at + 2).toLong() shl 16))

    private fun name(raw: ByteArray): String {
        val cut = raw.indexOf(0).let { if (it < 0) raw.size else it }
        return String(raw.copyOfRange(0, cut), Charsets.ISO_8859_1).replace('ÿ', '/').replace('\\', '/')
    }

    private fun join(dir: ByteArray, name: ByteArray): ByteArray {
        var end = dir.size
        while (end > 0 && dir[end - 1] == 0xFF.toByte()) end--
        return dir.copyOfRange(0, end) + byteArrayOf(0xFF.toByte()) + name
    }

    fun entries(archive: ByteArray): List<Entry> {
        val out = ArrayList<Entry>()
        var at = 0
        while (at < archive.size && archive[at] != 0.toByte()) {
            if (at + 22 > archive.size) throw Error("cut-off header")
            val level = archive[at + 20].toInt()
            val method = String(archive, at + 2, 5, Charsets.ISO_8859_1)
            var packed = u32(archive, at + 7).toInt()
            val size = u32(archive, at + 11).toInt()
            var nameRaw: ByteArray
            val crc: Int
            var dataAt: Int
            when (level) {
                0, 1 -> {
                    val hsize = (archive[at].toInt() and 0xFF) + 2
                    val nlen = archive[at + 21].toInt() and 0xFF
                    nameRaw = archive.copyOfRange(at + 22, at + 22 + nlen)
                    crc = u16(archive, at + 22 + nlen)
                    dataAt = at + hsize
                    if (level == 1) {
                        var ext = u16(archive, at + hsize - 2)
                        var dir = ByteArray(0)
                        while (ext != 0) {
                            val kind = archive[dataAt].toInt()
                            val body = archive.copyOfRange(dataAt + 1, dataAt + ext - 2)
                            if (kind == 1) nameRaw = body else if (kind == 2) dir = body
                            packed -= ext
                            dataAt += ext
                            ext = u16(archive, dataAt - 2)
                        }
                        if (dir.isNotEmpty()) nameRaw = join(dir, nameRaw)
                    }
                }
                2 -> {
                    val hsize = u16(archive, at)
                    crc = u16(archive, at + 21)
                    nameRaw = ByteArray(0)
                    var dir = ByteArray(0)
                    var p = at + 24
                    var ext = u16(archive, p)
                    p += 2
                    while (ext != 0) {
                        val kind = archive[p].toInt()
                        val body = archive.copyOfRange(p + 1, p + ext - 2)
                        if (kind == 1) nameRaw = body else if (kind == 2) dir = body
                        p += ext
                        ext = u16(archive, p - 2)
                    }
                    if (dir.isNotEmpty()) nameRaw = join(dir, nameRaw)
                    dataAt = at + hsize
                }
                else -> throw Error("header level $level not supported")
            }
            out += Entry(name(nameRaw), method, archive.copyOfRange(dataAt, minOf(archive.size, dataAt + packed)), size, crc)
            at = dataAt + packed
        }
        return out
    }

    /** {path: bytes} of the files (folders left out); each file's CRC checked. */
    fun unpack(archive: ByteArray): Map<String, ByteArray> {
        val files = LinkedHashMap<String, ByteArray>()
        for (e in entries(archive)) {
            if (e.path.endsWith("/")) continue           // a folder (some archives store one as an empty -lh0- entry)
            val data = when (e.method) {
                "-lhd-" -> continue
                "-lh0-" -> e.packed.copyOfRange(0, e.size)
                in METHODS -> decode(e.packed, e.size, e.method)
                else -> throw Error("${e.path}: method ${e.method} not supported")
            }
            if (crc16(data) != e.crc) throw Error("${e.path}: CRC does not match")
            files[e.path] = data
        }
        return files
    }
}
