import Foundation

/// Per-game pad mappings kept by the Pico (docs/pad-key-mapping-design-2026-11-28.md), edited with the shell's
/// `padmap show|set|clear`, as `web/server.py` padmap_state() / padmap_edit() and the web launcher's Controls page.
enum PadMap {
    /// padmap.c names and PS4 labels (Options opens the menu and is not mappable).
    static let inputs: [(id: String, name: String)] = [
        ("up", "Up"), ("down", "Down"), ("left", "Left"), ("right", "Right"),
        ("lup", "Stick up"), ("ldown", "Stick down"), ("lleft", "Stick left"), ("lright", "Stick right"),
        ("cross", "Cross ✕"), ("circle", "Circle ○"), ("square", "Square □"), ("triangle", "Triangle △"),
        ("l1", "L1"), ("r1", "R1"), ("l2", "L2"), ("r2", "R2"),
        ("l3", "L3 (stick)"), ("r3", "R3 (stick)"), ("share", "Share"),
    ]

    /// The left stick apart from the D-pad: only on a Pico whose `padmap help` lists them (ble2b38 and later).
    static let stickInputs: Set<String> = ["lup", "ldown", "lleft", "lright"]
    /// With the stick inputs shown, the D-pad's are named as such (as the web launcher's STICK_LABELS).
    static let stickLabels: [String: String] = ["up": "D-pad up", "down": "D-pad down", "left": "D-pad left",
                                                "right": "D-pad right"]

    /// The inputs to offer: the stick's own only when this Pico has them.
    static func inputs(stick: Bool) -> [(id: String, name: String)] {
        stick ? inputs.map { ($0.id, stickLabels[$0.id] ?? $0.name) } : inputs.filter { !stickInputs.contains($0.id) }
    }

    /// `padmap help` (any unknown subcommand) prints the usage; its `inputs` line lists `lup` on ble2b38 and later.
    static func hasStickInputs(_ helpLines: [String]) -> Bool {
        helpLines.contains { $0.contains("inputs") && $0.split(separator: " ").contains("lup") }
    }

    /// What an unmapped input does.
    static let defaults: [String: String] = [
        "up": "joystick up", "down": "joystick down", "left": "joystick left", "right": "joystick right",
        "lup": "joystick up", "ldown": "joystick down", "lleft": "joystick left", "lright": "joystick right",
        "cross": "fire", "circle": "fire 2", "l1": "mouse left button", "r1": "mouse right button",
    ]

    static let joyActions: [(id: String, name: String)] = [
        ("up", "Joy ↑"), ("down", "Joy ↓"), ("left", "Joy ←"), ("right", "Joy →"), ("fire", "Fire"), ("fire2", "Fire 2"),
    ]

    struct Key: Hashable {
        let usage: String   // USB HID usage, two hex digits (the core maps them to Amiga keys)
        let name: String
        var width: Double = 1
    }

    private static func hex(_ n: Int) -> String { String(format: "%02x", n) }
    private static func letters(_ s: String) -> [Key] {
        s.map { c in Key(usage: hex(0x04 + Int(c.asciiValue! - Character("a").asciiValue!)), name: c.uppercased()) }
    }

    /// The Amiga keyboard as the web launcher lays it out (End = Help, Home/PageUp = keypad ( and ), GUI = Amiga keys).
    static let keyRows: [[Key]] = [
        [Key(usage: "29", name: "Esc", width: 2)] + (0..<10).map { Key(usage: hex(0x3a + $0), name: "F\($0 + 1)") }
            + [Key(usage: "4c", name: "Del", width: 2), Key(usage: "4d", name: "Help", width: 2)],
        [Key(usage: "35", name: "`")] + Array("1234567890").enumerated().map { Key(usage: hex(0x1e + $0.offset), name: String($0.element)) }
            + [Key(usage: "2d", name: "-"), Key(usage: "2e", name: "="), Key(usage: "31", name: "\\"),
               Key(usage: "2a", name: "Backspace", width: 2)],
        [Key(usage: "2b", name: "Tab", width: 2)] + letters("qwertyuiop")
            + [Key(usage: "2f", name: "["), Key(usage: "30", name: "]"), Key(usage: "28", name: "Return", width: 2)],
        [Key(usage: "e0", name: "Ctrl", width: 2), Key(usage: "39", name: "Caps Lock", width: 2)] + letters("asdfghjkl")
            + [Key(usage: "33", name: ";"), Key(usage: "34", name: "'")],
        [Key(usage: "e1", name: "Shift (left)", width: 3)] + letters("zxcvbnm")
            + [Key(usage: "36", name: ","), Key(usage: "37", name: "."), Key(usage: "38", name: "/"),
               Key(usage: "e5", name: "Shift (right)", width: 3)],
        [Key(usage: "e2", name: "Alt (left)", width: 2), Key(usage: "e3", name: "Amiga (left)", width: 3),
         Key(usage: "2c", name: "Space", width: 5), Key(usage: "e7", name: "Amiga (right)", width: 3),
         Key(usage: "e6", name: "Alt (right)", width: 2)],
        [Key(usage: "52", name: "↑"), Key(usage: "51", name: "↓"), Key(usage: "50", name: "←"), Key(usage: "4f", name: "→"),
         Key(usage: "4a", name: "Pad ("), Key(usage: "4b", name: "Pad )"), Key(usage: "54", name: "Pad /"),
         Key(usage: "55", name: "Pad *"), Key(usage: "56", name: "Pad -"), Key(usage: "57", name: "Pad +"),
         Key(usage: "58", name: "Enter", width: 2), Key(usage: "63", name: "Pad .")]
            + (0..<10).map { i in Key(usage: hex(i == 0 ? 0x62 : 0x58 + i), name: "Pad \(i)") },
    ]

    static let keyNames: [String: String] = {
        var d = [String: String]()
        for k in keyRows.joined() { d[k.usage] = k.name }
        return d
    }()

    /// "Joy ↑", "key F10" (as the web launcher's targetName()).
    static func targetName(_ v: String) -> String {
        if let a = joyActions.first(where: { $0.id == v }) { return a.name }
        return "key " + (keyNames[v] ?? v)
    }

    static func isValidTarget(_ v: String) -> Bool {
        joyActions.contains { $0.id == v } || (v.count == 2 && v.allSatisfy { $0.isHexDigit && !$0.isUppercase })
    }

    /// A title's saved mapping, as `padmap show <section>/<entry>` gives it.
    struct State: Equatable {
        var supported = true
        /// port ("1"/"2") -> input -> target
        var map: [String: [String: String]] = ["1": [:], "2": [:]]
        /// This title's mapping is the live one (the game running).
        var live = false
        /// This Pico maps the left stick apart from the D-pad.
        var stick = false
        var error: String?

        var count: Int { map.values.reduce(0) { $0 + $1.count } }
    }

    /// Parses `padmap show`: lines "2.cross=51", "padmap: games/1583 (live)"; older firmware says "unknown command"
    /// (before ble2b35) or answers with the usage (ble2b35): not supported.
    static func parse(_ lines: [String]) -> State {
        var s = State()
        if lines.contains(where: { $0.contains("unknown command") }) || lines.first?.hasPrefix("usage") == true {
            s.supported = false
            return s
        }
        if let e = lines.first(where: { $0.hasPrefix("ERROR") }) {
            s.error = e
            return s
        }
        for l in lines {
            if l.hasPrefix("padmap: ") { s.live = l.hasSuffix("(live)"); continue }
            // "<port>.<input>=<target>"
            guard l.count > 3, let dot = l.firstIndex(of: "."), let eq = l.firstIndex(of: "=") , dot < eq else { continue }
            let port = String(l[..<dot]), input = String(l[l.index(after: dot)..<eq]), target = String(l[l.index(after: eq)...])
            guard port == "1" || port == "2", inputs.contains(where: { $0.id == input }) else { continue }
            s.map[port, default: [:]][input] = target
        }
        return s
    }

    static func titleRef(_ t: CatalogTitle) -> String? { t.entry.map { "\(t.section)/\($0)" } }

    static func show(_ ref: String, on shell: ShellRunner) async -> State {
        let r = await shell.run(["padmap show \(ref)", "padmap help"], stopWhen: nil)
        guard r.failure == nil, let reply = r.replies.first else {
            var s = State()
            s.error = r.failure?.description ?? "No answer from the system."
            return s
        }
        var s = parse(reply.lines)
        if s.supported, r.replies.count > 1 { s.stick = hasStickInputs(r.replies[1].lines) }
        return s
    }

    /// Maps (target) or unmaps (nil) one input; the Pico changes the file, and the live mapping if this is the live game.
    static func set(_ ref: String, port: String, input: String, target: String?, on shell: ShellRunner) async -> String? {
        guard port == "1" || port == "2", inputs.contains(where: { $0.id == input }) else { return "no such port or input" }
        if let target, !isValidTarget(target) { return "no such key or joystick action" }
        let cmd = target.map { "padmap set \(ref) \(port) \(input) \($0)" } ?? "padmap clear \(ref) \(port) \(input)"
        return await runOne(cmd, on: shell)
    }

    static func clearAll(_ ref: String, on shell: ShellRunner) async -> String? {
        await runOne("padmap clear \(ref)", on: shell)
    }

    /// nil when it worked, else the problem.
    private static func runOne(_ cmd: String, on shell: ShellRunner) async -> String? {
        let r = await shell.run([cmd], stopWhen: nil)
        if let f = r.failure { return f.description }
        guard let reply = r.replies.first else { return "No answer from the system." }
        return Steps.failed(reply) ? reply.lines.joined(separator: " ") : nil
    }
}
