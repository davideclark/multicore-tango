package com.davidclark.retronano.play

import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import com.davidclark.retronano.link.BatchResult
import com.davidclark.retronano.link.CommandReply
import com.davidclark.retronano.link.LinkMode
import com.davidclark.retronano.link.PicoConnector
import kotlinx.coroutines.delay
import kotlinx.coroutines.sync.Mutex

/** The machines a multicore board can run, by the Pico's names (`machine`), as the web launcher shows them. */
object Cores {
    val names = linkedMapOf("amiga" to "Amiga", "a500" to "Amiga 500", "beeb" to "BBC Micro", "master" to "BBC Master", "electron" to "Electron",
        "atom" to "Atom", "c64" to "Commodore 64", "rescue" to "rescue core")
    /** The Amiga cores: disks, settings and resets work on both ("a500": the exact 68000, docs/core-68000.md). */
    val AMIGAS = setOf("amiga", "a500")
    val ACORN = listOf("beeb", "master", "electron", "atom")
    fun name(id: String?) = names[id] ?: id ?: "?"

    /** What `machine` says. */
    data class Now(val running: String?, val shares: Boolean, val onlyAmiga: Boolean, val error: String? = null)

    fun parse(lines: List<String>): Now {
        // an Amiga board with its own firmware: no such command, so the Amiga is all there is
        if (lines.any { "unknown command" in it }) return Now("amiga", shares = false, onlyAmiga = true)
        val m = lines.firstOrNull { it.startsWith("running: ") }?.removePrefix("running: ")?.trim()?.substringBefore(' ')
        return Now(m, lines.any { it.startsWith("card shared") }, false,
            if (m == null) whyNone(lines) else null)
    }

    /** No machine runs: what to do, not the Pico's trace. */
    private fun whyNone(lines: List<String>): String = when {
        lines.any { "did not hand over" in it } -> "The board got stuck while changing machine. Switch its power off and on."
        lines.any { "no acorn-tango core is running" in it } -> "No machine is running on the board. If this stays, switch its power off and on."
        else -> lines.joinToString(" ").ifEmpty { "the Pico doesn't say which machine runs" }
    }

    /** Why the card can't be written now, or null. The Amiga and the C64 always allow it, and an Acorn whose core shares the
     *  card; not the Atom, which a write restarts. */
    fun writeBlock(now: Now): String? = when {
        now.running == null -> now.error ?: "the board doesn't say which machine runs"
        now.running !in ACORN -> null
        now.running == "atom" -> "atom"
        !now.shares -> "acorn"
        else -> null
    }
}

/** What runs on one board, and changing it. Each launcher asks: another one may have changed it meanwhile. */
class Board(private val send: suspend (List<String>, ((CommandReply) -> Boolean)?) -> BatchResult, private val tryBluetoothAgain: () -> Unit) {
    constructor(connector: PicoConnector, systemId: String) : this(
        { commands, stopWhen -> connector.run(systemId, commands, LinkMode.AUTO, stopWhen = stopWhen).result },
        { connector.tryBluetoothAgain(systemId) })

    var now by mutableStateOf<Cores.Now?>(null)
        private set
    /** What a Play or a switch is doing, for the page. */
    var step by mutableStateOf<String?>(null)
    /** One Play, switch or save at a time. */
    val job = Mutex()
    /** The title whose controls the Pico has. */
    var live by mutableStateOf<String?>(null)
    val running get() = now?.running

    suspend fun run(commands: List<String>, stopWhen: ((CommandReply) -> Boolean)? = null): BatchResult =
        send(commands, stopWhen)

    fun learn(n: Cores.Now) { now = n }

    suspend fun refresh(): Cores.Now {
        val r = run(listOf("machine"))
        val reply = r.replies.firstOrNull()
        val n = if (reply == null) Cores.Now(null, false, false, r.failure?.description ?: "No answer from the board.")
            else Cores.parse(reply.lines)
        if (reply != null || now == null) now = n
        return n
    }

    /** Changes to [machine] and waits until the Pico, which restarts with it, says it runs. False: it did already.
     *  Throws [StepsError] with the reason when it doesn't. */
    suspend fun switchTo(machine: String, say: (String) -> Unit): Boolean {
        val before = refresh()
        if (before.running == machine) return false
        if (before.running == null) throw StepsError(before.error ?: "No answer from the board.")
        if (before.onlyAmiga) throw StepsError("This board has only an Amiga.")
        say("Changing to the ${Cores.name(machine)}: about 15 seconds")
        live = null
        val r = run(listOf("machine $machine"))
        val answer = r.replies.firstOrNull()?.lines?.joinToString(" ")
        if (answer != null && !answer.contains("OK: switching")) throw StepsError(answer)
        // no answer: it restarts at once, sometimes before its answer is out; but never sent is a failure
        if (answer == null && !r.sentAny) throw StepsError(r.failure?.description ?: "No answer from the board.")
        now = null
        delay(3000)
        val end = System.currentTimeMillis() + SWITCH_MS
        var last = "no answer"
        while (System.currentTimeMillis() < end) {
            tryBluetoothAgain()
            val n = refresh()
            if (n.running == machine) {
                tryBluetoothAgain()
                return true
            }
            last = n.running?.let { "the ${Cores.name(it)} is running" } ?: n.error ?: last
            delay(1000)
        }
        throw StepsError("The ${Cores.name(machine)} did not start: $last")
    }

    companion object { const val SWITCH_MS = 75_000L }
}
