package com.davidclark.retronano.play

import com.davidclark.retronano.link.BatchResult
import com.davidclark.retronano.link.CommandReply
import com.davidclark.retronano.link.LinkError
import com.davidclark.retronano.link.LinkMode
import com.davidclark.retronano.link.PicoConnector
import com.davidclark.retronano.link.pauseMillis

/*
 * Play and the disk actions: a port of `web/server.py` `play()`, `insert()`, `mydisk()` and `protect()`, same order
 * (via ios/RetroNano Play/Steps.swift).
 *
 * Safety rules (HANDOFF.md, `tools/check_play_order.py`):
 * * `reset hold` comes before anything changes (mount, eject, set), and `reset release` always follows, even after
 *   a failure or a dropped connection.
 * * `padmap load <section>/<entry>` comes after the disks and settings and before the release; a Pico without it
 *   still plays the title.
 * * `save quiet` comes last before the release (a power-on starts the title again); never fatal.
 * * Hard disks are mounted one at a time with a pause between them (the core reads each image's RDB).
 * * After a Kickstart change a second `reset` follows the release, in the same session.
 * * Nothing is resent after it may have reached the Pico.
 */

/** The machines are defined once, in the title list's system.json ("machines": each one's `set` letters, T cpu,
 *  Z turbo, C chipset, K kickstart, Y chip, X slow, Q fast); the app keeps no table of its own. */
object Profiles {
    /** The order `set` changes are sent in. */
    val order = listOf("T", "Z", "C", "K", "Y", "X", "Q")
}

/** What Play needs to know about a title. */
data class PlayTitle(
    val title: String,
    val section: String,
    /** Card entry number for the pad mapping (`padmap load <section>/<entry>`); null = none. */
    val entry: Int? = null,
    /** Machine profile name; null = "A1200" when [aga], else "A500" (a user override wins). */
    val profile: String? = null,
    val aga: Boolean = false,
    /** Extra `set` options over the profile's. */
    val options: Map<String, Int> = emptyMap(),
    /** Floppy images on the card, DF0 first. */
    val disks: List<String> = emptyList(),
    /** Hard disk images (DH0, DH1). */
    val hdd: List<String> = emptyList(),
    /** Set when the title cannot run on this machine; Play refuses with this text. */
    val unsupported: String? = null,
    /** Sent right after `reset hold`, before the disks (Play WHDLoad: `eject 0`, then the Pico's `whd ...`). */
    val prep: List<String> = emptyList(),
    /** Per drive (DF0 first), the card path Play puts in it, null = empty; its size is the drive count (`set D`).
     *  Null: the old way, [disks] in DF0, DF1 with the drives given to Play (Play WHDLoad, Update slave). */
    val mounts: List<String?>? = null,
    /** One of My disks is in [mounts]: writing on (`set P 0`) so the game can save to it. */
    val writable: Boolean = false,
    /** The Pico keeps the disks and machine on its card (`save quiet`, while held), so a power-on starts this title
     *  again (2026-12-19); false for one-off jobs (Update slave, a WHDLoad pack install). */
    val save: Boolean = true,
) {
    fun profileName(override: String?) = override ?: profile ?: if (aga) "A1200" else "A500"
}

class StepsError(message: String) : Exception(message)

/** The steps of one Play, worked out from the Pico's current options. Pure: tested without a Pico. */
data class PlayPlan(
    /** Sent while the Amiga is held in reset: the disks, then the machine changes. May contain "pause <ms>". */
    val whileHeld: List<String>,
    val padmap: String?,
    /** A `set K` change: a second reset follows the release. */
    val kickstartChanged: Boolean,
    val profile: String,
) {
    companion object {
        const val HDD_SETTLE_MS = 500

        fun make(t: PlayTitle, current: Map<String, Int>, machines: Map<String, Map<String, Int>>, drives: Int = 2,
                 profileOverride: String? = null): PlayPlan {
            t.unsupported?.let { throw StepsError(it) }
            if (machines.isEmpty()) throw StepsError("No machines defined in the title list (system.json)")
            val profile = t.profileName(profileOverride)
            val base = machines[profile] ?: throw StepsError("No machine called $profile is defined in the title list")
            // no hard disk: IDE off, or DH0/DH1 mount and take chip RAM (Banshee, Pinball Illusions: out of memory)
            // D (the floppy drives) is not sent from the machine: the title's count is (DrivePlan.count)
            val want = (base + t.options - "D").let { if (t.hdd.isEmpty() && "I" !in it) it + ("I" to 0) else it }

            val changes = mutableListOf<String>()
            for (k in Profiles.order + want.keys.filter { it !in Profiles.order }.sorted()) {
                val v = want[k] ?: continue
                if (current[k] != v) changes += "set $k $v"
            }
            val nd = t.mounts?.size?.coerceIn(1, 4) ?: drives
            if (current["D"] != nd - 1) changes += "set D ${nd - 1}"
            // Play write-protects the floppies again, as the screens; unless the title asks otherwise (Update slave: the
            // update floppy goes in writable so the Amiga can mark it done, docs/whdupdate-done-2026-12-03.md), or one
            // of My disks is in its plan (writing on, to save to it)
            if (t.writable) { if (current["P"] != 0) changes += "set P 0" }
            else if (want["P"] == null && current["P"] != 1) changes += "set P 1"

            val disks = mutableListOf<String>()
            if (t.mounts != null) {
                for (drive in 0 until 4) {          // the drives above the count emptied too: they are off
                    val p = if (drive < nd) t.mounts.getOrNull(drive) else null
                    disks += if (p != null) "mount $drive $p" else "eject $drive"
                }
            } else for (drive in 0 until drives) {
                disks += if (drive < t.disks.size) "mount $drive ${t.disks[drive]}" else "eject $drive"
            }
            if (t.hdd.isNotEmpty()) {
                // DH0 and DH1 are drives 4 and 5, one at a time: the core reads each new image's RDB.
                t.hdd.take(2).forEachIndexed { k, path ->
                    if (k > 0) disks += "pause $HDD_SETTLE_MS"
                    disks += "mount ${4 + k} $path"
                }
                if (t.hdd.size < 2) disks += "eject 5"
            }
            return PlayPlan(
                whileHeld = disks + changes,
                padmap = t.entry?.let { "padmap load ${t.section}/$it" },
                kickstartChanged = changes.any { it.startsWith("set K ") },
                profile = profile,
            )
        }
    }
}

/** Runs batches on one system. [ConnectorShell] in the app; a fake shell in the tests. */
interface ShellRunner {
    /** Why the card can't be written now (the Atom runs and would restart), or null. */
    suspend fun writeBlock(): String? = null

    suspend fun run(commands: List<String>, stopWhen: ((CommandReply) -> Boolean)? = null): BatchResult
}

/** What happened, for the screen. */
data class StepLog(
    var ok: Boolean = true,
    val lines: MutableList<String> = mutableListOf(),
    /** Set when the release may not have reached the Pico: the Amiga may still be held in reset. */
    var releaseUncertain: Boolean = false,
    var profile: String? = null,
) {
    fun add(r: BatchResult) {
        for (reply in r.replies) {
            lines += "> ${reply.command}"
            lines += reply.lines
        }
        r.failure?.let { lines += "ERROR: ${it.description}" }
    }
}

object Steps {
    const val SAVED_DIR = "Saved"

    /** An "ERROR ..." or "usage ..." reply fails a step (server.py `ok()`). */
    fun failed(reply: CommandReply) = reply.lines.any { it.startsWith("ERROR") || it.startsWith("usage") }

    /** The Pico's current options from `set` ("T=0 Z=0 C=0 ..."), as server.py `options()`. */
    fun parseOptions(lines: List<String>): Map<String, Int> {
        val opts = mutableMapOf<String, Int>()
        for (w in lines.joinToString(" ").split(" ")) {
            if (w.length > 2 && w[1] == '=') w.substring(2).toIntOrNull()?.let { opts[w.substring(0, 1)] = it }
        }
        return opts
    }

    /** Start a title: hold, disks and machine, pad mapping, always release, second reset after a Kickstart change. */
    suspend fun play(t: PlayTitle, shell: ShellRunner, machines: Map<String, Map<String, Int>>, drives: Int = 2,
                     profileOverride: String? = null, settleMs: Int = 1500): StepLog {
        val log = StepLog()
        t.unsupported?.let { log.ok = false; log.lines += it; return log }

        // Read the machine first; nothing has changed yet, so a failure here needs no release.
        val r0 = shell.run(listOf("set"))
        val setReply = r0.replies.firstOrNull()
        if (r0.failure != null || setReply == null || failed(setReply)) {
            log.add(r0)
            log.ok = false
            log.lines += "Nothing was changed on the Amiga."
            return log
        }
        // one of My disks in the plan: it must be on the card (server.py play()); nothing has changed yet
        val mine = t.mounts.orEmpty().filterNotNull().filter { it.startsWith("$SAVED_DIR/") }
        if (mine.isNotEmpty()) {
            val ls = shell.run(listOf("ls $SAVED_DIR"))
            val reply = ls.replies.firstOrNull()
            if (ls.failure != null || reply == null || failed(reply)) {
                log.add(ls); log.ok = false; log.lines += "Nothing was changed on the Amiga."; return log
            }
            val have = reply.lines.map { "$SAVED_DIR/${it.trim()}" }.toSet()
            mine.firstOrNull { it !in have }?.let { p ->
                log.ok = false
                log.lines += "My disk \"${p.removePrefix("$SAVED_DIR/").removeSuffix(".adf")}\" is not on the card: choose another for the plan"
                return log
            }
        }
        val plan = try {
            PlayPlan.make(t, parseOptions(setReply.lines), machines, drives, profileOverride)
        } catch (e: StepsError) {
            log.ok = false; log.lines += (e.message ?: "refused"); return log
        }
        log.profile = plan.profile

        // Hold the Amiga in reset BEFORE anything changes under it, then release, and after a Kickstart change reset
        // again 1.5 s later: all in ONE session, as web/server.py does (a new connection per step let the second reset
        // arrive after the first boot's Guru). Stopped at the first ERROR, except the pad mapping.
        val save = if (t.save) "save quiet" else null
        val held = listOf("reset hold") + t.prep + plan.whileHeld + listOfNotNull(plan.padmap, save)
        var batch = held + "reset release"
        val secondReset = plan.kickstartChanged && settleMs > 0
        if (secondReset) batch = batch + listOf("pause $settleMs", "reset")
        val optional = { c: String -> c.startsWith("padmap") || c == save }   // their failure does not stop Play
        val r1 = shell.run(batch) { reply -> if (optional(reply.command)) false else failed(reply) }
        log.add(r1)
        val heldReplies = r1.replies.filter { it.command != "reset release" && it.command != "reset" }
        var ok = heldReplies.size == held.count { pauseMillis(it) == null } &&
            heldReplies.none { !optional(it.command) && failed(it) }
        plan.padmap?.let { p ->
            r1.replies.firstOrNull { it.command == p }?.takeIf { failed(it) }?.let { pr ->
                log.lines += if (pr.lines.any { it.contains("unknown command") }) "(this Pico has no pad mappings)"
                else "(pad mapping not loaded)"
            }
        }

        save?.let { s ->
            r1.replies.firstOrNull { it.command == s }?.takeIf { failed(it) }?.let { log.lines += "(settings not saved)" }
        }

        // Never leave it held: if the batch stopped or dropped before its release, the release goes on its own.
        var released = r1.replies.firstOrNull { it.command == "reset release" }?.let { !failed(it) } == true
        if (!released) {
            val rel = shell.run(listOf("reset release"))
            log.add(rel)
            released = rel.failure == null && rel.replies.firstOrNull()?.let { !failed(it) } == true
        }
        if (!released) {
            log.releaseUncertain = true
            log.lines += "The release may not have reached the Pico: the Amiga may still be held in reset."
        }
        ok = ok && released
        if (ok && secondReset) {
            val r2 = r1.replies.firstOrNull { it.command == "reset" }
            log.lines += "(second reset after $settleMs ms: Kickstart changed)"
            ok = r2?.let { !failed(it) } == true && r1.failure == null
        }
        log.ok = ok
        return log
    }

    /** One of a title's disks into a drive, no reset. [protect]: write-protect again first. */
    suspend fun insert(t: PlayTitle, disk: Int, drive: Int, protect: Boolean, shell: ShellRunner): StepLog {
        val log = StepLog()
        if (disk !in t.disks.indices || drive !in 0..3) { log.ok = false; log.lines += "no such disk or drive"; return log }
        val steps = (if (protect) listOf("set P 1") else emptyList()) + "mount $drive ${t.disks[disk]}"
        val r = shell.run(steps, ::failed)
        log.add(r)
        log.ok = r.failure == null && r.replies.none(::failed) && r.replies.size == steps.size
        return log
    }

    /** The rule for a disk name: 1-30 characters, none of \ / : * ? " < > | ; and no dot at either end. */
    fun cleanDiskName(name: String): String? {
        val n = name.trim().split(Regex("\\s+")).filter { it.isNotEmpty() }.joinToString(" ")
        if (n.length !in 1..30 || n.any { it in "\\/:*?\"<>|;" } || n.first() == '.' || n.last() == '.') return null
        return n
    }

    /** My disks: eject, or put in (new = make it first) a writable disk of the user's. */
    suspend fun myDisk(new: Boolean, eject: Boolean, drive: Int, name: String, shell: ShellRunner): StepLog {
        val log = StepLog()
        if (drive !in 0..3) { log.ok = false; log.lines += "no such drive"; return log }
        val steps = if (eject) listOf("eject $drive") else {
            val n = cleanDiskName(name) ?: run {
                log.ok = false
                log.lines += "A disk name is 1-30 characters, without \\ / : * ? \" < > | ; or a dot at either end."
                return log
            }
            (if (new) listOf("newdisk $n") else emptyList()) + listOf("set P 0", "mount $drive $SAVED_DIR/$n.adf")
        }
        val r = shell.run(steps, ::failed)
        log.add(r)
        log.ok = r.failure == null && r.replies.none(::failed) && r.replies.size == steps.size
        return log
    }

    /** Floppy write protection for all drives; the disks in the drives go in again so AmigaDOS sees the change. */
    suspend fun protect(writable: Boolean, shell: ShellRunner): StepLog {
        val log = StepLog()
        val d = shell.run(listOf("drives"))
        val reply = d.replies.firstOrNull()
        if (d.failure != null || reply == null) { log.add(d); log.ok = false; return log }
        val inDrive = parseDrives(reply.lines)
        val steps = listOf("set P ${if (writable) 0 else 1}") + (0..3).mapNotNull { k -> inDrive[k]?.let { "mount $k $it" } }
        val r = shell.run(steps, ::failed)
        log.add(r)
        log.ok = r.failure == null && r.replies.none(::failed) && r.replies.size == steps.size
        return log
    }

    /** `drives` lines "0: Games/P/Pang.adf", "1: -": the drives with a disk in. */
    fun parseDrives(lines: List<String>): Map<Int, String> {
        val m = mutableMapOf<Int, String>()
        for (l in lines) {
            val i = l.indexOf(':')
            if (i < 0) continue
            val n = l.substring(0, i).trim().toIntOrNull() ?: continue
            val p = l.substring(i + 1).trim()
            if (p != "-" && p.isNotEmpty()) m[n] = p
        }
        return m
    }
}

/**
 * The app's shell for the Amiga's pages: batches through [PicoConnector] (auto link, busy waits) for one system. A board
 * may run another machine: `machine` is asked first in the same session, and disks, resets and settings then don't go out.
 * Only [ACORN_TOO] pass, and changes to the lists on the card unless the Atom runs, which they would restart.
 */
class ConnectorShell(val connector: PicoConnector, val systemId: String, val mode: LinkMode = LinkMode.AUTO,
                     /** The cores the commands are for: one of them must run. */
                     val on: Set<String> = Cores.AMIGAS) : ShellRunner {
    override suspend fun run(commands: List<String>, stopWhen: ((CommandReply) -> Boolean)?): BatchResult {
        if (commands.all { pauseMillis(it) != null || ACORN_TOO.matches(it) }) return connector.run(systemId, commands, mode, stopWhen = stopWhen).result
        val lists = commands.all { pauseMillis(it) != null || ACORN_TOO.matches(it) || LISTS.containsMatchIn(it) }
        var why: String? = null
        val r = connector.run(systemId, listOf("machine") + commands, mode) { reply ->
            if (reply.command == "machine") {
                val now = Cores.parse(reply.lines)
                why = if (lists) blocked(now) else if (now.running !in on)
                    "The ${Cores.name(now.running)} is running, not the ${Cores.name(on.first())}. Play changes the machine." else null
                why != null
            } else stopWhen?.invoke(reply) == true
        }.result
        r.replies.removeAll { it.command == "machine" }
        why?.let { r.failure = LinkError.WrongMachine(it) }
        return r
    }

    override suspend fun writeBlock(): String? {
        val r = connector.run(systemId, listOf("machine"), mode).result
        return blocked(Cores.parse(r.replies.firstOrNull()?.lines ?: return r.failure?.description ?: "No answer from the system."))
    }

    private fun blocked(now: Cores.Now) = when (val w = Cores.writeBlock(now)) {
        "atom", "acorn" -> "The ${Cores.name(now.running)} is running, and saving would restart it: change to another machine first."
        else -> w
    }

    companion object {
        private val ACORN_TOO = Regex("(machine|name|version|wifi|update|usb|padmap show|padmap help|lib (acorn )?(version|changes|get|read))( .*)?|fav( acorn)?")
        private val LISTS = Regex("^(lib|fav|padmap (set|clear) [a-z]+/)")
    }
}
