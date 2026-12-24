import Foundation

/// The Acorns' keyboards for the Controls page, as USB usage codes at the places each core has the keys (the web launcher's
/// ACORN_KEYS), and what a pad input does that isn't mapped (Android's play/AcornPads.kt).
enum AcornPads {
    private static func hex(_ n: Int) -> String { String(format: "%02x", n) }
    private static func letters(_ s: String) -> [PadMap.Key] {
        s.unicodeScalars.map { PadMap.Key(usage: hex(4 + Int($0.value) - 65), name: String($0)) }
    }
    private static func k(_ usage: String, _ name: String, _ width: Double = 1) -> PadMap.Key {
        PadMap.Key(usage: usage, name: name, width: width)
    }
    private static let digits = Array("1234567890").enumerated().map { k(hex(0x1e + $0.offset), String($0.element)) }

    private static let bbc: [[PadMap.Key]] = {
        let row1: [PadMap.Key] = (0...9).map { k(hex($0 == 0 ? 0x43 : 0x39 + $0), "f\($0)") }
        let row2: [PadMap.Key] = [k("29", "Escape", 2)] + digits + [k("2d", "-"), k("2e", "^"), k("64", "\\"), k("50", "←"), k("4f", "→")]
        let row3: [PadMap.Key] = [k("2b", "Tab", 2)] + letters("QWERTYUIOP") + [k("35", "@"), k("2f", "["), k("31", "_"), k("52", "↑"), k("51", "↓")]
        let row4: [PadMap.Key] = [k("39", "Caps Lock", 2), k("e0", "Ctrl", 2)] + letters("ASDFGHJKL")
            + [k("33", ";"), k("34", ":"), k("30", "]"), k("28", "Return", 2)]
        let row5: [PadMap.Key] = [k("e2", "Shift Lock", 2), k("e1", "Shift", 2)] + letters("ZXCVBNM")
            + [k("36", ","), k("37", "."), k("38", "/"), k("2a", "Delete", 2), k("4d", "Copy", 2)]
        return [row1, row2, row3, row4, row5, [k("2c", "Space", 6)]]
    }()
    private static let electron: [[PadMap.Key]] = {
        let row1: [PadMap.Key] = [k("29", "Escape", 2)] + digits + [k("2d", "-"), k("50", "←"), k("4f", "→")]
        let row2: [PadMap.Key] = letters("QWERTYUIOP") + [k("52", "↑"), k("51", "↓"), k("4d", "Copy", 2)]
        let row3: [PadMap.Key] = [k("39", "Caps Lk/Func", 3), k("e0", "Ctrl", 2)] + letters("ASDFGHJKL")
            + [k("33", ";"), k("34", ":"), k("28", "Return", 2)]
        let row4: [PadMap.Key] = [k("e1", "Shift", 2)] + letters("ZXCVBNM") + [k("36", ","), k("37", "."), k("38", "/"), k("2a", "Delete", 2)]
        return [row1, row2, row3, row4, [k("2c", "Space", 6)]]
    }()
    private static let atom: [[PadMap.Key]] = {
        let row1: [PadMap.Key] = [k("29", "Esc", 2)] + digits + [k("2d", "-"), k("34", ":"), k("2b", "^"), k("4d", "Copy", 2)]
        let row2: [PadMap.Key] = [k("4f", "↔"), k("52", "↕")] + letters("QWERTYUIOP") + [k("2e", "@"), k("31", "\\"), k("2a", "Delete", 2)]
        let row3: [PadMap.Key] = [k("e0", "Ctrl", 2)] + letters("ASDFGHJKL") + [k("33", ";"), k("2f", "["), k("30", "]"), k("28", "Return", 2)]
        let row4: [PadMap.Key] = [k("39", "Lock", 2), k("e1", "Shift", 2)] + letters("ZXCVBNM")
            + [k("36", ","), k("37", "."), k("38", "/"), k("e2", "Rept", 2)]
        return [row1, row2, row3, row4, [k("2c", "Space", 6)]]
    }()

    static func keys(_ machine: String) -> [[PadMap.Key]] {
        switch machine { case "electron": return electron; case "atom": return atom; default: return bbc }
    }

    static let actions: [(id: String, name: String)] =
        [("up", "Joy ↑"), ("down", "Joy ↓"), ("left", "Joy ←"), ("right", "Joy →"), ("fire", "Fire")]
    private static let defaults = ["up": "joystick up", "down": "joystick down", "left": "joystick left", "right": "joystick right",
                                   "lup": "joystick up", "ldown": "joystick down", "lleft": "joystick left", "lright": "joystick right",
                                   "cross": "fire"]

    static func target(_ machine: String, _ v: String) -> String {
        if let a = actions.first(where: { $0.id == v }) { return a.name }
        return "key " + (keys(machine).joined().first { $0.usage == v }?.name ?? "\(v), not on this machine")
    }

    /// What `input` does unmapped: until a stick direction is mapped, the stick does what the D-pad does.
    static func unmapped(_ input: String, _ map: [String: String]) -> String {
        if PadMap.stickInputs.contains(input), !PadMap.stickInputs.contains(where: { map[$0] != nil }) { return "as the D-pad" }
        return defaults[input] ?? "nothing"
    }
}
