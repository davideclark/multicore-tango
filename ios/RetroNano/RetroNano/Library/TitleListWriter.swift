import Foundation

/// Changes to the title list go through the Pico, as every client's do (docs/master-title-list-design-2026-12-07.md,
/// Android's library/TitleListWriter.kt): the record is uploaded to `incoming/` (FTP, or `lib write` pieces over the
/// shell when there is no WiFi), then `lib put <section>/<entry> <letter> <rev> <file>`. The Pico refuses it if the
/// title changed since it was read (`ERROR: CHANGED`): nothing is overwritten, the page shows the other device's
/// change.
@MainActor
final class TitleListWriter {
    /// Another device changed the title first.
    struct Changed: Error, CustomStringConvertible { var description = "it was changed on another device" }
    /// Anything else, in words for the user.
    struct Problem: Error, CustomStringConvertible { var description: String }

    /// What Edit changes (as the web launcher's Edit): the name, the text details and AGA.
    struct Details: Equatable {
        var title: String
        var developer: String
        var publisher: String
        var year: String
        var description: String
        var aga: Bool
        /// Its own disks' names, in order (blank: its number, "Disk N"); nil: left as they are.
        var diskNames: [String]? = nil
    }

    private let shell: ShellRunner
    private let host: String?
    private let sync: LibrarySync
    /// "lib acorn" for the Acorn list; its folder is `LibrarySync.folder`.
    private let lib: String
    private var folder: String { sync.folder }

    init(shell: ShellRunner, host: String?, sync: LibrarySync, lib: String = "lib") {
        self.lib = lib
        self.shell = shell
        self.host = host
        self.sync = sync
    }

    /// A `lib write` piece: its base64 fits the Pico's 256-character command line (as the screens).
    nonisolated static let piece = 150
    /// Where each section's own disks are on the card (web/addtitle.py PICO_DIRS).
    nonisolated static let diskDirs = ["games": "Games", "demos": "Demos", "utils": "Utils"]
    nonisolated static let adfSize = 901_120
    /// The machines with Kickstart 1.3 and the one a Kickstart 2.0+ boot disk gets instead (librecord.py).
    nonisolated static let ks13Profiles: Set<String> = ["A500", "A500 1MB"]
    nonisolated static let ffsProfile = "A500+"

    /// The letter folder of a title (web/addtitle.py folder_of).
    nonisolated static func folderOf(_ title: String) -> String {
        let c = title.prefix(1).uppercased()
        guard let u = c.unicodeScalars.first, c.count == 1, ("A"..."Z").contains(u) else { return "0" }
        return c
    }

    /// Its disks' file names: "Title.adf", or "Title_Disk1.adf"...
    nonisolated static func diskNames(_ title: String, _ n: Int) -> [String] {
        n == 1 ? ["\(title).adf"] : (1...max(1, n)).map { "\(title)_Disk\($0).adf" }
    }

    /// A boot disk Kickstart 1.3 cannot boot ("DOS" + 1-7: FFS and its kin) on the default machine: `ffsProfile`;
    /// else nil (the default stays).
    nonisolated static func machineFor(aga: Bool, disk1: Data) -> String? {
        let def = aga ? "A1200" : "A500"
        let b = [UInt8](disk1.prefix(4))
        let ks2 = b.count == 4 && b[0] == UInt8(ascii: "D") && b[1] == UInt8(ascii: "O") && b[2] == UInt8(ascii: "S")
            && (1...7).contains(b[3])
        return ks13Profiles.contains(def) && ks2 ? ffsProfile : nil
    }

    /// The ADFs in a chosen file: an .adf, an .adz (gzipped), or a .zip of them (in name order).
    nonisolated static func disksIn(name: String, data: Data) throws -> [(String, Data)] {
        let lower = name.lowercased()
        func one(_ n: String, _ b: Data) throws -> Data {
            let adf = n.lowercased().hasSuffix(".adz") ? try Archive.gunzip(b) : b
            guard adf.count == adfSize else { throw Problem(description: "\(n) is \(adf.count) bytes, not an 880K ADF (\(adfSize))") }
            return adf
        }
        if lower.hasSuffix(".zip") {
            var out = [(String, Data)]()
            for (path, b) in try Archive.unzip(data) {
                let n = String(path.split(separator: "/").last ?? "")
                if n.lowercased().hasSuffix(".adf") || n.lowercased().hasSuffix(".adz") { out.append((n, try one(n, b))) }
            }
            guard !out.isEmpty else { throw Problem(description: "\(name) has no .adf or .adz in it") }
            return out.sorted { $0.0.lowercased() < $1.0.lowercased() }
        }
        if lower.hasSuffix(".adf") || lower.hasSuffix(".adz") { return [(name, try one(name, data))] }
        throw Problem(description: "\(name): choose .adf, .adz or .zip files (LHA archives and program files: use the web launcher)")
    }

    /// The title's own disks on the card (not a shared Workbench it boots with).
    nonisolated static func ownDisks(_ t: CatalogTitle) -> [String] {
        guard let top = diskDirs[t.section] else { return [] }
        return (t.disks ?? []).map(\.path).filter { $0.hasPrefix("\(top)/") }
    }

    /// The OK/ERROR line of a reply (console messages around it are ignored).
    nonisolated static func answer(_ lines: [String]) -> String? {
        lines.last { let l = $0.trimmingCharacters(in: .whitespaces); return l.hasPrefix("OK") || l.hasPrefix("ERROR") }?
            .trimmingCharacters(in: .whitespaces)
    }

    /// A record with the machine chosen (`profile` nil: its own again).
    nonisolated static func withMachine(_ rec: JSONValue, _ profile: String?) -> JSONValue {
        rec.setting("machine", profile.map { .string($0) })
    }

    /// A disk's name fits the small screen's buttons.
    nonisolated static let diskLabelMax = 12

    /// The cleaned details, or why they can't be saved (web/addtitle.py's rules).
    nonisolated static func check(_ d: Details) -> (Details?, String?) {
        func one(_ s: String) -> String { s.split(whereSeparator: \.isWhitespace).joined(separator: " ") }
        let title = one(d.title)
        if !(1...60).contains(title.count) || title.contains(where: { "\\/:*?\"<>|;".contains($0) }) {
            return (nil, "A title is 1-60 characters, without \\ / : * ? \" < > | ;")
        }
        let year = one(d.year)
        if !year.isEmpty, !(year.count == 4 && year.allSatisfy(\.isASCII) && year.allSatisfy(\.isNumber)) {
            return (nil, "The year is four digits (or empty).")
        }
        let names = d.diskNames?.map(one)
        if let bad = names?.first(where: { $0.count > diskLabelMax || $0.contains(where: { "\\/:*?\"<>|;".contains($0) }) }) {
            return (nil, "A disk name is up to \(diskLabelMax) characters, without \\ / : * ? \" < > | ; (\(bad))")
        }
        var out = d
        out.diskNames = names
        out.title = title
        out.developer = one(d.developer)
        out.publisher = one(d.publisher)
        out.year = year
        out.description = d.description.trimmingCharacters(in: .whitespacesAndNewlines)
        return (out, nil)
    }

    /// The record with `d` (already checked): an empty field is taken out; the folder, key, disks and the rest stay.
    nonisolated static func withDetails(_ rec: JSONValue, _ d: Details) -> JSONValue {
        var r = rec
        // a renamed title keeps its key (the web launcher knows a title by it)
        if r["key"] == nil { r = r.setting("key", .string("\(rec["folder"]?.string ?? "")/\(rec["title"]?.string ?? "")")) }
        r = r.setting("title", .string(d.title))
        r = r.setting("aga", .bool(d.aga))
        for (k, v) in [("description", d.description), ("developer", d.developer), ("publisher", d.publisher), ("year", d.year)] {
            r = r.setting(k, v.isEmpty ? nil : .string(v))
        }
        // disk names (web/addtitle.py, 2026-12-14): its own disks in order (a Workbench it boots first, "WB", is not
        // one); blank is its number
        if let names = d.diskNames, let disks = r["disks"]?.array {
            var n = 0
            r = r.setting("disks", .array(disks.map { e in
                guard e.members != nil, e["label"]?.string != "WB" else { return e }
                n += 1
                let name = n - 1 < names.count && !names[n - 1].isEmpty ? names[n - 1] : "\(n)"
                return e.setting("label", .string(name))
            }))
        }
        return r
    }

    /// A finished slave update recorded: "whd.update" becomes "whd.updated" (slave, from, to), as the screens and the
    /// web launcher do, so no device offers it again. Nil if nothing is waiting.
    nonisolated static func withSlaveUpdated(_ rec: JSONValue) -> JSONValue? {
        guard let w = rec["whd"], w.members != nil, let u = w["update"], u.members != nil else { return nil }
        let done: [JSONValue] = (u["slaves"]?.array ?? []).compactMap { s in
            guard let o = s.members else { return nil }
            return .object(o.filter { ["slave", "from", "to"].contains($0.0) })
        }
        return rec.setting("whd", w.setting("update", nil).setting("updated", .array(done)))
    }

    // MARK: - Changes

    /// The card may be written now; the Pico answers before anything goes out (an upload would restart the Atom).
    private func mayWrite() async throws {
        if let why = await shell.writeBlock() { throw Problem(description: why) }
    }

    /// Puts `rec` (the title's whole record) at the rev `t` was read at. Returns the list's new version.
    @discardableResult
    func put(_ t: CatalogTitle, _ rec: JSONValue) async throws -> Int {
        try await mayWrite()
        guard let entry = t.entry else { throw Problem(description: "this title has no number in the list") }
        let name = String(UUID().uuidString.replacingOccurrences(of: "-", with: "").lowercased().prefix(12)) + ".json"
        let line = rec.compact
        try await upload(name, Data(line.utf8))
        let cmd = "\(lib) put \(t.section)/\(entry) \(t.libLetter ?? "-") \(t.libRev ?? 0) \(name)"
        let a = try await ask(cmd)
        if a.hasPrefix("ERROR: CHANGED") || a.hasPrefix("ERROR: EXISTS") {
            if let host { sync.syncSoon(host: host) }
            throw Changed()
        }
        guard a.hasPrefix("OK "), let v = Int(a.dropFirst(3).trimmingCharacters(in: .whitespaces)) else { throw Problem(description: a) }
        let newLetter = TitleList.letter(rec["folder"]?.string)
        var changes: [String: (Int, String?)] = ["\(t.section)/\(newLetter)": (entry, "\(entry)\t\(v)\t\(line)")]
        if let old = t.libLetter, old != "-", old != newLetter { changes["\(t.section)/\(old)"] = (entry, nil) }
        let applied = await sync.lock.with { sync.applyOwn(changes, version: v) }
        if !applied, let host { sync.syncSoon(host: host) }
        return v
    }

    /// New pictures for `t` (`files` from `Pictures.files`) and its record with them: the files into its media folder
    /// on the card by FTP first (too big for the shell), then the record at the rev read; the phone's own sizes are
    /// kept in this phone's copy at once. A refused record leaves the new files unused on the card until a later save.
    @discardableResult
    func putPictures(_ t: CatalogTitle, _ rec: JSONValue, _ files: [(String, Data)],
                     say: (String) -> Void = { _ in }) async throws -> Int {
        try await KeepAwake.during { try await putPicturesAwake(t, rec, files, say: say) }
    }

    private func putPicturesAwake(_ t: CatalogTitle, _ rec: JSONValue, _ files: [(String, Data)],
                                  say: (String) -> Void) async throws -> Int {
        try await mayWrite()
        guard let entry = t.entry else { throw Problem(description: "this title has no number in the list") }
        guard let host else { throw Problem(description: "pictures go over WiFi: this system has no WiFi address") }
        let dir = TitleList.mediaDir(t.section, entry)
        let ftp = FTPClient(host: host)
        do {
            try await ftp.connect()
            if t.libLetter != nil {     // a new title: nothing to revert to
                say("Keeping the old pictures on this phone...")
                try await keepForRevert(ftp, t, rec, dir, files.map(\.0))
            }
            try await ftp.mkdirs("/\(folder)/\(dir)")
            for (i, (name, data)) in files.enumerated() {
                say("Sending the pictures to the card: \(i + 1) of \(files.count)...")
                try await ftp.store("/\(folder)/\(dir)/\(name)", data)
                guard try await ftp.size("/\(folder)/\(dir)/\(name)") == data.count else {
                    throw Problem(description: "\(name) did not arrive whole on the card")
                }
            }
            ftp.close()
        } catch {
            ftp.close()
            throw error
        }
        say("Putting it in the title list...")
        let v = try await put(t, Pictures.withFiles(rec, dir: dir, files: files))
        let local = sync.root.appendingPathComponent(dir)
        try? FileManager.default.createDirectory(at: local, withIntermediateDirectories: true)
        for (name, data) in files where name.hasSuffix("-phone.jpg") {
            try? data.write(to: local.appendingPathComponent(name), options: .atomic)
        }
        sync.picturesChanged()
        return v
    }

    /// Where this phone keeps a title's pictures as they were before it first changed them (outside the list's copy,
    /// which "clear" deletes): `files/` the card's files it replaced, `absent.txt` the names that were not there,
    /// `media.json` the record's media then. Kept until Revert puts them back; a second change keeps the first's.
    private func undoDir(_ t: CatalogTitle) -> URL {
        sync.root.deletingLastPathComponent().deletingLastPathComponent()
            .appendingPathComponent("picture-undo/\(t.section)/\(t.entry ?? 0)", isDirectory: true)
    }

    func canRevert(_ t: CatalogTitle) -> Bool {
        t.entry != nil && FileManager.default.fileExists(atPath: undoDir(t).appendingPathComponent("media.json").path)
    }

    private func keepForRevert(_ ftp: FTPClient, _ t: CatalogTitle, _ rec: JSONValue, _ dir: String, _ names: [String]) async throws {
        let fm = FileManager.default
        let undo = undoDir(t)
        if fm.fileExists(atPath: undo.appendingPathComponent("media.json").path) { return }
        let tmp = undo.deletingLastPathComponent().appendingPathComponent(undo.lastPathComponent + ".tmp", isDirectory: true)
        try? fm.removeItem(at: tmp)
        try fm.createDirectory(at: tmp.appendingPathComponent("files"), withIntermediateDirectories: true)
        var absent = [String]()
        for name in names {
            guard let size = try await ftp.size("/\(folder)/\(dir)/\(name)") else { absent.append(name); continue }
            let data = try await ftp.retrieveData("/\(folder)/\(dir)/\(name)")
            guard data.count == size else { throw Problem(description: "could not keep the old \(name) (nothing was changed)") }
            try data.write(to: tmp.appendingPathComponent("files/\(name)"))
        }
        try Data(absent.joined(separator: "\n").utf8).write(to: tmp.appendingPathComponent("absent.txt"))
        try Data((rec["media"] ?? .null).compact.utf8).write(to: tmp.appendingPathComponent("media.json"))
        try? fm.removeItem(at: undo)
        do {
            try fm.moveItem(at: tmp, to: undo)
        } catch {
            throw Problem(description: "could not keep the old pictures (nothing was changed)")
        }
    }

    /// The pictures as they were before this phone first changed them, put back: the kept files onto the card, the
    /// ones that were not there deleted, the record's media as it was (with a new stamp, so every copy fetches them
    /// again); `rec` is the record as it is now (its text details stay). Refused like any save if another device
    /// changed the title meanwhile; the kept pictures stay until a revert goes through.
    @discardableResult
    func revertPictures(_ t: CatalogTitle, _ rec: JSONValue) async throws -> Int {
        try await mayWrite()
        guard let entry = t.entry else { throw Problem(description: "this title has no number in the list") }
        guard let host else { throw Problem(description: "pictures go over WiFi: this system has no WiFi address") }
        let fm = FileManager.default
        let undo = undoDir(t)
        let dir = TitleList.mediaDir(t.section, entry)
        let names = ((try? fm.contentsOfDirectory(atPath: undo.appendingPathComponent("files").path)) ?? []).sorted()
        let files: [(String, Data)] = try names.map { ($0, try Data(contentsOf: undo.appendingPathComponent("files/\($0)"))) }
        let absent = ((try? String(contentsOf: undo.appendingPathComponent("absent.txt"), encoding: .utf8)) ?? "")
            .split(whereSeparator: \.isNewline).map(String.init).filter { !$0.isEmpty }
        let oldMedia = try JSONValue.parse(String(contentsOf: undo.appendingPathComponent("media.json"), encoding: .utf8))
        let ftp = FTPClient(host: host)
        do {
            try await ftp.connect()
            try await ftp.mkdirs("/\(folder)/\(dir)")
            for (name, data) in files {
                try await ftp.store("/\(folder)/\(dir)/\(name)", data)
                guard try await ftp.size("/\(folder)/\(dir)/\(name)") == data.count else {
                    throw Problem(description: "\(name) did not arrive whole on the card")
                }
            }
            for name in absent { try await ftp.delete("/\(folder)/\(dir)/\(name)") }
            ftp.close()
        } catch {
            ftp.close()
            throw error
        }
        let media: JSONValue? = oldMedia.members == nil ? nil
            : oldMedia.setting("stamp", .string(Pictures.stamp(files + [("revert", Data(absent.joined(separator: ", ").utf8))])))
        let v = try await put(t, rec.setting("media", media))
        let local = sync.root.appendingPathComponent(dir)
        for (name, data) in files where name.hasSuffix("-phone.jpg") {
            try? fm.createDirectory(at: local, withIntermediateDirectories: true)
            try? data.write(to: local.appendingPathComponent(name), options: .atomic)
        }
        try? fm.removeItem(at: undo)
        sync.picturesChanged()
        return v
    }

    /// Remove `t` (as the web launcher's Remove): refused, with nothing changed, when one of its disks is in a drive
    /// or another device changed it since it was read; else out of the list (the Pico also deletes its pictures, pad
    /// mapping and favourite), then its own disks deleted from the card. Returns what happened to the disks.
    func remove(_ t: CatalogTitle) async throws -> String {
        try await mayWrite()
        guard let entry = t.entry else { throw Problem(description: "this title has no number in the list") }
        guard let letter = t.libLetter else { throw Problem(description: "this title is not in the list") }
        guard let host else { throw Problem(description: "its disks are deleted over WiFi: this system has no WiFi address") }
        let disks = Self.ownDisks(t)
        if !disks.isEmpty {
            let r = await shell.run(["drives"], stopWhen: nil)
            guard let reply = r.replies.first else { throw Problem(description: r.failure?.description ?? "no answer from the system") }
            let want = Set(disks.map { $0.lowercased() })
            let busy = Self.parseDrives(reply.lines).filter { want.contains($0.value.trimmingCharacters(in: CharacterSet(charactersIn: "/")).lowercased()) }
            if !busy.isEmpty {
                let what = busy.sorted { $0.key < $1.key }.map { n, p in
                    "\(p.split(separator: "/").last ?? "") is in \(n < 4 ? "DF\(n)" : "DH\(n - 4)")"
                }.joined(separator: ", ")
                throw Problem(description: "\(what): eject it (or play something else) first. Nothing was changed.")
            }
        }
        let a = try await ask("\(lib) remove \(t.section)/\(entry) \(letter) \(t.libRev ?? 0)")
        if a.hasPrefix("ERROR: CHANGED") {
            sync.syncSoon(host: host)
            throw Changed()
        }
        guard a.hasPrefix("OK "), let v = Int(a.dropFirst(3).trimmingCharacters(in: .whitespaces)) else { throw Problem(description: a) }
        let applied = await sync.lock.with { sync.applyOwn(["\(t.section)/\(letter)": (entry, nil)], version: v) }
        if !applied { sync.syncSoon(host: host) }
        try? FileManager.default.removeItem(at: undoDir(t))
        if disks.isEmpty { return "It had no disks of its own." }
        let ftp = FTPClient(host: host)
        defer { ftp.close() }
        var gone = 0, missing = 0
        do {
            try await ftp.connect()
            for p in disks { if try await ftp.delete("/\(p)") { gone += 1 } else { missing += 1 } }
            return "\(gone) disk(s) deleted from the card" + (missing == 0 ? "." : "; \(missing) were not there.")
        } catch {
            return "Removed from the list, but its disks could not all be deleted (\(error)): \(disks.joined(separator: ", "))"
        }
    }

    /// The Pico's `drives` lines ("0: Games/P/Pang.adf", "1: -") as drive -> path, empty drives left out.
    nonisolated static func parseDrives(_ lines: [String]) -> [Int: String] {
        var m = [Int: String]()
        for l in lines {
            guard let i = l.firstIndex(of: ":"), let n = Int(l[..<i].trimmingCharacters(in: .whitespaces)) else { continue }
            let p = l[l.index(after: i)...].trimmingCharacters(in: .whitespaces)
            if p != "-", !p.isEmpty { m[n] = p }
        }
        return m
    }

    /// Add a new title (as the web launcher's Add): its disks onto the card (read back to check), a number from the
    /// Pico, its pictures in every size (or a drawn floppy icon), then its record. Refused, with nothing changed, when
    /// the section has a title of that name or the card already has a disk of that name. `say` reports each step.
    /// Returns the new title.
    func add(section: String, details d: Details, profile: String?, disks: [Data], pictures: [(String, Data)],
             existing: [CatalogTitle], manual: (url: String, label: String)? = nil,
             say: (String) -> Void) async throws -> CatalogTitle {
        try await KeepAwake.during {
            try await addAwake(section: section, details: d, profile: profile, disks: disks, pictures: pictures,
                               existing: existing, manual: manual, say: say)
        }
    }

    private func addAwake(section: String, details d: Details, profile: String?, disks: [Data], pictures: [(String, Data)],
                          existing: [CatalogTitle], manual: (url: String, label: String)?,
                          say: (String) -> Void) async throws -> CatalogTitle {
        try await mayWrite()
        guard let dirTop = Self.diskDirs[section] else { throw Problem(description: "only games, demos and utilities can be added") }
        guard let host else { throw Problem(description: "disks go over WiFi: this system has no WiFi address") }
        guard !disks.isEmpty else { throw Problem(description: "Choose its disks.") }
        let letter = Self.folderOf(d.title)
        let key = "\(letter)/\(d.title)"
        if let t = existing.first(where: { $0.key.caseInsensitiveCompare(key) == .orderedSame
                                           || $0.title.caseInsensitiveCompare(d.title) == .orderedSame }) {
            throw Problem(description: "\(section.prefix(1).uppercased() + section.dropFirst()) already has \(t.title): use its Edit.")
        }
        let paths = Self.diskNames(d.title, disks.count).map { "\(dirTop)/\(letter)/\($0)" }
        var machine = profile
        if machine == nil, let m = Self.machineFor(aga: d.aga, disk1: disks[0]) {
            machine = m
            say("Disk 1 needs Kickstart 2.0 or later: machine \(m)")
        }
        let ftp = FTPClient(host: host)
        do {
            // a disk of that name already there: refused before anything is written (and that disk is left alone)
            try await ftp.connect()
            for p in paths {
                if try await ftp.size("/\(p)") != nil {
                    throw Problem(description: "the card already has /\(p): nothing was changed")
                }
            }
        } catch {
            ftp.close()
            throw error
        }
        do {
            try await ftp.mkdirs("/\(dirTop)/\(letter)")
            for (i, p) in paths.enumerated() {
                let of = "disk \(i + 1) of \(paths.count)"
                let kb = disks[i].count / 1024
                say("Copying \(of) to the card: 0 of \(kb) KB")
                try await ftp.store("/\(p)", disks[i]) { n in
                    say(n < disks[i].count ? "Copying \(of) to the card: \(n / 1024) of \(kb) KB"
                                           : "Copying \(of): waiting for the card to finish writing...")
                }
                say("Checking \(of) on the card...")
                let t0 = Date()
                guard try await ftp.retrieveData("/\(p)") == disks[i] else { throw Problem(description: "/\(p) did not arrive whole on the card") }
                FTPClient.log("RETR /\(p) (check) in \(FTPClient.secs(Date(), t0))")
            }
            ftp.close()
        } catch {
            FTPClient.log("add: copying the disks failed: \(error)")
            for p in paths { _ = try? await ftp.delete("/\(p)") }     // none left half-added
            ftp.close()
            throw error
        }
        do {
            say("Getting its number in the title list...")
            let n = try await newEntry(section)
            var m: [(String, JSONValue)] = [("title", .string(d.title)), ("entry", .number("\(n)")), ("section", .string(section)),
                                            ("folder", .string(letter)), ("key", .string(key)), ("lang", .string("en")),
                                            ("aga", .bool(d.aga))]
            if let machine { m.append(("profile", .string(machine))) }
            m.append(("disks", .array(paths.enumerated().map { i, p in
                .object([("label", .string("\(i + 1)")), ("path", .string(p))])
            })))
            for (k, v) in [("description", d.description), ("year", d.year), ("publisher", d.publisher), ("developer", d.developer)]
                where !v.isEmpty { m.append((k, .string(v))) }
            // a manual found by the look-up: its PDF's address and label (no page pictures: the 10" shows none)
            if let manual { m.append(("manual", .object([("url", .string(manual.url)), ("label", .string(manual.label))]))) }
            m.append(("added", .bool(true)))
            let rec = JSONValue.object(m)
            let files = pictures.isEmpty ? Pictures.drawnIcons() : pictures
            var t = try CatalogTitle.fromRecord(section, letter, n, 0, rec)
            t.libLetter = nil
            t.libRev = 0
            try await putPictures(t, rec, files, say: say)
            say("Added as \(section)/\(n)")
            return t
        } catch {
            let ftp = FTPClient(host: host)          // its disks off the card again: the title did not go in
            if (try? await ftp.connect()) != nil { for p in paths { _ = try? await ftp.delete("/\(p)") } }
            ftp.close()
            throw error
        }
    }

    /// Replaces the list's system.json (`lib system <file> <rev>`) at the version this phone's copy has; another
    /// device's change in between is refused (`Changed`). Returns the list's new version.
    @discardableResult
    func putSystem(_ sys: JSONValue) async throws -> Int {
        try await mayWrite()
        let name = String(UUID().uuidString.replacingOccurrences(of: "-", with: "").lowercased().prefix(12)) + ".json"
        try await upload(name, Data((sys.compact + "\n").utf8))
        let rev = sync.local().system
        let a = try await ask("\(lib) system \(name) \(rev)")
        if let host { sync.syncSoon(host: host) }
        if a.hasPrefix("ERROR: CHANGED") { throw Changed(description: "the system settings were changed on another device") }
        guard a.hasPrefix("OK "), let v = Int(a.dropFirst(3).trimmingCharacters(in: .whitespaces)) else { throw Problem(description: a) }
        return v
    }

    /// The next free number in `section` (`lib newentry`).
    func newEntry(_ section: String) async throws -> Int {
        let a = try await ask("\(lib) newentry \(section)")
        guard a.hasPrefix("OK "), let n = Int(a.dropFirst(3).trimmingCharacters(in: .whitespaces)) else { throw Problem(description: a) }
        return n
    }

    /// One command; its OK/ERROR line.
    private func ask(_ cmd: String) async throws -> String {
        let r = await shell.run([cmd], stopWhen: nil)
        guard let reply = r.replies.first else { throw Problem(description: r.failure?.description ?? "no answer from the system") }
        guard let a = Self.answer(reply.lines) else {
            throw Problem(description: "no answer to \(cmd.split(separator: " ").prefix(2).joined(separator: " ")): \(reply.lines.joined(separator: " ").prefix(200))")
        }
        return a
    }

    /// The record into `incoming/<name>` on the card: by FTP, else in pieces over the shell.
    private func upload(_ name: String, _ body: Data) async throws {
        if let host {
            let ftp = FTPClient(host: host)
            var ok = false
            do {
                try await ftp.connect()
                try await ftp.mkdirs("/\(folder)/incoming")
                try await ftp.store("/\(folder)/incoming/\(name)", body)
                ok = try await ftp.size("/\(folder)/incoming/\(name)") == body.count
            } catch {
                ok = false
            }
            ftp.close()
            if ok { return }
        }
        let pieces = stride(from: 0, to: body.count, by: Self.piece).map { off in
            "\(lib) write \(name) \(off) " + body.subdata(in: off..<min(body.count, off + Self.piece)).base64EncodedString()
        }
        let r = await shell.run(pieces) { reply in Self.answer(reply.lines)?.hasPrefix("OK") != true }
        if r.replies.count != pieces.count || r.replies.contains(where: { Self.answer($0.lines)?.hasPrefix("OK") != true }) {
            throw Problem(description: "the record did not reach the card: \(r.failure?.description ?? r.replies.last?.lines.joined(separator: " ") ?? "no answer")")
        }
    }
}
