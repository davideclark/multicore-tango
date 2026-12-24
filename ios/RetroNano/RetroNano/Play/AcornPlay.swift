import Foundation

/* Starting an Acorn title by typing on it, as the web launcher does (launcher/acorn/server.py `start`, pico.py) and Android's
 * play/AcornPlay.kt. What to type is in the title's record, and each machine's keys and waiting times are in the list's
 * system.json (docs/card-format-acorn.md): no special cases here. */

/// The Acorn list's system.json.
struct AcornSystem: Sendable {
    struct Key: Sendable { var key: Int; var mod: Int }
    struct Machine: Sendable {
        var id: String
        var bootMs: Int
        var lineMs: Int
        var fullReset: Bool
        var coproOff: Bool
        var grouped: Bool
        var keyPauseMs: Int
        var keys: [Character: Key]
    }
    var machines: [String: Machine]
    var fullResetMs: Int
    var dinMs: Int
    var padPort: [String: String]

    static func parse(_ text: String) throws -> AcornSystem {
        let o = try JSONValue.parse(text)
        func ms(_ v: JSONValue?) -> Int {
            guard case .number(let n)? = v, let s = Double(n) else { return 0 }
            return Int((s * 1000).rounded())
        }
        var machines = [String: Machine]()
        for (id, m) in o["machines"]?.members ?? [] {
            var keys = [Character: Key]()
            for (k, x) in m["keys"]?.members ?? [] {
                guard k.count == 1, let a = x.array, a.count == 2, let key = a[0].int, let mod = a[1].int else { continue }
                keys[k.first!] = Key(key: key, mod: mod)
            }
            machines[id] = Machine(id: id, bootMs: ms(m["boot"]), lineMs: ms(m["line"]), fullReset: m["reset"]?.string == "full",
                                   coproOff: m["copro_off"]?.bool == true, grouped: m["grouped_keys"]?.bool == true,
                                   keyPauseMs: ms(m["key_pause"]), keys: keys)
        }
        var port = [String: String]()
        for (k, v) in o["pad_port"]?.members ?? [] { port[k] = v.string ?? v.int.map(String.init) }
        return AcornSystem(machines: machines, fullResetMs: ms(o["full_reset_wait"]), dinMs: ms(o["din_wait"]),
                           padPort: port.isEmpty ? ["1": "2", "2": "1"] : port)
    }
}

enum AcornPlay {
    private static let shift = 0xE1, ctrl = 0xE0, caps = 0x39, enter = 0x28, brk = 0x45
    /// Between two messages with keys: over WiFi they would come closer together than an Acorn reads its keyboard.
    private static let betweenMs = 40
    private static func hex(_ n: Int) -> String { String(format: "%02x", n) }

    typealias Controls = [String: [String: String]]

    struct Start: Equatable { var lines: [String]; var shift: Bool }

    /// Shows on the Beeb's or Master's screen what it sees (the web launcher's JOYSTICK_TEST): the fire buttons (1, 2, 3 =
    /// both), then joystick 1's left/right (left 255, right 0) and up/down (up 255, down 0), about 128 in the middle.
    static let joystickTest = Start(lines: [
        #"10 CLS:PRINT TAB(0,4)"FIRE  LEFT/RIGHT  UP/DOWN""#,
        #"20 PRINT TAB(0,6);ADVAL(0)AND3;TAB(6,6);ADVAL(1)DIV256;"   ";TAB(18,6);ADVAL(2)DIV256;"   ":GOTO 20"#, "RUN"], shift: false)

    // MARK: - What a record says

    static func machineOf(_ rec: JSONValue) -> String { rec["machine"]?.string ?? rec["profile"]?.string ?? "beeb" }

    /// How `rec` starts on `machine`: the Electron has its own way where it differs.
    static func startOf(_ rec: JSONValue, _ machine: String) throws -> Start {
        let own = machine == "electron" ? rec["start_electron"] : nil
        guard let s = own ?? rec["start"], s.members != nil else {
            throw StepsError.refused("This title's record doesn't say how to start it.")
        }
        return Start(lines: (s["type"]?.array ?? []).compactMap(\.string), shift: s["shift"]?.bool == true)
    }

    /// Only lists the disk: it doesn't start by itself.
    static func onlyLists(_ s: Start) -> Bool { s.lines.last?.hasSuffix(#"OS."CAT""#) == true }

    struct DiskFile: Hashable {
        var name: String
        var size: Int
        var load: Int
        var exec: Int
        var basic: Bool
        var line: String?
        /// Worth offering: BASIC, or starts at an address a program can have.
        var runs: Bool { basic || (0x100..<0x8000).contains(exec) }
    }

    static func files(_ disk: JSONValue) -> [DiskFile] {
        (disk["files"]?.array ?? []).compactMap { e in
            guard let a = e.array, let name = a.first?.string else { return nil }
            func n(_ i: Int) -> Int { i < a.count ? a[i].int ?? 0 : 0 }
            return DiskFile(name: name, size: n(1), load: n(2), exec: n(3), basic: n(4) != 0, line: a.count > 5 ? a[5].string : nil)
        }
    }

    /// The line that starts one file of a disk (records.py `file_line`).
    static func fileLine(_ disk: JSONValue, _ f: DiskFile) -> String {
        if let line = f.line { return line }
        let name = ":\(disk["drive"]?.int ?? 0).\(f.name)"
        let page = f.load & 0xFF == 0 && (0xE00...0x7000).contains(f.load) ? f.load : 0x1900
        return (disk["insert"]?.string ?? "") + ":"
            + (f.basic ? "PA.=&\(String(page, radix: 16, uppercase: true)):CH.\"\(name)\"" : "OS.\"RUN \(name)\"")
    }

    /// player -> input -> key code or joystick action.
    static func controls(_ rec: JSONValue) -> Controls {
        var out = Controls()
        for (p, m) in rec["controls"]?.members ?? [] {
            var map = [String: String]()
            for (i, v) in m.members ?? [] { map[i] = v.string }
            out[p] = map
        }
        return out
    }

    // MARK: - The Pico's commands

    /// The `key` commands that type `text` with Return after it (capitals: the machines start with Caps Lock on).
    static func keyCommands(_ text: String, _ m: AcornSystem.Machine) throws -> [String] {
        var out = [String]()
        for ch in text.uppercased() {
            guard let k = m.keys[ch] else { throw StepsError.refused("There is no key for \"\(ch)\" on the \(Cores.name(m.id)).") }
            if k.mod != 0 { out.append("key \(hex(k.mod)) down") }
            out.append("key \(hex(k.key)) tap")
            if k.mod != 0 { out.append("key \(hex(k.mod)) up") }
        }
        return out + ["key \(hex(enter)) tap"]
    }

    /// Commands that go to the Pico in one message each (joined with "\r"; its input buffer holds 256 bytes). The same key
    /// twice starts a new message: in between the machine sees it come up.
    static func grouped(_ commands: [String], size: Int = 180) -> [String] {
        var out = [[String]]()
        var length = 0
        var last: String?
        for c in commands {
            let key = c.hasSuffix("tap") ? c : nil
            if out.isEmpty || (key != nil && key == last) || length + c.utf8.count + 1 > size {
                out.append([])
                length = 0
            }
            out[out.count - 1].append(c)
            length += c.utf8.count + 1
            if let key { last = key }
        }
        return out.map { $0.joined(separator: "\r") }
    }

    private static func type(_ line: String, _ m: AcornSystem.Machine) throws -> [String] {
        let keys = try keyCommands(line, m)
        let gap = max(m.keyPauseMs, betweenMs)
        return (m.grouped ? grouped(keys) : keys).flatMap { ["pause \(gap)", $0] } + ["key release"]
    }

    /// Lets go of what a real keyboard may hold down (Break doesn't, and an A500's Caps Lock counts as held while lit).
    private static let letGo = [caps, shift, ctrl].map { "key \(hex($0)) tap" } + ["key release"]

    /// To a fresh BASIC prompt. `full`: its ROMs again too, which no kind of Break does. The Atom gets a plain Break, because
    /// with Ctrl it leaves its card interface off. The last command is the wait for the prompt.
    static func reset(_ sys: AcornSystem, _ m: AcornSystem.Machine, full: Bool) -> [String] {
        if full { return letGo + ["reset", "pause \(sys.fullResetMs + m.bootMs)"] }
        return letGo + (m.id == "atom" ? [] : ["key \(hex(ctrl)) down"]) + ["key \(hex(brk)) tap", "key release", "pause \(m.bootMs)"]
    }

    static let breakKey = ["key \(hex(brk)) tap", "key release"]

    static func controlCommands(_ sys: AcornSystem, _ controls: Controls) -> [String] {
        controls.sorted { $0.key < $1.key }.flatMap { p, m in
            m.sorted { $0.key < $1.key }.map { "padmap set \(sys.padPort[p] ?? p) \($0.key) \($0.value)" }
        }
    }

    /// Everything one Play sends, once its machine runs. `fresh`: its core was loaded just now.
    static func commands(_ sys: AcornSystem, _ m: AcornSystem.Machine, _ start: Start, _ controls: Controls,
                         copro: Bool, fresh: Bool) throws -> [String] {
        var c = ["padmap clear"]                         // the last game's controls would press keys into this
        if copro { c.append("set C 0") }                 // the games are for the machine without its co-processor
        c += reset(sys, m, full: m.fullReset && (copro || !fresh))
        for (i, line) in start.lines.enumerated() {
            c += try type(line, m)
            if start.shift || i + 1 < start.lines.count { c.append("pause \(m.lineMs)") }     // nothing is typed after the last one
        }
        if start.shift {
            // not while it still uses the card; Shift stays down for a while: the disk ROM looks at it late in the restart
            let dins = (start.lines.last ?? "").components(separatedBy: "DIN ").count - 1
            c += ["pause \(sys.dinMs * dins)", "key \(hex(shift)) down", "key \(hex(brk)) tap", "pause 2000", "key release"]
        }
        return c + controlCommands(sys, controls)
    }

    /// Every command of a (grouped) message said OK.
    static func ok(_ command: String, _ lines: [String]) -> Bool {
        let said = lines.map { $0.hasPrefix("> ") ? String($0.dropFirst(2)) : $0 }
        return !said.contains { $0.hasPrefix("ERROR") || $0.hasPrefix("usage") }
            && said.filter { $0.hasPrefix("OK") }.count >= groupSize(command)
    }

    /// Sends `commands` to an Acorn: only if `machine` still runs, stopped at the first that fails, and no key left down.
    @MainActor
    static func send(_ board: Board, _ machine: String, _ commands: [String], _ log: inout StepLog) async throws {
        var wrong: String?
        let r = await board.run(["machine"] + commands) { reply in
            if reply.command == "machine" {
                let n = Cores.parse(reply.lines)
                board.learn(n)
                if n.running != machine { wrong = "The \(Cores.name(n.running)) is running now, not the \(Cores.name(machine))." }
                return wrong != nil
            }
            return !ok(reply.command, reply.lines)
        }
        let bad = r.replies.first { $0.command != "machine" && !ok($0.command, $0.lines) }
        let problem = wrong ?? bad.map { "\($0.command.replacingOccurrences(of: "\r", with: ";")): \($0.lines.joined(separator: " "))" }
            ?? r.failure?.description
        if let problem {
            if wrong == nil, r.sentAny { _ = await board.run(["key release"]) }
            throw StepsError.refused(problem)
        }
        log.lines.append("sent \(r.replies.count - 1) messages over \(r.link?.rawValue ?? "?")")
    }

    /// Starts `start` on `machine`; `first`: what must reach the card before it (the Atom is about to restart anyway).
    @MainActor
    static func play(_ board: Board, _ sys: AcornSystem, _ machine: String, _ start: Start, _ controls: Controls, id: String,
                     first: (inout StepLog) async throws -> Void) async -> StepLog {
        await board.act { log in
            guard let m = sys.machines[machine] else {
                throw StepsError.refused("The list's system.json has no machine called \(machine).")
            }
            try await first(&log)
            var said = [String]()
            let fresh = try await board.switchTo(machine) { board.step = $0; said.append($0) }
            log.lines += said
            var copro = false
            if m.coproOff {
                var r = await board.run(["set"])
                if r.replies.isEmpty {              // only a question: safe to ask again
                    try? await Task.sleep(for: board.settle)
                    r = await board.run(["set"])
                }
                guard let reply = r.replies.first else {
                    throw StepsError.refused(r.failure?.description ?? "No answer from the board.")
                }
                copro = Steps.parseOptions(reply.lines)["C"] == 1
            }
            board.step = "Restarting the machine and typing the start commands"
            board.live = nil
            log.lines += start.lines
            if start.shift { log.lines.append("Shift+Break") }
            try await send(board, machine, commands(sys, m, start, controls, copro: copro, fresh: fresh), &log)
            board.live = id
        }
    }
}
