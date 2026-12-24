import Foundation

/// The Machines page's rules (web/server.py core_menu / machines_state / machine_edit; Android's play/Machines.kt):
/// the machines are system.json's "machines" (each a map of `set` letters) in "profiles" order; the choices for each
/// setting come from the core itself (the Pico's `menu`, ble2b64 on). A change is a new system.json, put on the card
/// (`lib system`).
enum Machines {
    /// CPU, chipset, Kickstart, chip/slow/fast RAM, turbo, turbo data, video, IDE, drives.
    static let keys = "TCKYXQZUVID".map(String.init)

    struct Option: Equatable, Identifiable {
        var id: String
        var label: String
        var values: [(Int, String)]
        var reset: Bool

        static func == (a: Option, b: Option) -> Bool {
            a.id == b.id && a.label == b.label && a.reset == b.reset
                && a.values.map(\.0) == b.values.map(\.0) && a.values.map(\.1) == b.values.map(\.1)
        }
    }

    struct Refused: Error, CustomStringConvertible { var description: String }

    /// `menu`: "<id>\t<page>\t<label>\t<needs reset>\t<v=label|...>" lines, then "end"; nil if it did not end (old firmware).
    static func parseMenu(_ lines: [String]) -> [String: Option]? {
        var menu = [String: Option]()
        var ended = false
        for l in lines {
            if l == "end" { ended = true; continue }
            let f = l.components(separatedBy: "\t")
            guard f.count == 5, f[0].count == 1 else { continue }
            let vals: [(Int, String)] = f[4].components(separatedBy: "|").compactMap { x in
                guard let eq = x.firstIndex(of: "=") else { return Int(x).map { ($0, "") } }
                return Int(x[..<eq]).map { ($0, String(x[x.index(after: eq)...])) }
            }
            var label = f[2]
            while label.hasSuffix(":") { label.removeLast() }
            menu[f[0]] = Option(id: f[0], label: label, values: vals, reset: f[3] == "1")
        }
        return ended && !menu.isEmpty ? menu : nil
    }

    /// The settings a machine has, in the page's order: Kickstart from the card's own ("kickstarts" in system.json),
    /// IDE and drives with "Automatic" (not set).
    static func options(_ menu: [String: Option], kickstarts: [(String, String)]) -> [Option] {
        keys.compactMap { k in
            guard var m = menu[k] else { return nil }
            switch k {
            case "K": m.values = kickstarts.compactMap { v, n in Int(v).map { ($0, n) } }.sorted { $0.0 < $1.0 }
            case "I": m.values = [(-1, "Automatic")] + m.values
            case "D":
                m.label = "Floppy drives"
                m.values = [(-1, "Auto (one per disk)")] + m.values
            default: break
            }
            return m
        }
    }

    static func kickstarts(_ sys: JSONValue) -> [(String, String)] {
        (sys["kickstarts"]?.members ?? []).compactMap { k, v in v.string.map { (k, $0) } }
    }

    /// Each machine's settings, in their order in the file.
    static func machines(_ sys: JSONValue) -> [(String, [(String, Int)])] {
        (sys["machines"]?.members ?? []).compactMap { n, v in
            v.members.map { m in (n, m.compactMap { k, x in x.int.map { (k, $0) } }) }
        }
    }

    /// The machines in "profiles" order (then any other).
    static func order(_ sys: JSONValue) -> [String] {
        let defs = machines(sys).map(\.0)
        let listed = (sys["profiles"]?.array ?? []).compactMap(\.string).filter { defs.contains($0) }
        return listed + defs.filter { !listed.contains($0) }
    }

    /// system.json after `action` ("set", "add" a copy of `copyOf`, "remove") on machine `name`; `used` how many titles
    /// play on it. `values`: setting -> value, -1 for IDE / drives = not set (automatic).
    static func edit(_ sys: JSONValue, action: String, name name0: String, values: [String: Int], copyOf: String?,
                     menu: [String: Option]?, used: Int) throws -> JSONValue {
        let name = name0.split(whereSeparator: \.isWhitespace).joined(separator: " ")
        var defs = machines(sys)
        var names = order(sys)
        let ks = Set(kickstarts(sys).map(\.0))
        func find(_ n: String?) -> [(String, Int)]? { defs.first { $0.0 == n }?.1 }
        switch action {
        case "remove":
            guard find(name) != nil else { throw Refused(description: "no machine called \(name)") }
            if used > 0 { throw Refused(description: "\(used) title(s) use \(name): give them another machine first") }
            defs.removeAll { $0.0 == name }
            names.removeAll { $0 == name }
        case "add", "set":
            var d: [(String, Int)]
            if action == "add" {
                if !(1...20).contains(name.count) || name.contains(where: { "\"\\/\t".contains($0) }) {
                    throw Refused(description: "a machine name is 1-20 characters")
                }
                if find(name) != nil { throw Refused(description: "there is already a machine called \(name)") }
                guard let c = find(copyOf) else { throw Refused(description: "copy which machine?") }
                d = c
                names.append(name)
            } else {
                guard let c = find(name) else { throw Refused(description: "no machine called \(name)") }
                d = c
            }
            for k in values.keys.sorted() {
                let v = values[k]!
                guard k.count == 1, keys.contains(k) else { throw Refused(description: "\(k): not a machine setting") }
                if (k == "I" || k == "D") && v == -1 { d.removeAll { $0.0 == k }; continue }
                if k == "K", !ks.contains("\(v)") { throw Refused(description: "no Kickstart in slot \(v) on this card") }
                if let menu, k != "K", let o = menu[k], !o.values.contains(where: { $0.0 == v }) {
                    throw Refused(description: "\(o.label): no such value \(v)")
                }
                if let i = d.firstIndex(where: { $0.0 == k }) { d[i].1 = v } else { d.append((k, v)) }
            }
            if let i = defs.firstIndex(where: { $0.0 == name }) { defs[i].1 = d } else { defs.append((name, d)) }
        default:
            throw Refused(description: "no such action")
        }
        let machinesJSON = JSONValue.object(names.compactMap { n in
            find(n).map { (n, JSONValue.object($0.map { ($0.0, .number("\($0.1)")) })) }
        })
        return sys.setting("profiles", .array(names.map { .string($0) })).setting("machines", machinesJSON)
    }
}
