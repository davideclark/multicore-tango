import Foundation

/// What a sync of the title list is doing (as Android's sync/SyncCommon.kt). The old phone-data downloader
/// (`Launcher/phone`, PhoneDataSync) is gone since stage 6: the list on the card is the only source.
enum SyncState: Equatable {
    case idle
    case running
    /// A dropped connection: carrying on by itself at `at` (try `attempt` of `of`).
    case retrying(attempt: Int, of: Int, at: Date)
    case done
    /// Stopped part-way after the retries (or a drop with nothing left to try): everything fetched is kept.
    case paused(String)
    /// A real problem: the system cannot be reached at all, no list, a bad file.
    case failed(String)
    case stopped
}

/// Numbers as the sync pages show them.
enum SyncText {
    static func duration(_ t: TimeInterval) -> String {
        let s = Int(t.rounded())
        if s < 60 { return "\(s) s" }
        let m = s / 60
        if m < 60 { return "\(m) min" }
        return "\(m / 60) h \(m % 60) min"
    }

    /// How long the rest takes at the speed so far; nil while it is too early to say.
    static func left(elapsed: TimeInterval, done: Int, rest: Int) -> TimeInterval? {
        elapsed < 5 || done <= 0 || rest < 0 ? nil : elapsed / Double(done) * Double(rest)
    }

    static func count(_ n: Int) -> String { n.formatted(.number) }

    static func mb(_ bytes: Int) -> String {
        bytes < 1_000_000 ? "\(bytes / 1000) KB" : String(format: "%.1f MB", Double(bytes) / 1_000_000)
    }
}

/// A path from the card is used only if it stays inside its folder.
nonisolated func isSafePath(_ path: String) -> Bool {
    !path.isEmpty && !path.hasPrefix("/") && !path.contains("\\")
        && !path.split(separator: "/", omittingEmptySubsequences: false).contains { $0 == ".." || $0 == "." || $0.isEmpty }
}

/// Application Support/Systems/<id>/<folder on the card>/: this phone's copy of a system's files.
nonisolated func systemCacheRoot(systemID: UUID, remoteRoot: String) -> URL {
    let base = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
    return base.appendingPathComponent("Systems/\(systemID.uuidString)/\(remoteRoot)", isDirectory: true)
}
