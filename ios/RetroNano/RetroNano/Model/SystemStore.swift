import Foundation
import Observation

/// A system the phone has talked to. iOS shows no Bluetooth addresses, so a system is remembered by CoreBluetooth's
/// per-phone UUID + its name + its hostname; if the UUID changes it is matched on the advertised name.
struct SavedSystem: Codable, Identifiable, Hashable {
    var id = UUID()
    var name: String
    var bleID: UUID?
    /// From `name` ("host: amiga-1"); telnet goes to "<host>.local" when no address is known.
    var host: String?
    /// From `wifi status` ("connected: <ssid> <ip> <rssi> dBm"). Tried before the hostname, as the screens do.
    var ip: String?
    var ssid: String?
    var lastLink: LinkKind?
    var lastSeen: Date?

    /// Where telnet should go: the last reported address, else the mDNS name.
    var telnetHosts: [String] {
        var h = [String]()
        if let ip, !ip.isEmpty { h.append(ip) }
        if let host, !host.isEmpty { h.append(host.hasSuffix(".local") ? host : host + ".local") }
        return h
    }
}

@MainActor
@Observable
final class SystemStore {
    private(set) var systems: [SavedSystem] = []
    private let key = "savedSystems.v1"

    init() {
        if let d = UserDefaults.standard.data(forKey: key),
           let s = try? JSONDecoder().decode([SavedSystem].self, from: d) {
            systems = s
        }
    }

    func system(_ id: UUID) -> SavedSystem? { systems.first { $0.id == id } }

    /// The saved system for a Pico seen over Bluetooth: by its UUID, else by its advertised name.
    func match(bleID: UUID, name: String?) -> SavedSystem? {
        if let s = systems.first(where: { $0.bleID == bleID }) { return s }
        guard let name, !name.isEmpty else { return nil }
        return systems.first { $0.name.caseInsensitiveCompare(name) == .orderedSame }
    }

    /// Finds or creates the saved system for a Pico seen over Bluetooth.
    func remember(bleID: UUID, name: String?) -> SavedSystem {
        if var s = match(bleID: bleID, name: name) {
            if s.bleID != bleID { s.bleID = bleID; save(s) }
            return s
        }
        let s = SavedSystem(name: name ?? "Unnamed system", bleID: bleID)
        save(s)
        return s
    }

    func save(_ s: SavedSystem) {
        if let i = systems.firstIndex(where: { $0.id == s.id }) { systems[i] = s } else { systems.append(s) }
        if let d = try? JSONEncoder().encode(systems) { UserDefaults.standard.set(d, forKey: key) }
    }

    func forget(_ id: UUID) {
        systems.removeAll { $0.id == id }
        if let d = try? JSONEncoder().encode(systems) { UserDefaults.standard.set(d, forKey: key) }
    }

    /// Learns what a batch told us: name and host from `name`, the address from `wifi status`.
    func learn(_ id: UUID, from result: BatchResult) {
        guard var s = system(id) else { return }
        for r in result.replies {
            switch r.command {
            case "name":
                for l in r.lines {
                    if let v = Self.value(l, "name:"), !v.isEmpty, v != "(none)" { s.name = v }
                    if let v = Self.value(l, "host:"), !v.isEmpty { s.host = v }
                }
            case "wifi status", "wifi":
                if let st = Self.parseWifiStatus(r.lines) { s.ip = st.ip; s.ssid = st.ssid }
            default:
                break
            }
        }
        if result.failure == nil || !result.replies.isEmpty {
            s.lastLink = result.link
            s.lastSeen = Date()
        }
        save(s)
    }

    private static func value(_ line: String, _ prefix: String) -> String? {
        guard line.lowercased().hasPrefix(prefix) else { return nil }
        return line.dropFirst(prefix.count).trimmingCharacters(in: .whitespaces)
    }

    /// "connected: <ssid> <ip> <rssi> dBm" (the ssid may contain spaces), as `esp32/src/wifiparse.h` reads it.
    nonisolated static func parseWifiStatus(_ lines: [String]) -> (ssid: String, ip: String)? {
        for raw in lines {
            let l = raw.trimmingCharacters(in: .whitespaces)
            guard l.hasPrefix("connected:") else { continue }
            var rest = l.dropFirst("connected:".count).trimmingCharacters(in: .whitespaces)
            if rest.hasSuffix(" dBm") {
                rest = String(rest.dropLast(4)).trimmingCharacters(in: .whitespaces)
                if let sp = rest.lastIndex(of: " ") { rest = String(rest[..<sp]).trimmingCharacters(in: .whitespaces) }
            }
            guard let sp = rest.lastIndex(of: " ") else { return nil }
            let ip = String(rest[rest.index(after: sp)...])
            let ssid = String(rest[..<sp]).trimmingCharacters(in: .whitespaces)
            return (ssid, ip)
        }
        return nil
    }
}
