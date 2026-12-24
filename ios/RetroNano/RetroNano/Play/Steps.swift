import Foundation

/// Play and the disk actions: a port of `web/server.py` `play()`, `insert()`, `mydisk()` and `protect()`, same order.
///
/// Safety rules (HANDOFF.md, `tools/check_play_order.py`):
/// * `reset hold` comes before anything changes (mount, eject, set), and `reset release` always follows, even after
///   a failure or a dropped connection.
/// * `padmap load <section>/<entry>` comes after the disks and settings and before the release; a Pico without it
///   (older firmware: "ERROR: unknown command") still plays the title.
/// * Hard disks are mounted one at a time with a pause between them (the core reads each image's RDB).
/// * `save quiet` comes last before the release (a power-on starts the title again); never fatal.
/// * After a Kickstart change a second `reset` follows the release (1.3 -> 3.1 crashed on the first boot).
/// * Nothing is resent after it may have reached the Pico.

/// The machines are defined once, in the title list's system.json ("machines": each one's `set` letters: T cpu
/// 0=68000 1=68020, Z turbo, C chipset 0=OCS-A500 2=ECS 3=AGA, K kickstart, Y chip, X slow, Q fast); the app keeps no
/// table of its own (Library.system.machines).
enum Profiles {
    /// The order `set` changes are sent in (server.py follows the profile's key order).
    static let order = ["T", "Z", "C", "K", "Y", "X", "Q"]
}

/// What Play needs to know about a title (from the catalogue later; fixed data in step 3).
struct PlayTitle: Sendable {
    var title: String
    var section: String
    /// Card entry number for the pad mapping (`padmap load <section>/<entry>`); nil = none.
    var entry: Int?
    /// Machine profile name; nil = "A1200" when `aga`, else "A500" (a user override wins, as in server.py).
    var profile: String?
    var aga = false
    /// Extra `set` options over the profile's (e.g. ["X": 0]).
    var options: [String: Int] = [:]
    /// Floppy images on the Pico's card, DF0 first.
    var disks: [String] = []
    /// Hard disk images (DH0, DH1).
    var hdd: [String] = []
    /// Set when the title cannot run on this machine; Play refuses with this text.
    var unsupported: String?
    /// Sent right after `reset hold`, before the disks (Play WHDLoad: `eject 0`, then the Pico's `whd ...`, which
    /// writes the start line into the launch floppy before it is mounted).
    var prep: [String] = []
    /// Per drive (DF0 first), the card path Play puts in it, nil = empty; its size is the drive count (`set D`).
    /// Nil: the old way, `disks` in DF0, DF1 with the drives given to Play (Play WHDLoad, Update slave).
    var mounts: [String?]?
    /// One of My disks is in `mounts`: writing on (`set P 0`) so the game can save to it.
    var writable = false
    /// The Pico keeps the disks and machine on its card (`save quiet`, while held), so a power-on starts this title
    /// again (2026-12-19); false for one-off jobs (Update slave, a WHDLoad pack install).
    var save = true

    func profileName(override: String?) -> String {
        override ?? profile ?? (aga ? "A1200" : "A500")
    }
}

/// The steps of one Play, worked out from the Pico's current options. Pure: tested without a Pico.
struct PlayPlan: Equatable {
    /// Sent while the Amiga is held in reset: the disks, then the machine changes. May contain "pause <ms>".
    var whileHeld: [String]
    var padmap: String?
    /// A `set K` change: a second reset follows the release.
    var kickstartChanged: Bool
    var profile: String

    static let hddSettleMs = 500

    static func make(_ t: PlayTitle, current opts: [String: Int], machines: [String: [String: Int]], drives: Int = 2,
                     profileOverride: String? = nil) throws -> PlayPlan {
        if let u = t.unsupported { throw StepsError.refused(u) }
        if machines.isEmpty { throw StepsError.refused("No machines defined in the title list (system.json)") }
        let profile = t.profileName(override: profileOverride)
        guard let base = machines[profile] else {
            throw StepsError.refused("No machine called \(profile) is defined in the title list")
        }
        var want = base.merging(t.options) { _, extra in extra }
        // D (the floppy drives) is not sent from the machine: the title's count is (DrivePlan.count)
        want["D"] = nil
        // no hard disk: IDE off, or DH0/DH1 mount and take chip RAM (Banshee, Pinball Illusions: out of memory)
        if t.hdd.isEmpty, want["I"] == nil { want["I"] = 0 }

        var changes = [String]()
        for k in Profiles.order + want.keys.filter({ !Profiles.order.contains($0) }).sorted() {
            if let v = want[k], opts[k] != v { changes.append("set \(k) \(v)") }
        }
        let nd = t.mounts.map { min(max($0.count, 1), 4) } ?? drives
        if opts["D"] != nd - 1 { changes.append("set D \(nd - 1)") }
        // Play write-protects the floppies again, as the screens; unless the title asks otherwise (Update slave: the
        // update floppy goes in writable so the Amiga can mark it done), or one of My disks is in its plan (writing
        // on, to save to it)
        if t.writable {
            if opts["P"] != 0 { changes.append("set P 0") }
        } else if want["P"] == nil, opts["P"] != 1 {
            changes.append("set P 1")
        }

        var disks = [String]()
        if let mounts = t.mounts {
            for drive in 0..<4 {            // the drives above the count emptied too: they are off
                let p = drive < nd && drive < mounts.count ? mounts[drive] : nil
                disks.append(p.map { "mount \(drive) \($0)" } ?? "eject \(drive)")
            }
        } else {
            for drive in 0..<drives {
                disks.append(drive < t.disks.count ? "mount \(drive) \(t.disks[drive])" : "eject \(drive)")
            }
        }
        if !t.hdd.isEmpty {
            // DH0 and DH1 are drives 4 and 5. One at a time: the core reads each new image's RDB for its geometry,
            // and two reads asked for at once both get DH0's.
            for (k, path) in t.hdd.prefix(2).enumerated() {
                if k > 0 { disks.append("pause \(hddSettleMs)") }
                disks.append("mount \(4 + k) \(path)")
            }
            if t.hdd.count < 2 { disks.append("eject 5") }
        }
        return PlayPlan(whileHeld: disks + changes,
                        padmap: t.entry.map { "padmap load \(t.section)/\($0)" },
                        kickstartChanged: changes.contains { $0.hasPrefix("set K ") },
                        profile: profile)
    }
}

enum StepsError: Error, Equatable, CustomStringConvertible {
    case refused(String)
    var description: String {
        switch self { case .refused(let s): return s }
    }
}

/// Runs batches on one system. `PicoConnector` in the app; a fake shell in the tests.
@MainActor
protocol ShellRunner: AnyObject {
    func run(_ commands: [String], stopWhen: ((CommandReply) -> Bool)?) async -> BatchResult
    /// Why the card can't be written now (the Atom runs and would restart), or nil.
    func writeBlock() async -> String?
}

extension ShellRunner {
    func writeBlock() async -> String? { nil }
}

/// One line of what happened, for the screen.
struct StepLog: Sendable {
    var ok = true
    var lines: [String] = []
    /// Set when the release may not have reached the Pico: the Amiga may still be held in reset.
    var releaseUncertain = false
    var profile: String?

    mutating func add(_ r: BatchResult) {
        for reply in r.replies {
            lines.append("> \(reply.command)")
            lines += reply.lines
        }
        if let f = r.failure { lines.append("ERROR: \(f.description)") }
    }
}

@MainActor
enum Steps {
    /// An "ERROR ..." or "usage ..." reply fails a step (server.py `ok()`).
    nonisolated static func failed(_ reply: CommandReply) -> Bool {
        reply.lines.contains { $0.hasPrefix("ERROR") || $0.hasPrefix("usage") }
    }

    /// The Pico's current options from `set` ("T=0 Z=0 C=0 ..."), as server.py `options()`.
    nonisolated static func parseOptions(_ lines: [String]) -> [String: Int] {
        var opts = [String: Int]()
        for word in lines.joined(separator: " ").split(separator: " ") {
            let w = Array(word)
            if w.count > 2, w[1] == "=", let v = Int(String(w[2...])) { opts[String(w[0])] = v }
        }
        return opts
    }

    /// Start a title: hold, disks and machine, pad mapping, always release, second reset after a Kickstart change.
    static func play(_ t: PlayTitle, on shell: ShellRunner, machines: [String: [String: Int]], drives: Int = 2,
                     profileOverride: String? = nil, settleMs: Int = 1500) async -> StepLog {
        var log = StepLog()
        if let u = t.unsupported { log.ok = false; log.lines.append(u); return log }

        // Read the machine first; nothing has changed yet, so a failure here needs no release.
        let r0 = await shell.run(["set"], stopWhen: nil)
        guard r0.failure == nil, let setReply = r0.replies.first, !failed(setReply) else {
            log.add(r0)
            log.ok = false
            log.lines.append("Nothing was changed on the Amiga.")
            return log
        }
        // one of My disks in the plan: it must be on the card (server.py play()); nothing has changed yet
        let mine = (t.mounts ?? []).compactMap { $0 }.filter { $0.hasPrefix("\(savedDir)/") }
        if !mine.isEmpty {
            let ls = await shell.run(["ls \(savedDir)"], stopWhen: nil)
            guard ls.failure == nil, let reply = ls.replies.first, !failed(reply) else {
                log.add(ls)
                log.ok = false
                log.lines.append("Nothing was changed on the Amiga.")
                return log
            }
            let have = Set(reply.lines.map { "\(savedDir)/\($0.trimmingCharacters(in: .whitespaces))" })
            if let p = mine.first(where: { !have.contains($0) }) {
                log.ok = false
                let n = p.dropFirst(savedDir.count + 1).replacingOccurrences(of: ".adf", with: "")
                log.lines.append("My disk \"\(n)\" is not on the card: choose another for the plan")
                return log
            }
        }
        let plan: PlayPlan
        do {
            plan = try PlayPlan.make(t, current: parseOptions(setReply.lines), machines: machines, drives: drives,
                                     profileOverride: profileOverride)
        } catch {
            log.ok = false
            log.lines.append("\(error)")
            return log
        }
        log.profile = plan.profile

        // Hold the Amiga in reset BEFORE anything changes under it (a hard disk swapped under a running Amiga let a
        // write land in the wrong place; CPU, memory or Kickstart changed under a program crashes it). Then release,
        // and after a Kickstart change reset again 1.5 s later: all in ONE session, as web/server.py does. The second
        // reset has to land before the first boot on the new Kickstart crashes (about 2 s after the release): with a
        // new connection for each step it arrived after the Guru was on screen (user, 2026-12-02, Terminator 2 ADF
        // then WHDLoad: a Guru from the iPhone, none from the web launcher).
        // Stopped at the first ERROR, except the pad mapping, whose failure never stops a game.
        let save: String? = t.save ? "save quiet" : nil
        var held = ["reset hold"] + t.prep + plan.whileHeld
        if let p = plan.padmap { held.append(p) }
        if let save { held.append(save) }
        var batch = held + ["reset release"]
        let secondReset = plan.kickstartChanged && settleMs > 0
        if secondReset { batch += ["pause \(settleMs)", "reset"] }
        let optional = { (c: String) in c.hasPrefix("padmap") || c == save }   // their failure does not stop Play
        let r1 = await shell.run(batch) { reply in optional(reply.command) ? false : failed(reply) }
        log.add(r1)
        let heldReplies = r1.replies.filter { $0.command != "reset release" && $0.command != "reset" }
        var ok = heldReplies.count == held.filter({ pauseMilliseconds($0) == nil }).count && !heldReplies.contains(where: { !optional($0.command) && failed($0) })
        if let p = plan.padmap, let pr = r1.replies.first(where: { $0.command == p }), failed(pr) {
            log.lines.append(pr.lines.contains { $0.contains("unknown command") }
                             ? "(this Pico has no pad mappings)" : "(pad mapping not loaded)")
        }
        if let save, let sr = r1.replies.first(where: { $0.command == save }), failed(sr) {
            log.lines.append("(settings not saved)")
        }

        // Never leave it held: if the batch stopped or dropped before its release, the release goes on its own.
        var released = r1.replies.first(where: { $0.command == "reset release" }).map { !failed($0) } == true
        if !released {
            let rel = await shell.run(["reset release"], stopWhen: nil)
            log.add(rel)
            released = rel.failure == nil && rel.replies.first.map { !failed($0) } == true
        }
        if !released {
            log.releaseUncertain = true
            log.lines.append("The release may not have reached the Pico: the Amiga may still be held in reset.")
        }
        ok = ok && released
        if ok, secondReset {
            let r2 = r1.replies.first(where: { $0.command == "reset" })
            log.lines.append("(second reset after \(settleMs) ms: Kickstart changed)")
            ok = r2.map { !failed($0) } == true && r1.failure == nil
        }
        log.ok = ok
        return log
    }

    /// One of a title's disks into a drive, no reset (the disk picker). `protect`: write-protect again first
    /// (AmigaDOS reads the protection as the disk goes in).
    static func insert(_ t: PlayTitle, disk: Int, drive: Int, protect: Bool, on shell: ShellRunner) async -> StepLog {
        var log = StepLog()
        guard t.disks.indices.contains(disk), (0...3).contains(drive) else {
            log.ok = false; log.lines.append("no such disk or drive"); return log
        }
        let r = await shell.run((protect ? ["set P 1"] : []) + ["mount \(drive) \(t.disks[disk])"], stopWhen: failed)
        log.add(r)
        log.ok = r.failure == nil && !r.replies.contains(where: failed) && r.replies.count == (protect ? 2 : 1)
        return log
    }

    nonisolated static let savedDir = "Saved"

    /// My disks: eject, or put in (new = make it first) a writable disk of the user's.
    static func myDisk(new: Bool, eject: Bool, drive: Int, name: String, on shell: ShellRunner) async -> StepLog {
        var log = StepLog()
        guard (0...3).contains(drive) else { log.ok = false; log.lines.append("no such drive"); return log }
        let steps: [String]
        if eject {
            steps = ["eject \(drive)"]
        } else {
            let n = name.split(whereSeparator: \.isWhitespace).joined(separator: " ")
            guard (1...30).contains(n.count), !n.contains(where: { "\\/:*?\"<>|;".contains($0) }),
                  n.first != ".", n.last != "." else {
                log.ok = false
                log.lines.append("A disk name is 1-30 characters, without \\ / : * ? \" < > | ; or a dot at either end.")
                return log
            }
            steps = (new ? ["newdisk \(n)"] : []) + ["set P 0", "mount \(drive) \(savedDir)/\(n).adf"]
        }
        let r = await shell.run(steps, stopWhen: failed)
        log.add(r)
        log.ok = r.failure == nil && !r.replies.contains(where: failed) && r.replies.count == steps.count
        return log
    }

    /// Floppy write protection for all drives; the disks in the drives go in again so AmigaDOS sees the change.
    static func protect(writable: Bool, on shell: ShellRunner) async -> StepLog {
        var log = StepLog()
        let d = await shell.run(["drives"], stopWhen: nil)
        guard d.failure == nil, let reply = d.replies.first else { log.add(d); log.ok = false; return log }
        var inDrive = [Int: String]()
        for l in reply.lines {
            let parts = l.split(separator: ":", maxSplits: 1)
            if parts.count == 2, let n = Int(parts[0]) {
                let path = parts[1].trimmingCharacters(in: .whitespaces)
                if path != "-" && !path.isEmpty { inDrive[n] = path }
            }
        }
        let steps = ["set P \(writable ? 0 : 1)"] + (0...3).compactMap { k in inDrive[k].map { "mount \(k) \($0)" } }
        let r = await shell.run(steps, stopWhen: failed)
        log.add(r)
        log.ok = r.failure == nil && !r.replies.contains(where: failed) && r.replies.count == steps.count
        return log
    }
}

/// The app's shell for the Amiga's pages: batches through `PicoConnector` (auto link, busy waits) for one system. A board
/// may run another machine: `machine` is asked first in the same session, and disks, resets and settings then don't go out.
/// Only `acornToo` pass, and changes to the lists on the card unless the Atom runs, which they would restart.
@MainActor
final class ConnectorShell: ShellRunner {
    let connector: PicoConnector
    let systemID: UUID
    let mode: LinkMode
    init(connector: PicoConnector, systemID: UUID, mode: LinkMode = .auto) {
        self.connector = connector
        self.systemID = systemID
        self.mode = mode
    }

    func run(_ commands: [String], stopWhen: ((CommandReply) -> Bool)?) async -> BatchResult {
        if commands.allSatisfy({ pauseMilliseconds($0) != nil || Self.whole($0, Self.acornToo) }) {
            return await connector.run(systemID: systemID, commands: commands, mode: mode, stopWhen: stopWhen).result
        }
        let lists = commands.allSatisfy {
            pauseMilliseconds($0) != nil || Self.whole($0, Self.acornToo) || $0.range(of: Self.listsPattern, options: .regularExpression) != nil
        }
        var why: String?
        var r = await connector.run(systemID: systemID, commands: ["machine"] + commands, mode: mode) { reply in
            if reply.command == "machine" {
                let now = Cores.parse(reply.lines)
                why = lists ? Self.blocked(now)
                    : now.running != "amiga" ? "The \(Cores.name(now.running)) is running, not the Amiga. Play changes the machine." : nil
                return why != nil
            }
            return stopWhen?(reply) == true
        }.result
        r.replies.removeAll { $0.command == "machine" }
        if let why { r.failure = .wrongMachine(why) }
        return r
    }

    func writeBlock() async -> String? {
        let r = await connector.run(systemID: systemID, commands: ["machine"], mode: mode).result
        guard let lines = r.replies.first?.lines else { return r.failure?.description ?? "No answer from the system." }
        return Self.blocked(Cores.parse(lines))
    }

    nonisolated static func blocked(_ now: Cores.Now) -> String? {
        switch Cores.writeBlock(now) {
        case "atom", "acorn": return "The \(Cores.name(now.running)) is running, and saving would restart it: change to another machine first."
        case let w: return w
        }
    }

    /// Commands that are no harm whatever machine runs.
    nonisolated static let acornToo = "(machine|name|version|wifi|update|usb|padmap show|padmap help|lib (acorn )?(version|changes|get|read))( .*)?|fav( acorn)?"
    /// Changes to the lists on the card.
    nonisolated static let listsPattern = "^(lib|fav|padmap (set|clear) [a-z]+/)"

    /// The whole command matches (Kotlin's Regex.matches).
    nonisolated static func whole(_ s: String, _ pattern: String) -> Bool {
        s.range(of: "^(?:\(pattern))$", options: .regularExpression) != nil
    }
}
