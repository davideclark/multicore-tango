import Foundation

/// Has the Amiga finished a slave update? The update floppy's script writes a file "done" onto the floppy itself after
/// the copy worked (tools/whdupdate.py, docs/whdupdate-done-2026-12-03.md). One FTP read of the floppy's root block
/// tells: "done" and "reports" (put on at build: this floppy records it) each have their own hash slot there.
enum UpdateFloppy {
    enum Done: Equatable {
        case done, notDone
        /// An older floppy without the marker, or the card could not be read.
        case unknown
    }

    static let rootBlock = 880
    static let doneFile = "done"
    static let reportsFile = "reports"

    /// The root block's hash slot of a file name (OFS, not international mode), as tools/whdupdate.py amiga_hash().
    static func hashSlot(_ name: String) -> Int {
        var h = name.utf8.count
        for c in name.uppercased().utf8 { h = (h * 13 + Int(c)) & 0x7FF }
        return h % 72
    }

    static func state(rootBlock b: Data) -> Done {
        let b = Data(b)   // index from 0
        guard b.count >= 512 else { return .unknown }
        func long(_ at: Int) -> UInt32 { b[at..<at + 4].reduce(0) { $0 << 8 | UInt32($1) } }
        guard long(0) == 2, long(508) == 1 else { return .unknown }   // T_HEADER, ST_ROOT
        func present(_ name: String) -> Bool { long(24 + 4 * hashSlot(name)) != 0 }
        guard present(reportsFile) else { return .unknown }
        return present(doneFile) ? .done : .notDone
    }

    /// Reads the root block of `adf` (a path on the card) from the Pico by FTP.
    @MainActor static func check(host: String, adf: String) async -> Done {
        let ftp = FTPClient(host: host)
        defer { ftp.close() }
        do {
            try await ftp.connect()
            let b = try await ftp.retrieveRange(adf, offset: rootBlock * 512, count: 512)
            return state(rootBlock: b)
        } catch {
            return .unknown
        }
    }
}
