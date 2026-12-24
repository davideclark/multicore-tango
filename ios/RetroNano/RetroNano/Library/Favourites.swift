import Foundation

/// Favourite titles, shared by every client: the Pico's list (`fav`, Pico ble2b50+, src/favs.c), titles named as the
/// pad mappings name them ("games/1583"). A Pico without it (older firmware, e.g. a friend's system not yet updated):
/// this phone's own list per system instead. A change shows at once and is put back only if the Pico refuses it.
/// As Android's library/Favourites.kt.
@MainActor
@Observable
final class Favourites {
    let systemID: UUID
    /// "games/1583" ...
    private(set) var titles: Set<String>
    /// True once the Pico has answered `fav` (or said it has no such command).
    private(set) var loaded = false
    private var local = false
    private let key: String

    init(systemID: UUID) {
        self.systemID = systemID
        key = "favourites.\(systemID.uuidString)"
        titles = Set(UserDefaults.standard.stringArray(forKey: key) ?? [])
    }

    static func ref(_ t: CatalogTitle) -> String? { t.entry.map { "\(t.section)/\($0)" } }
    func isFav(_ t: CatalogTitle) -> Bool { Self.ref(t).map { titles.contains($0) } ?? false }

    /// Reads the Pico's list. Quietly keeps what is known if the Pico cannot be reached.
    func fetch(on shell: ShellRunner) async {
        let r = await shell.run(["fav"], stopWhen: nil)
        guard let lines = r.replies.first?.lines else { return }
        if lines.contains(where: { $0.contains("unknown command") }) {
            local = true
            titles = Set(UserDefaults.standard.stringArray(forKey: key) ?? [])
        } else {
            local = false
            titles = Self.parse(lines)
        }
        loaded = true
    }

    /// "fav games/1583" lines (a reply's first line can lose "fav" as if it were our echo: so also bare).
    nonisolated static func parse(_ lines: [String]) -> Set<String> {
        Set(lines.map { l in
            let s = l.trimmingCharacters(in: .whitespaces)
            return s.hasPrefix("fav ") ? String(s.dropFirst(4)).trimmingCharacters(in: .whitespaces) : s
        }.filter(isTitle))
    }

    nonisolated static func isTitle(_ s: String) -> Bool {
        let parts = s.split(separator: "/", omittingEmptySubsequences: false)
        return parts.count == 2 && !parts[0].isEmpty && !parts[1].isEmpty
            && parts[0].allSatisfy { $0 >= "a" && $0 <= "z" } && parts[1].allSatisfy { $0.isASCII && $0.isNumber }
    }

    /// Marks or unmarks `t`: shown at once; nil when it stuck, else why it was put back.
    func set(_ t: CatalogTitle, on: Bool, shell: ShellRunner) async -> String? {
        guard let ref = Self.ref(t) else { return "this title has no card entry number" }
        let before = titles
        if on { titles.insert(ref) } else { titles.remove(ref) }
        if local { saveLocal(); return nil }
        let r = await shell.run(["fav \(on ? "add" : "remove") \(ref)"], stopWhen: nil)
        let why: String?
        if let reply = r.replies.first {
            if reply.lines.contains(where: { $0.contains("unknown command") }) {
                local = true
                saveLocal()
                return nil
            }
            why = reply.lines.first { $0.hasPrefix("ERROR") }
        } else {
            why = r.failure?.description ?? "No answer from the system."
        }
        if why != nil { titles = before }
        return why
    }

    private func saveLocal() { UserDefaults.standard.set(Array(titles).sorted(), forKey: key) }
}
