package com.davidclark.retronano.link

import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.withContext
import java.io.IOException
import java.io.InputStream
import java.net.ConnectException
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.Inet4Address
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.NoRouteToHostException
import java.net.Socket
import java.net.SocketTimeoutException
import java.net.UnknownHostException

/**
 * The Pico's shell over WiFi: telnet on port 23. Port of ios/RetroNano Link/TelnetLink.swift.
 *
 * One run = connect, read the banner up to the prompt, then for each command send `command\r\n` and read up to the
 * first prompt, then close. The Pico serves one telnet client, so the session is never kept. A command is never resent.
 */
class TelnetLink(val host: String, val port: Int = 23) : PicoLink {
    companion object {
        const val CONNECT_TIMEOUT_MS = 5000
        const val BANNER_TIMEOUT_MS = 5000L

        /** The Pico refused the connection: its one telnet session is taken. */
        fun isRefused(f: LinkError?) = f is LinkError.ConnectFailed && f.why.contains("refused")

        fun describe(e: Throwable): String = when (e) {
            is ConnectException ->
                if (e.message?.contains("refused", true) == true || e.message?.contains("ECONNREFUSED") == true)
                    "refused (another client, such as a screen or the PC launcher, may have the Pico's telnet)"
                else e.message ?: "could not connect"
            is SocketTimeoutException -> "timed out"
            is NoRouteToHostException -> "not reachable on this network"
            is UnknownHostException -> "name not found: is the phone on the same WiFi as the system?"
            else -> e.message ?: e.javaClass.simpleName
        }
    }

    private val buffer = ByteBuffer()
    private var running = false

    override suspend fun run(commands: List<String>, timeoutMs: Long, stopWhen: ((CommandReply) -> Boolean)?): BatchResult {
        val result = BatchResult(link = LinkKind.WIFI, target = host)
        if (running) { result.failure = LinkError.Busy; return result }
        running = true
        try {
            return withContext(Dispatchers.IO) { session(commands, timeoutMs, stopWhen, result) }
        } finally {
            running = false
        }
    }

    private suspend fun session(commands: List<String>, timeoutMs: Long, stopWhen: ((CommandReply) -> Boolean)?,
                                result: BatchResult): BatchResult {
        val socket = Socket()
        buffer.clear()
        try {
            val t0 = System.currentTimeMillis()
            try {
                val addr = HostResolver.resolve(host)
                socket.tcpNoDelay = true
                socket.connect(InetSocketAddress(addr, port), CONNECT_TIMEOUT_MS)
            } catch (e: IOException) {
                result.failure = LinkError.ConnectFailed("$host: ${describe(e)}")
                return result
            }
            result.connectMs = System.currentTimeMillis() - t0
            val input = socket.getInputStream()
            val out = socket.getOutputStream()
            try {
                val banner = readToPrompt(socket, input, BANNER_TIMEOUT_MS) { LinkError.NoBanner }
                result.banner = ShellReply.lines(banner, null)
            } catch (f: LinkFail) {
                result.failure = f.error
                return result
            }

            for (command in commands) {
                val pause = pauseMillis(command)
                if (pause != null) { delay(pause); continue }
                run {
                    val started = System.currentTimeMillis()
                    try {
                        buffer.clear()   // debug-log lines that came after the last prompt
                        try {
                            out.write((command + "\r\n").toByteArray(Charsets.UTF_8))
                            out.flush()
                        } catch (e: IOException) {
                            throw LinkFail(LinkError.Disconnected(describe(e)))
                        }
                        result.sentAny = true
                        val text = readToPrompt(socket, input, timeoutMs, groupSize(command)) {
                            LinkError.NoPrompt(command, ShellReply.lines(buffer.text(), command).joinToString(" | "))
                        }
                        val reply = CommandReply(command, ShellReply.lines(text, command), System.currentTimeMillis() - started)
                        result.replies.add(reply)
                        if (stopWhen?.invoke(reply) == true) return result
                    } catch (f: LinkFail) {
                        result.failure = f.error
                        return result
                    }
                }
            }
            return result
        } finally {
            try { socket.close() } catch (_: IOException) {}
        }
    }

    /** Reads until the prompt; throws [LinkFail] with [onTimeout]'s error, or Disconnected if the Pico closes. */
    private fun readToPrompt(socket: Socket, input: InputStream, timeoutMs: Long, prompts: Int = 1, onTimeout: () -> LinkError): String {
        val deadline = System.currentTimeMillis() + timeoutMs
        val chunk = ByteArray(4096)
        while (true) {
            buffer.beforePrompt(prompts)?.let { return it }
            val left = deadline - System.currentTimeMillis()
            if (left <= 0) throw LinkFail(onTimeout())
            socket.soTimeout = left.toInt().coerceAtLeast(1)
            val n = try {
                input.read(chunk)
            } catch (_: SocketTimeoutException) {
                throw LinkFail(onTimeout())
            } catch (e: IOException) {
                throw LinkFail(LinkError.Disconnected(describe(e)))
            }
            if (n < 0) throw LinkFail(LinkError.Disconnected("the Pico closed the connection"))
            buffer.append(chunk, 0, n)
        }
    }
}

/**
 * Host names to addresses. Android's resolver does not reliably answer `<host>.local`, so those are asked for over
 * mDNS first (a legacy unicast query: the responder answers straight back to our port), then the system resolver.
 */
object HostResolver {
    private val ipv4 = Regex("^\\d{1,3}(\\.\\d{1,3}){3}$")
    private val cache = mutableMapOf<String, Pair<InetAddress, Long>>()

    suspend fun resolve(host: String): InetAddress = withContext(Dispatchers.IO) {
        if (ipv4.matches(host)) return@withContext InetAddress.getByName(host)
        if (host.endsWith(".local", ignoreCase = true)) {
            synchronized(cache) { cache[host.lowercase()] }?.let { (a, t) ->
                if (System.currentTimeMillis() - t < 60_000) return@withContext a
            }
            mdnsQuery(host)?.let { a ->
                synchronized(cache) { cache[host.lowercase()] = a to System.currentTimeMillis() }
                return@withContext a
            }
        }
        InetAddress.getByName(host)
    }

    /** One A-record query to 224.0.0.251:5353, sent three times, 2 s in all. */
    fun mdnsQuery(host: String, timeoutMs: Int = 2000): InetAddress? {
        val name = host.trimEnd('.')
        val q = java.io.ByteArrayOutputStream()
        q.write(byteArrayOf(0x12, 0x34, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0))
        for (label in name.split('.')) {
            val b = label.toByteArray(Charsets.UTF_8)
            q.write(b.size); q.write(b)
        }
        q.write(byteArrayOf(0, 0, 1, 0, 1))   // root, type A, class IN
        val query = q.toByteArray()
        val group = InetAddress.getByName("224.0.0.251")
        DatagramSocket().use { s ->
            val deadline = System.currentTimeMillis() + timeoutMs
            var nextSend = 0L
            val buf = ByteArray(1500)
            while (System.currentTimeMillis() < deadline) {
                val now = System.currentTimeMillis()
                if (now >= nextSend) {
                    try { s.send(DatagramPacket(query, query.size, group, 5353)) } catch (_: IOException) { return null }
                    nextSend = now + 700
                }
                s.soTimeout = (minOf(nextSend, deadline) - System.currentTimeMillis()).toInt().coerceAtLeast(1)
                val p = DatagramPacket(buf, buf.size)
                try { s.receive(p) } catch (_: SocketTimeoutException) { continue } catch (_: IOException) { return null }
                parseA(buf.copyOf(p.length), name)?.let { return it }
            }
        }
        return null
    }

    /** The first A record for [name] in an mDNS/DNS answer, or null. */
    fun parseA(m: ByteArray, name: String): InetAddress? {
        fun u16(i: Int) = ((m[i].toInt() and 0xff) shl 8) or (m[i + 1].toInt() and 0xff)
        fun readName(start: Int): Pair<String, Int> {   // the name, and the offset after it where it started
            val parts = mutableListOf<String>()
            var i = start
            var end = -1
            var hops = 0
            while (i < m.size) {
                val len = m[i].toInt() and 0xff
                if (len == 0) { i++; break }
                if (len and 0xC0 == 0xC0) {
                    if (end < 0) end = i + 2
                    i = ((len and 0x3f) shl 8) or (m[i + 1].toInt() and 0xff)
                    if (++hops > 20) break
                    continue
                }
                parts.add(String(m, i + 1, len, Charsets.UTF_8))
                i += 1 + len
            }
            return parts.joinToString(".") to (if (end >= 0) end else i)
        }
        try {
            if (m.size < 12) return null
            val qd = u16(4); val an = u16(6) + u16(8) + u16(10)
            var i = 12
            repeat(qd) { i = readName(i).second + 4 }
            repeat(an) {
                val (n, after) = readName(i)
                val type = u16(after); val rdLen = u16(after + 8)
                val rd = after + 10
                if (type == 1 && rdLen == 4 && n.equals(name, ignoreCase = true)) {
                    return Inet4Address.getByAddress(name, m.copyOfRange(rd, rd + 4))
                }
                i = rd + rdLen
            }
        } catch (_: Exception) {
        }
        return null
    }
}
