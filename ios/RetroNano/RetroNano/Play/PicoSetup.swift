import Foundation

/// The Pico's own WiFi networks and Bluetooth controllers, read from its shell as web/server.py wifi_state() /
/// wifi_scan() / pads_state() do (`wifi status`, `wifi list`, `wifi scan`, `bt list`). Pure: tested without a Pico.
/// Port of Android's play/PicoSetup.kt.
enum PicoSetup {
    struct WifiStatus: Equatable {
        var connected: Bool
        var ssid = ""
        var ip = ""
        var rssi: Int?
        var text = ""
    }

    struct Saved: Equatable, Hashable {
        var ssid: String
        var connected: Bool
        var noPassword: Bool
    }

    struct Found: Equatable, Hashable {
        var ssid: String
        var rssi: Int
        var channel: Int
        var security: String
        var saved: Bool
    }

    struct Pad: Equatable, Identifiable {
        var id: String
        var bluetooth: Bool
        var address: String
        var battery: Int?
        var power: Int
        var connected: Bool
        var name: String
    }

    /// One quoted argument of a Pico shell command (as the screens' wifiparse::quote).
    static func quote(_ s: String) -> String {
        "\"" + s.replacingOccurrences(of: "\\", with: "\\\\").replacingOccurrences(of: "\"", with: "\\\"") + "\""
    }

    private static func match(_ pattern: String, _ s: String) -> [String]? {
        guard let rx = try? NSRegularExpression(pattern: pattern),
              let m = rx.firstMatch(in: s, range: NSRange(s.startIndex..., in: s)) else { return nil }
        return (0..<m.numberOfRanges).map { i in Range(m.range(at: i), in: s).map { String(s[$0]) } ?? "" }
    }

    static func status(_ lines: [String]) -> WifiStatus {
        var st = WifiStatus(connected: false)
        for l in lines {
            if l.hasPrefix("connected:") {
                var rest = String(l.dropFirst(10)).trimmingCharacters(in: .whitespaces)
                var rssi: Int?
                if let rx = try? NSRegularExpression(pattern: #"\s(-?\d+) dBm$"#),
                   let m = rx.firstMatch(in: rest, range: NSRange(rest.startIndex..., in: rest)),
                   let r = Range(m.range, in: rest), let g = Range(m.range(at: 1), in: rest) {
                    rssi = Int(rest[g])
                    rest = String(rest[..<r.lowerBound]).trimmingCharacters(in: .whitespaces)
                }
                let sp = rest.lastIndex(of: " ")
                let ssid = sp.map { String(rest[..<$0]).trimmingCharacters(in: .whitespaces) } ?? ""
                let ip = sp.map { String(rest[rest.index(after: $0)...]) } ?? rest
                st = WifiStatus(connected: true, ssid: ssid.isEmpty ? ip : ssid, ip: ssid.isEmpty ? "" : ip, rssi: rssi, text: l)
            } else if l.hasPrefix("not connected") {
                st.text = l
            }
        }
        return st
    }

    static func saved(_ lines: [String]) -> [Saved] {
        lines.compactMap { l in
            guard let m = match(#"^(\d+)(\*?)\s+(.*)$"#, l) else { return nil }
            var name = m[3].trimmingCharacters(in: .whitespaces)
            let nopw = name.hasSuffix("(no password)")
            if nopw { name = String(name.dropLast(13)).trimmingCharacters(in: .whitespaces) }
            return Saved(ssid: name, connected: !m[2].isEmpty, noPassword: nopw)
        }
    }

    /// `wifi scan`: the SSID in 32 columns, then "<rssi> dBm ch <n> <security> [saved]".
    static func scan(_ lines: [String]) -> [Found] {
        lines.compactMap { l in
            let c = Array(l)
            guard let r = l.range(of: " dBm") else { return nil }
            let i = l.distance(from: l.startIndex, to: r.lowerBound)
            guard c.count > 32, i >= 32 else { return nil }
            guard let m = match(#"ch\s*(\d+)\s*(.*)$"#, String(c[i...])) else { return nil }
            var sec = m[2].trimmingCharacters(in: .whitespaces)
            let saved = sec.hasSuffix("[saved]")
            if saved { sec = String(sec.dropLast(7)).trimmingCharacters(in: .whitespaces) }
            guard let rssi = Int(String(c[32..<i]).trimmingCharacters(in: .whitespaces)), let ch = Int(m[1]) else { return nil }
            let ssid = String(c[0..<32]).trimmingCharacters(in: .whitespaces)
            return ssid.isEmpty ? nil : Found(ssid: ssid, rssi: rssi, channel: ch, security: sec, saved: saved)
        }
    }

    /// `bt list`: "pad <id> bt|usb <address> <battery|-> <power> connected|... <name>", and "scanning" while it looks.
    static func pads(_ lines: [String]) -> (pads: [Pad], scanning: Bool) {
        var pads = [Pad]()
        var scanning = false
        for l in lines {
            if l == "scanning" { scanning = true }
            // up to 8 fields: the name keeps its spaces
            var p = [String]()
            var rest = Substring(l.trimmingCharacters(in: .whitespaces))
            while p.count < 7, let sp = rest.firstIndex(where: \.isWhitespace) {
                p.append(String(rest[..<sp]))
                rest = rest[sp...].drop(while: \.isWhitespace)
            }
            if !rest.isEmpty { p.append(String(rest)) }
            if p.count >= 7, p[0] == "pad" {
                pads.append(Pad(id: p[1], bluetooth: p[2] == "bt", address: p[3], battery: p[4] == "-" ? nil : Int(p[4]),
                                power: Int(p[5]) ?? 0, connected: p[6] == "connected", name: p.count > 7 ? p[7] : ""))
            }
        }
        return (pads, scanning)
    }

    /// A WiFi password the Pico takes (WPA2: 8 to 63 characters).
    static func goodPassword(_ p: String) -> Bool { (8...63).contains(p.count) }
}
