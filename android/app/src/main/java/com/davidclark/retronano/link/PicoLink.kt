package com.davidclark.retronano.link

/**
 * A way to reach a Pico's shell: [BleLink] (Bluetooth LE) or [TelnetLink] (WiFi, port 23).
 * [PicoConnector] picks between them (the screens' "auto" rule). Port of ios/RetroNano Link/PicoLink.swift.
 *
 * Rules every link follows (same as the screens):
 * * connect, run one batch of commands, disconnect: the link is never held open;
 * * a command is written once and never resent; if its prompt does not come back in time the batch stops;
 * * only a failed *connection* (nothing sent yet) may be retried, by the caller.
 */
interface PicoLink {
    /** [stopWhen]: checked after each reply; true stops the batch there. "pause <ms>" is a wait, not sent. */
    suspend fun run(commands: List<String>, timeoutMs: Long = 8000, stopWhen: ((CommandReply) -> Boolean)? = null): BatchResult
}

/** "pause <ms>": a wait between commands, not sent. Returns the milliseconds, or null for a real command. */
fun pauseMillis(command: String): Long? =
    if (command.startsWith("pause ")) command.substring(6).trim().toLongOrNull() else null

/** Several commands in one message, joined with "\r" (keys for an Acorn): how many prompts answer it. */
fun groupSize(command: String) = command.count { it == '\r' } + 1

enum class LinkKind(val label: String) { BLUETOOTH("Bluetooth"), WIFI("WiFi") }

/** One command's reply: lines without the echo and the prompt, trimmed, no empty lines. */
data class CommandReply(val command: String, val lines: List<String>, val elapsedMs: Long = 0)

/** What a batch produced. Replies that came back before a failure are kept. */
data class BatchResult(
    var link: LinkKind? = null,
    /** Bluetooth: the system name; WiFi: host or address. */
    var target: String? = null,
    var connectMs: Long? = null,
    var banner: List<String> = emptyList(),
    val replies: MutableList<CommandReply> = mutableListOf(),
    /** True once any command has been written: from then on nothing may be resent or sent another way. */
    var sentAny: Boolean = false,
    var failure: LinkError? = null,
) {
    /** A failure before anything was sent: the caller may try again or use the other link. */
    /** A connect that got no answer at all within its time (not refused, not dropped). */
    val noAnswer get() = (failure as? LinkError.ConnectFailed)?.noAnswer == true
    val isConnectionFailure: Boolean get() = failure != null && !sentAny

    /** Connected, but the shell did not answer: another client has the Pico's one shell. */
    val isPicoBusy: Boolean get() = !sentAny && failure == LinkError.NoBanner
}

sealed class LinkError {
    abstract val description: String
    override fun toString() = description

    data class BluetoothUnavailable(val why: String) : LinkError() {
        override val description get() = "Bluetooth is not available ($why)."
    }
    data class ConnectFailed(val why: String, val noAnswer: Boolean = false) : LinkError() {
        override val description get() = "Could not connect: $why"
    }
    data object ServiceNotFound : LinkError() {
        override val description get() = "Connected, but the Pico's shell service was not found."
    }
    data object NoBanner : LinkError() {
        override val description get() =
            "Connected, but the Pico's shell did not answer: it is busy with another client (the PC launcher, a screen or a telnet session). Nothing was sent."
    }
    /** No prompt after this command: it may have reached the Pico, so it is not resent. */
    data class NoPrompt(val command: String, val partial: String) : LinkError() {
        override val description get() =
            "No prompt after \"$command\". It may have reached the Pico, so it was not sent again." +
                (if (partial.isEmpty()) "" else " Partial reply: $partial")
    }
    data class Disconnected(val why: String) : LinkError() {
        override val description get() = "The link dropped: $why"
    }
    data object NoAddress : LinkError() {
        override val description get() = "No WiFi address known for this system yet (connect once over Bluetooth)."
    }
    data object Busy : LinkError() {
        override val description get() = "Another batch is still running in this app."
    }
    /** The command is for another machine than the one that runs: nothing was done. */
    data class WrongMachine(val why: String) : LinkError() {
        override val description get() = why
    }
    data class PicoBusy(val seconds: Int) : LinkError() {
        override val description get() =
            "The Pico stayed busy with another client for $seconds s. Nothing was sent; try again in a moment."
    }
}

/** Thrown inside a link's run to end it with a [LinkError]. */
class LinkFail(val error: LinkError) : Exception(error.description)

/**
 * Reading the shell's output, the same way as the screens (`esp32p4/main/pico.c`) and `web/server.py`.
 *
 * * Telnet option negotiation (IAC verb option) and carriage returns are dropped.
 * * The prompt is "> " at the start of a line. The Pico mirrors its debug log into the session and a command's log
 *   lines can arrive *after* its prompt, so a reply ends at the **first** prompt.
 * * Our own echo is the command at the start of the first line, as a whole word.
 */
object ShellReply {
    /** The received bytes as text: Latin-1, without telnet negotiation and without "\r". */
    fun clean(data: ByteArray, length: Int = data.size): String {
        val out = StringBuilder(length)
        var i = 0
        while (i < length) {
            val c = data[i].toInt() and 0xff
            if (c == 255) { i += 3; continue }
            if (c != 0x0D) out.append(c.toChar())
            i++
        }
        return removeDebugLog(out.toString())
    }

    private val coloured = Regex("\u001B\\[[0-9;]*m[^\u001B]*?\u001B\\[0?m\n?")
    private val codes = Regex("\u001B\\[[0-9;]*[A-Za-z]")

    /** The Pico's mirrored debug log is coloured (ESC[0;36m ... ESC[0m) and can land anywhere, even inside our echo. */
    fun removeDebugLog(text: String): String {
        if (!text.contains('\u001B')) return text
        return codes.replace(coloured.replace(text, ""), "")
    }

    /** The text before the first prompt (the [n]th, for a group of commands), or null if it has not arrived. */
    fun beforePrompt(text: String, n: Int = 1): String? {
        var seen = 0
        if (text.startsWith("> ") && ++seen == n) return ""
        var i = -1
        while (true) {
            i = text.indexOf("\n> ", i + 1)
            if (i < 0) return null
            if (++seen == n) return text.substring(0, i)
        }
    }

    fun beforePrompt(data: ByteArray, length: Int = data.size, n: Int = 1): String? = beforePrompt(clean(data, length), n)

    private fun isBlank(c: Char) = c == ' ' || c == '\t'

    /** Reply lines from the text before the prompt: our echo removed, trimmed, empty lines dropped. */
    fun lines(text: String, command: String?): List<String> {
        val out = mutableListOf<String>()
        text.split("\n").forEachIndexed { i, raw ->
            var l = raw
            if (i == 0 && !command.isNullOrEmpty() && l.startsWith(command)) {
                val rest = l.substring(command.length)
                if (rest.isEmpty() || rest[0].isWhitespace()) l = rest
            }
            val t = l.trim(::isBlank)
            if (t.isNotEmpty()) out.add(t)
        }
        return out
    }
}

/** A growing byte buffer shared between a reader thread and the link. */
class ByteBuffer {
    private var bytes = ByteArray(1024)
    private var size = 0

    @Synchronized fun append(b: ByteArray, off: Int = 0, len: Int = b.size) {
        if (size + len > bytes.size) bytes = bytes.copyOf(maxOf(bytes.size * 2, size + len))
        System.arraycopy(b, off, bytes, size, len)
        size += len
    }

    @Synchronized fun clear() { size = 0 }

    @Synchronized fun beforePrompt(n: Int = 1): String? = ShellReply.beforePrompt(bytes, size, n)

    @Synchronized fun text(): String = ShellReply.clean(bytes, size)
}
