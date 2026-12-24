package com.davidclark.retronano.play

import com.davidclark.retronano.link.groupSize
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.booleanOrNull
import kotlinx.serialization.json.doubleOrNull
import kotlinx.serialization.json.intOrNull
import kotlinx.serialization.json.jsonObject

/* Starting an Acorn title by typing on it, as the web launcher does (launcher/acorn/server.py `start`, pico.py). What to
 * type is in the title's record, and each machine's keys and waiting times are in the list's system.json
 * (docs/card-format-acorn.md): no special cases here. */

private fun JsonObject.str(k: String) = (this[k] as? JsonPrimitive)?.takeIf { it.isString }?.content
private fun JsonObject.num(k: String) = (this[k] as? JsonPrimitive)?.doubleOrNull
private fun JsonObject.flag(k: String) = (this[k] as? JsonPrimitive)?.booleanOrNull == true

/** The Acorn list's system.json. */
class AcornSystem(val machines: Map<String, Machine>, val fullResetMs: Long, val dinMs: Long, val padPort: Map<String, String>) {
    class Machine(val id: String, val bootMs: Long, val lineMs: Long, val fullReset: Boolean, val coproOff: Boolean,
                  val grouped: Boolean, val keyPauseMs: Long, val keys: Map<Char, Pair<Int, Int>>)

    companion object {
        private fun ms(seconds: Double?) = Math.round((seconds ?: 0.0) * 1000)

        fun parse(text: String): AcornSystem {
            val o = Json.parseToJsonElement(text).jsonObject
            val ms = (o["machines"] as? JsonObject ?: JsonObject(emptyMap())).mapValues { (id, v) ->
                val m = v.jsonObject
                Machine(id, ms(m.num("boot")), ms(m.num("line")), m.str("reset") == "full", m.flag("copro_off"),
                    m.flag("grouped_keys"), ms(m.num("key_pause")),
                    (m["keys"] as? JsonObject ?: JsonObject(emptyMap())).entries.filter { it.key.length == 1 }.associate { (k, x) ->
                        val a = x as JsonArray
                        k[0] to ((a[0] as JsonPrimitive).intOrNull!! to (a[1] as JsonPrimitive).intOrNull!!)
                    })
            }
            val port = (o["pad_port"] as? JsonObject)?.mapValues { (it.value as JsonPrimitive).content } ?: mapOf("1" to "2", "2" to "1")
            return AcornSystem(ms, ms(o.num("full_reset_wait")), ms(o.num("din_wait")), port)
        }
    }
}

object AcornPlay {
    private const val SHIFT = 0xE1
    private const val CTRL = 0xE0
    private const val CAPS = 0x39
    private const val RETURN = 0x28
    private const val BREAK = 0x45
    /** Between two messages with keys: over WiFi they would come closer together than an Acorn reads its keyboard. */
    private const val BETWEEN_MS = 40L
    private fun hex(n: Int) = "%02x".format(n)

    data class Start(val lines: List<String>, val shift: Boolean)

    /** Shows on the Beeb's or Master's screen what it sees (the web launcher's JOYSTICK_TEST): the fire buttons (1, 2, 3 = both),
     *  then joystick 1's left/right (left 255, right 0) and up/down (up 255, down 0), about 128 in the middle. */
    val JOYSTICK_TEST = Start(listOf("10 CLS:PRINT TAB(0,4)\"FIRE  LEFT/RIGHT  UP/DOWN\"",
        "20 PRINT TAB(0,6);ADVAL(0)AND3;TAB(6,6);ADVAL(1)DIV256;\"   \";TAB(18,6);ADVAL(2)DIV256;\"   \":GOTO 20", "RUN"), shift = false)

    // ---- what a record says
    fun machineOf(rec: JsonObject) = rec.str("machine") ?: rec.str("profile") ?: "beeb"

    /** How [rec] starts on [machine]: the Electron has its own way where it differs. */
    fun startOf(rec: JsonObject, machine: String): Start {
        val s = ((if (machine == "electron") rec["start_electron"] else null) ?: rec["start"]) as? JsonObject
            ?: throw StepsError("This title's record doesn't say how to start it.")
        return Start((s["type"] as? JsonArray)?.map { (it as JsonPrimitive).content } ?: emptyList(), s.flag("shift"))
    }

    /** Only lists the disk: it doesn't start by itself. */
    fun onlyLists(s: Start) = s.lines.lastOrNull()?.endsWith("OS.\"CAT\"") == true

    data class DiskFile(val name: String, val size: Int, val load: Int, val exec: Int, val basic: Boolean, val line: String?) {
        /** Worth offering: BASIC, or starts at an address a program can have. */
        val runs get() = basic || exec in 0x100 until 0x8000
    }

    fun files(disk: JsonObject): List<DiskFile> = (disk["files"] as? JsonArray)?.mapNotNull { e ->
        val a = e as? JsonArray ?: return@mapNotNull null
        fun n(i: Int) = (a.getOrNull(i) as? JsonPrimitive)?.intOrNull ?: 0
        DiskFile((a[0] as JsonPrimitive).content, n(1), n(2), n(3), n(4) != 0, (a.getOrNull(5) as? JsonPrimitive)?.content)
    } ?: emptyList()

    /** The line that starts one file of a disk (records.py `file_line`). */
    fun fileLine(disk: JsonObject, f: DiskFile): String {
        f.line?.let { return it }
        val name = ":${(disk["drive"] as? JsonPrimitive)?.intOrNull ?: 0}.${f.name}"
        val page = if (f.load and 0xFF == 0 && f.load in 0xE00..0x7000) f.load else 0x1900
        return "${disk.str("insert")}:" + if (f.basic) "PA.=&%X:CH.\"%s\"".format(page, name) else "OS.\"RUN $name\""
    }

    /** player -> input -> key code or joystick action. */
    fun controls(rec: JsonObject): Map<String, Map<String, String>> = (rec["controls"] as? JsonObject)?.mapValues { (_, m) ->
        (m as? JsonObject)?.mapValues { (it.value as JsonPrimitive).content } ?: emptyMap()
    } ?: emptyMap()

    // ---- the Pico's commands
    /** The `key` commands that type [text] with Return after it (capitals: the machines start with Caps Lock on). */
    fun keyCommands(text: String, m: AcornSystem.Machine): List<String> {
        val out = mutableListOf<String>()
        for (ch in text.uppercase()) {
            val (key, mod) = m.keys[ch] ?: throw StepsError("There is no key for \"$ch\" on the ${Cores.name(m.id)}.")
            if (mod != 0) out += "key ${hex(mod)} down"
            out += "key ${hex(key)} tap"
            if (mod != 0) out += "key ${hex(mod)} up"
        }
        return out + "key ${hex(RETURN)} tap"
    }

    /** Commands that go to the Pico in one message each (joined with "\r"; its input buffer holds 256 bytes). The same key
     *  twice starts a new message: in between the machine sees it come up. */
    fun grouped(commands: List<String>, size: Int = 180): List<String> {
        val out = mutableListOf<MutableList<String>>()
        var last: String? = null
        for (c in commands) {
            val key = c.takeIf { it.endsWith("tap") }
            if (out.isEmpty() || (key != null && key == last) || out.last().sumOf { it.length + 1 } + c.length + 1 > size) out += mutableListOf<String>()
            out.last() += c
            if (key != null) last = key
        }
        return out.map { it.joinToString("\r") }
    }

    private fun type(line: String, m: AcornSystem.Machine): List<String> {
        val keys = keyCommands(line, m)
        val messages = if (m.grouped) grouped(keys) else keys
        val gap = maxOf(m.keyPauseMs, BETWEEN_MS)
        return messages.flatMap { listOf("pause $gap", it) } + "key release"
    }

    /** Lets go of what a real keyboard may hold down (Break doesn't, and an A500's Caps Lock counts as held while lit). */
    private val letGo = listOf(CAPS, SHIFT, CTRL).map { "key ${hex(it)} tap" } + "key release"

    /** To a fresh BASIC prompt. [full]: its ROMs again too, which no kind of Break does. The Atom gets a plain Break, because
     *  with Ctrl it leaves its card interface off. */
    fun reset(sys: AcornSystem, m: AcornSystem.Machine, full: Boolean): List<String> = letGo + when {
        full -> listOf("reset", "pause ${sys.fullResetMs + m.bootMs}")
        m.id == "atom" -> listOf("key ${hex(BREAK)} tap", "key release", "pause ${m.bootMs}")
        else -> listOf("key ${hex(CTRL)} down", "key ${hex(BREAK)} tap", "key release", "pause ${m.bootMs}")
    }

    fun breakKey() = listOf("key ${hex(BREAK)} tap", "key release")

    fun controlCommands(sys: AcornSystem, controls: Map<String, Map<String, String>>): List<String> =
        controls.flatMap { (p, m) -> m.map { (i, t) -> "padmap set ${sys.padPort[p] ?: p} $i $t" } }

    /** Everything one Play sends, once its machine runs. [fresh]: its core was loaded just now. */
    fun commands(sys: AcornSystem, m: AcornSystem.Machine, start: Start, controls: Map<String, Map<String, String>>,
                 copro: Boolean, fresh: Boolean): List<String> = buildList {
        add("padmap clear")                              // the last game's controls would press keys into this
        if (copro) add("set C 0")                        // the games are for the machine without its co-processor
        addAll(reset(sys, m, full = m.fullReset && (copro || !fresh)))
        start.lines.forEachIndexed { i, line ->
            addAll(type(line, m))
            if (start.shift || i + 1 < start.lines.size) add("pause ${m.lineMs}")     // nothing is typed after the last one
        }
        if (start.shift) {
            // not while it still uses the card; Shift stays down for a while: the disk ROM looks at it late in the restart
            val dins = Regex("DIN ").findAll(start.lines.lastOrNull() ?: "").count()
            addAll(listOf("pause ${sys.dinMs * dins}", "key ${hex(SHIFT)} down", "key ${hex(BREAK)} tap", "pause 2000", "key release"))
        }
        addAll(controlCommands(sys, controls))
    }

    /** Every command of a (grouped) message said OK. */
    fun ok(command: String, lines: List<String>): Boolean {
        val said = lines.map { it.removePrefix("> ") }
        return said.none { it.startsWith("ERROR") || it.startsWith("usage") } && said.count { it.startsWith("OK") } >= groupSize(command)
    }

    /** Sends [commands] to an Acorn: only if [machine] still runs, stopped at the first that fails, and no key left down. */
    suspend fun send(board: Board, machine: String, commands: List<String>, log: StepLog) {
        var wrong: String? = null
        val r = board.run(listOf("machine") + commands) { reply ->
            if (reply.command == "machine") {
                val n = Cores.parse(reply.lines)
                board.learn(n)
                if (n.running != machine) wrong = "The ${Cores.name(n.running)} is running now, not the ${Cores.name(machine)}."
                wrong != null
            } else !ok(reply.command, reply.lines)
        }
        val bad = r.replies.firstOrNull { it.command != "machine" && !ok(it.command, it.lines) }
        val problem = wrong ?: bad?.let { "${it.command.replace('\r', ';')}: ${it.lines.joinToString(" ")}" } ?: r.failure?.description
        if (problem != null) {
            if (wrong == null && r.sentAny) board.run(listOf("key release"))
            throw StepsError(problem)
        }
        log.lines += "sent ${r.replies.size - 1} messages over ${r.link?.label}"
    }

    /** Starts [start] on [machine]; [first]: what must reach the card before it (the Atom is about to restart anyway). */
    suspend fun play(board: Board, sys: AcornSystem, machine: String, start: Start, controls: Map<String, Map<String, String>>,
                     id: String, first: suspend (StepLog) -> Unit): StepLog = act(board) { log ->
        val m = sys.machines[machine] ?: throw StepsError("The list's system.json has no machine called $machine.")
        first(log)
        val fresh = board.switchTo(machine) { board.step = it; log.lines += it }
        var copro = false
        if (m.coproOff) {
            val r = board.run(listOf("set"))
            val reply = r.replies.firstOrNull() ?: throw StepsError(r.failure?.description ?: "No answer from the board.")
            copro = "C=1" in reply.lines.joinToString(" ").split(" ")
        }
        board.step = "Restarting the machine and typing the start commands"
        board.live = null
        log.lines += start.lines
        if (start.shift) log.lines += "Shift+Break"
        send(board, machine, commands(sys, m, start, controls, copro, fresh), log)
        board.live = id
    }

    /** One job on the board; its outcome as a log. */
    suspend fun act(board: Board, work: suspend (StepLog) -> Unit): StepLog {
        val log = StepLog()
        if (board.job.isLocked) board.step = "Waiting for the last job to finish"
        board.job.lock()
        try {
            work(log)
        } catch (e: StepsError) {
            log.ok = false
            log.lines += e.message ?: "failed"
        } finally {
            board.step = null
            board.job.unlock()
        }
        return log
    }
}
