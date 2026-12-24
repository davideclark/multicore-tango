package com.davidclark.retronano.sync

import com.davidclark.retronano.link.HostResolver
import com.davidclark.retronano.link.TelnetLink
import kotlinx.coroutines.runBlocking
import java.io.IOException
import java.io.InputStream
import java.io.OutputStream
import java.net.InetSocketAddress
import java.net.Socket
import java.net.SocketTimeoutException

sealed class FtpError(message: String) : Exception(message) {
    class Connect(why: String) : FtpError("FTP: could not connect ($why)")
    class Timeout(what: String) : FtpError("FTP: no answer ($what)")
    class Reply(val code: Int, text: String) : FtpError("FTP: $code $text")
    class Closed : FtpError("FTP: the Pico closed the connection")
    class Protocol(val text: String) : FtpError("FTP: $text")
}

/**
 * A small blocking FTP client for the Pico's server (`ftpd.c`): passive mode only, binary, RETR with REST, SIZE.
 * One control connection for a whole sync; one data connection per transfer. Call it off the main thread;
 * [abort] (from any thread) cuts a transfer off at once. Port of ios/RetroNano Sync/FTPClient.swift.
 */
class FtpClient(val host: String, private val user: String = "retronano", private val password: String = "retronano",
                /** Data connections to the address in the PASV reply (the Pico); false: to [host] itself, as Python's
                 *  ftplib (a server on the internet may name an address behind its NAT: grandis). */
                private val trustPasvAddress: Boolean = true) {
    private var control: Socket? = null
    private var input: InputStream? = null
    private var output: OutputStream? = null
    @Volatile private var data: Socket? = null
    @Volatile var aborted = false
        private set
    private val pending = java.io.ByteArrayOutputStream()
    var lastCode = 0
        private set

    companion object {
        const val REPLY_TIMEOUT_MS = 10_000
        const val DATA_TIMEOUT_MS = 15_000
        const val CONNECT_TIMEOUT_MS = 8_000
    }

    private fun open(host: String, port: Int, timeout: Int): Socket {
        val s = Socket()
        try {
            val addr = runBlocking { HostResolver.resolve(host) }
            s.tcpNoDelay = true
            s.connect(InetSocketAddress(addr, port), CONNECT_TIMEOUT_MS)
            s.soTimeout = timeout
            return s
        } catch (e: SocketTimeoutException) {
            s.close(); throw FtpError.Timeout("connect")
        } catch (e: IOException) {
            s.close(); throw FtpError.Connect(TelnetLink.describe(e))
        }
    }

    fun connect() {
        val c = open(host, 21, REPLY_TIMEOUT_MS)
        control = c; input = c.getInputStream(); output = c.getOutputStream()
        pending.reset()
        expect(220)
        command("USER $user", 230, 331)
        if (lastCode == 331) command("PASS $password", 230)
        command("TYPE I", 200)
    }

    /** Cuts off a transfer in progress at once (Stop): both connections close and the pending call throws. */
    fun abort() {
        aborted = true
        try { data?.close() } catch (_: IOException) {}
        try { control?.close() } catch (_: IOException) {}
    }

    fun close() {
        try { output?.write("QUIT\r\n".toByteArray()); output?.flush() } catch (_: IOException) {}
        try { control?.close() } catch (_: IOException) {}
        control = null
    }

    /** Downloads [path], passing each chunk to [sink]. [offset] > 0 resumes (REST). Returns the bytes received. */
    fun retrieve(path: String, offset: Long = 0, sink: (ByteArray, Int) -> Unit): Long {
        val d = openPassive()
        data = d
        try {
            if (offset > 0) command("REST $offset", 350)
            command("RETR $path", 150, 125)
            var total = 0L
            val buf = ByteArray(64 * 1024)
            val inp = d.getInputStream()
            while (true) {
                val n = try { inp.read(buf) } catch (e: SocketTimeoutException) { throw FtpError.Timeout("receive") }
                catch (e: IOException) { if (aborted) throw FtpError.Closed() else throw FtpError.Connect(TelnetLink.describe(e)) }
                if (n < 0) break
                if (n > 0) { sink(buf, n); total += n }
            }
            expect(226, 250)
            return total
        } finally {
            try { d.close() } catch (_: IOException) {}
            data = null
        }
    }

    /** [count] bytes of [path] from [offset] (REST), then the transfer is cut off (the Pico answers 426). */
    fun retrieveRange(path: String, offset: Long, count: Int): ByteArray {
        val d = openPassive()
        data = d
        try {
            if (offset > 0) command("REST $offset", 350)
            command("RETR $path", 150, 125)
            val out = ByteArray(count)
            var got = 0
            val inp = d.getInputStream()
            while (got < count) {
                val n = try { inp.read(out, got, count - got) } catch (e: SocketTimeoutException) { throw FtpError.Timeout("receive") }
                catch (e: IOException) { throw FtpError.Connect(TelnetLink.describe(e)) }
                if (n < 0) break
                got += n
            }
            try { d.close() } catch (_: IOException) {}
            expect(226, 250, 426, 451)
            return out.copyOf(got)
        } finally {
            try { d.close() } catch (_: IOException) {}
            data = null
        }
    }

    /** A file's size on the card, or null if it is not there. */
    fun size(path: String): Long? = try {
        command("SIZE $path", 213).trim().toLongOrNull()
    } catch (e: FtpError.Reply) {
        if (e.code == 550) null else throw e
    }

    /** Uploads [bytes] as [path] (replacing it); [sent] hears the bytes sent so far, every 64 KB and at the end
     *  (then the Pico still writes before its 226). */
    fun store(path: String, bytes: ByteArray, offset: Long? = null, sent: (Int) -> Unit = {}) {
        val d = openPassive()
        data = d
        try {
            if (offset != null) command("REST $offset", 350)       // into the file, which keeps its size and the rest
            command("STOR $path", 150, 125)
            try {
                val out = d.getOutputStream()
                var at = 0
                while (at < bytes.size) {
                    val n = minOf(64 * 1024, bytes.size - at)
                    out.write(bytes, at, n)
                    at += n
                    sent(at)
                }
                out.flush()
            } catch (e: IOException) {
                throw FtpError.Connect(TelnetLink.describe(e))
            }
            d.close()
            expect(226, 250)
        } finally {
            try { d.close() } catch (_: IOException) {}
            data = null
        }
    }

    /** Makes each folder of [path] that is missing. */
    fun mkdirs(path: String) {
        val parts = path.trim('/').split('/')
        for (i in 1..parts.size) {
            try { command("MKD /" + parts.take(i).joinToString("/"), 257) } catch (_: FtpError.Reply) {}
        }
    }

    /** Deletes a file; false if it was not there. */
    fun delete(path: String): Boolean = try { command("DELE $path", 250); true } catch (e: FtpError.Reply) {
        if (e.code == 550) false else throw e
    }

    /** Renames or moves; false if the card refuses it (the new name exists, or the file is in a drive). */
    fun rename(from: String, to: String): Boolean = try {
        command("RNFR $from", 350); command("RNTO $to", 250); true
    } catch (e: FtpError.Reply) {
        if (e.code == 550) false else throw e
    }

    /** Changes the working folder (names with [ ] etc. are fine here, unlike in a LIST argument). */
    fun cwd(path: String) { command("CWD $path", 250) }

    /** The working folder's `LIST` lines (latin-1). */
    fun list(): List<String> {
        val d = openPassive()
        data = d
        try {
            command("LIST", 150, 125)
            val text = try { d.getInputStream().readBytes() } catch (e: SocketTimeoutException) { throw FtpError.Timeout("receive") }
            expect(226, 250)
            return String(text, Charsets.ISO_8859_1).split("\r\n", "\n").filter { it.isNotBlank() }
        } finally {
            try { d.close() } catch (_: IOException) {}
            data = null
        }
    }

    /** The whole file in memory (small files: the manifest). */
    fun retrieveData(path: String): ByteArray {
        val out = java.io.ByteArrayOutputStream()
        retrieve(path) { b, n -> out.write(b, 0, n) }
        return out.toByteArray()
    }

    private fun command(line: String, vararg codes: Int): String {
        val o = output ?: throw FtpError.Closed()
        try { o.write((line + "\r\n").toByteArray(Charsets.UTF_8)); o.flush() }
        catch (e: IOException) { throw if (aborted) FtpError.Closed() else FtpError.Connect(TelnetLink.describe(e)) }
        return expect(*codes)
    }

    /** Reads one reply (multi-line replies "123-..." end at "123 ..."); throws unless its code is in [codes]. */
    private fun expect(vararg codes: Int): String {
        var first: Int? = null
        while (true) {
            val line = readLine()
            val code = if (line.length >= 3) line.substring(0, 3).toIntOrNull() else null
            if (code == null) {
                if (first == null) throw FtpError.Protocol("unexpected \"$line\"")
                continue
            }
            if (first == null) first = code
            if (code == first && line.getOrNull(3) != '-') {
                lastCode = code
                val text = if (line.length > 4) line.substring(4) else ""
                if (code !in codes) throw FtpError.Reply(code, text)
                return text
            }
        }
    }

    private fun readLine(): String {
        val inp = input ?: throw FtpError.Closed()
        while (true) {
            val b = pending.toByteArray()
            for (i in 0 until b.size - 1) {
                if (b[i] == '\r'.code.toByte() && b[i + 1] == '\n'.code.toByte()) {
                    pending.reset(); pending.write(b, i + 2, b.size - i - 2)
                    return String(b, 0, i, Charsets.UTF_8)
                }
            }
            val chunk = ByteArray(4096)
            val n = try { inp.read(chunk) } catch (e: SocketTimeoutException) { throw FtpError.Timeout("receive") }
            catch (e: IOException) { throw if (aborted) FtpError.Closed() else FtpError.Connect(TelnetLink.describe(e)) }
            if (n < 0) throw FtpError.Closed()
            pending.write(chunk, 0, n)
        }
    }

    private fun openPassive(): Socket {
        val text = command("PASV", 227)
        // "Entering Passive Mode (h1,h2,h3,h4,p1,p2)"
        val a = text.indexOf('('); val b = text.indexOf(')')
        if (a < 0 || b < a) throw FtpError.Protocol("bad PASV reply \"$text\"")
        val n = text.substring(a + 1, b).split(',').mapNotNull { it.trim().toIntOrNull() }
        if (n.size != 6) throw FtpError.Protocol("bad PASV reply \"$text\"")
        val to = if (trustPasvAddress) n.take(4).joinToString(".") else control?.inetAddress?.hostAddress ?: host
        return open(to, n[4] * 256 + n[5], DATA_TIMEOUT_MS)
    }
}
