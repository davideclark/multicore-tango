import Foundation
import Observation

/// What the Disks parts of the pages show, read from the Pico in one batch, as `web/server.py` `disks_state()`:
/// the floppies in DF0-DF3, how many drives the Amiga has now (`set` D=0-3), whether writing is enabled (`set` P=0), and My disks (`ls Saved`).
@MainActor
@Observable
final class DriveState {
    private(set) var drives: [String] = ["", "", "", ""]
    /// The drives the Amiga has now (D + 1).
    private(set) var count = 2
    private(set) var writable = false
    private(set) var myDisks: [String] = []
    private(set) var moreDisks = false
    private(set) var loaded = false
    private(set) var error: String?
    private(set) var busy = false
    /// The drive the disk buttons act on.
    var selected = 0

    func refresh(on shell: ShellRunner) async {
        busy = true
        defer { busy = false }
        let r = await shell.run(["ls \(Steps.savedDir)", "drives", "set"], stopWhen: nil)
        guard r.failure == nil, r.replies.count == 3 else {
            error = r.failure?.description ?? "No answer from the system."
            return
        }
        var names = [String]()
        moreDisks = false
        for l in r.replies[0].lines {
            if l == "OK" || l.hasPrefix("OK ") { moreDisks = l.contains(" more") }
            else if l.lowercased().hasSuffix(".adf"), l.count > 4, !l.contains("/"), !l.contains(":") {
                names.append(String(l.dropLast(4)))
            }
        }
        myDisks = names.sorted { $0.localizedCaseInsensitiveCompare($1) == .orderedAscending }
        var d = ["", "", "", ""]
        for l in r.replies[1].lines {
            let parts = l.split(separator: ":", maxSplits: 1)
            if parts.count == 2, let n = Int(parts[0]), (0...3).contains(n) {
                let p = parts[1].trimmingCharacters(in: .whitespaces)
                d[n] = p == "-" ? "" : p
            }
        }
        drives = d
        let opts = Steps.parseOptions(r.replies[2].lines)
        count = min(max((opts["D"] ?? 1) + 1, 1), 4)
        writable = opts["P"] == 0
        loaded = true
        error = nil
    }

    /// "empty", "my disk "Saves"", or the card path.
    func describe(_ drive: Int) -> String {
        let p = drives[drive]
        if p.isEmpty { return "empty" }
        let prefix = Steps.savedDir + "/"
        if p.hasPrefix(prefix), p.lowercased().hasSuffix(".adf") {
            return "my disk \"\(p.dropFirst(prefix.count).dropLast(4))\""
        }
        return p
    }
}
