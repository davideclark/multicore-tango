import Foundation
import Observation
import UIKit

/// `catalog/index.json` (docs/phone-data-format.md).
struct CatalogIndex: Decodable {
    struct Section: Decodable, Identifiable, Hashable {
        var id: String
        var name: String
        var count: Int
        var file: String
    }
    var format: Int
    var system: String?
    var host: String?
    var sections: [Section]
    var kickstarts: [String: String]?
    var profiles: [String]?
    /// Play WHDLoad's machine: the hard-disk Workbench and the launch floppy.
    var whd: WHDMachine?

    struct WHDMachine: Decodable, Hashable {
        var workbench: String
        var profile: String
        var options: [String: Int]?
        var hdd: [String]
        var adf: String
    }
}

/// One title of `catalog/<section>.json`.
struct CatalogTitle: Decodable, Identifiable, Hashable {
    struct Disk: Decodable, Hashable {
        var label: String
        var path: String
    }
    struct WHD: Decodable, Hashable {
        struct Launch: Decodable, Hashable {
            var label: String?
            var slave: String?
            var args: [String]?
            /// The Pico's ready-made `whd "DH1:<dir>" "<slave>" ...` line.
            var command: String?
        }

        /// The start's whd command: the catalogue's, or made here as `tools/whdlaunch.py` `pico_command()` does
        /// (lists built before the command was added carry only dir, slave and args).
        func command(for x: Launch) -> String? {
            if let c = x.command { return c }
            guard let dir, let slave = x.slave else { return nil }
            func q(_ s: String) -> String {
                "\"" + s.replacingOccurrences(of: "\\", with: "\\\\").replacingOccurrences(of: "\"", with: "\\\"") + "\""
            }
            let plain = (x.args ?? []).map { a in
                !a.isEmpty && !a.contains(where: { $0.isWhitespace || $0 == "\"" || $0 == "\\" }) ? a : q(a)
            }
            return (["whd", q("DH1:\(dir)"), q(slave)] + plain).joined(separator: " ")
        }
        var title: String?
        var dir: String?
        var launch: [Launch]?
        /// A newer slave: its update floppy on the card and "slave: old -> new" (phone data `update`).
        var update: Update?

        struct Update: Decodable, Hashable {
            struct Slave: Decodable, Hashable {
                var slave: String?
                var from: String?
                var to: String?
            }
            var adf: String
            /// "Agony.slave: 1.2 -> 1.3" (the list's "slaves", one per slave).
            var text: String?
            var slaves: [Slave]?

            enum CodingKeys: String, CodingKey { case adf, text, slaves }

            init(adf: String, text: String?, slaves: [Slave]? = nil) {
                self.adf = adf; self.text = text; self.slaves = slaves
            }

            init(from decoder: Decoder) throws {
                let c = try decoder.container(keyedBy: CodingKeys.self)
                adf = try c.decode(String.self, forKey: .adf)
                slaves = try c.decodeIfPresent([Slave].self, forKey: .slaves)
                text = try c.decodeIfPresent(String.self, forKey: .text)
                    ?? slaves.map { $0.map { "\($0.slave ?? "?"): \($0.from ?? "?") -> \($0.to ?? "?")" }.joined(separator: "; ") }
            }
        }
    }

    var key: String
    var title: String
    var section: String
    var entry: Int?
    var folder: String?
    var lang: String?
    var aga: Bool?
    var profile: String?
    var kickstart: String?
    var disks: [Disk]?
    var hdd: [String]?
    var options: [String: Int]?
    var unsupported: String?
    var about: String?
    var description: String?
    var year: String?
    var publisher: String?
    var developer: String?
    var added: Bool?
    var system: Bool?
    var whd: WHD?
    var cover: String?
    var shot: String?
    /// The machine chosen for it, shared by every device (the list's "machine"); nil = its own.
    var machine: String?
    /// A note shown on its page (the list's "warn").
    var warn: String?
    var manual: Manual?
    var media: Media?
    /// The phone pictures' bundle on the card (`packs/<section>/<L>.pack`), if its pictures are in one.
    var pack: String?
    /// Where it is in the list and the rev it was read at: a change goes back with them (lib put).
    var libLetter: String?
    var libRev: Int?
    /// The record as the list has it (one line of JSON), to change and put back.
    var recordText: String?
    /// What the Acorn pages ask of every title in a list (AcornTitles); nil on the Amiga.
    var acorn: AcornTitles.Info?

    struct Manual: Decodable, Hashable {
        var url: String?
        var label: String?
    }

    /// Which pictures the list has for it (only what the phone uses; the rest stays in the record).
    struct Media: Decodable, Hashable {
        var cover: String?
        var shot: String?
        /// Its bundle, for the base library's titles.
        var phone: String?
        /// Its own phone-size files, for a title added or given new pictures later.
        var phoneFiles: [String]?
        enum CodingKeys: String, CodingKey { case cover, shot, phone, phoneFiles = "phone_files" }
    }

    var id: String { "\(section)/\(key)" }

    enum CodingKeys: String, CodingKey {
        case key, title, section, entry, folder, lang, aga, profile, kickstart, disks, hdd, options, unsupported, about,
             description, year, publisher, developer, added, system, whd, cover, shot, machine, warn, manual, media
    }

    init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        // a list record may leave out key and section (fromLine fills them in)
        key = try c.decodeIfPresent(String.self, forKey: .key) ?? ""
        title = try c.decode(String.self, forKey: .title)
        section = try c.decodeIfPresent(String.self, forKey: .section) ?? ""
        entry = try c.decodeIfPresent(Int.self, forKey: .entry)
        folder = try c.decodeIfPresent(String.self, forKey: .folder)
        lang = try c.decodeIfPresent(String.self, forKey: .lang)
        aga = try c.decodeIfPresent(Bool.self, forKey: .aga)
        profile = try c.decodeIfPresent(String.self, forKey: .profile)
        kickstart = try c.decodeIfPresent(String.self, forKey: .kickstart)
        disks = try c.decodeIfPresent([Disk].self, forKey: .disks)
        // "hdd" is one path or a list (workbench.json)
        if let one = try? c.decodeIfPresent(String.self, forKey: .hdd) { hdd = [one] }
        else { hdd = try c.decodeIfPresent([String].self, forKey: .hdd) }
        options = try c.decodeIfPresent([String: Int].self, forKey: .options)
        unsupported = try c.decodeIfPresent(String.self, forKey: .unsupported)
        about = try c.decodeIfPresent(String.self, forKey: .about)
        description = try c.decodeIfPresent(String.self, forKey: .description)
        // year may be a number or text
        if let y = try? c.decodeIfPresent(String.self, forKey: .year) { year = y }
        else { year = (try? c.decodeIfPresent(Int.self, forKey: .year)).flatMap { $0.map(String.init) } }
        publisher = try c.decodeIfPresent(String.self, forKey: .publisher)
        developer = try c.decodeIfPresent(String.self, forKey: .developer)
        added = try? c.decodeIfPresent(Bool.self, forKey: .added)      // an Acorn record has the file and day here
        system = try c.decodeIfPresent(Bool.self, forKey: .system)
        whd = try c.decodeIfPresent(WHD.self, forKey: .whd)
        cover = try c.decodeIfPresent(String.self, forKey: .cover)
        shot = try c.decodeIfPresent(String.self, forKey: .shot)
        machine = try c.decodeIfPresent(String.self, forKey: .machine)
        warn = try c.decodeIfPresent(String.self, forKey: .warn)
        manual = try? c.decodeIfPresent(Manual.self, forKey: .manual)
        media = try? c.decodeIfPresent(Media.self, forKey: .media)
    }

    var isWorkbench: Bool { system == true || section == "workbench" }

    /// The machine it plays on: the one chosen for it, else its own, else by chipset (server.py profile_of).
    var machineName: String {
        isWorkbench ? (profile ?? "A500") : (machine ?? profile ?? (aga == true ? "A1200" : "A500"))
    }

    /// What Play needs.
    func playTitle() -> PlayTitle {
        PlayTitle(title: title, section: section, entry: entry, profile: machineName, aga: aga ?? false,
                  options: options ?? [:], disks: (disks ?? []).map(\.path), hdd: hdd ?? [], unsupported: unsupported)
    }

    /// Play WHDLoad for one of the title's starts: the WHDLoad machine and disks, the launch floppy in DF0 after the
    /// Pico's `whd` command has written the start line, and the game's own pad mapping (as the screens).
    /// Update slave: the WHDLoad machine with the update floppy in DF0. At boot it keeps the old slave as .old, copies
    /// the new one into the game's drawer on DH1 and starts the game (tools/whdupdate.py), as the screens do.
    func whdUpdatePlayTitle(machine m: CatalogIndex.WHDMachine) -> PlayTitle? {
        guard let u = whd?.update else { return nil }
        // writable (P 0): the Amiga writes "done" on the floppy when the copy worked (UpdateFloppy)
        return PlayTitle(title: "\(title) (slave update)", section: section, entry: entry, profile: m.profile, aga: true,
                         options: (m.options ?? [:]).merging(["P": 0]) { _, p in p }, disks: [u.adf], hdd: m.hdd,
                         unsupported: nil, prep: [], save: false)
    }

    func whdPlayTitle(_ launch: WHD.Launch, machine m: CatalogIndex.WHDMachine) -> PlayTitle? {
        guard let cmd = whd?.command(for: launch), cmd.hasPrefix("whd ") else { return nil }
        return PlayTitle(title: "\(title) (WHDLoad)", section: section, entry: entry, profile: m.profile, aga: true,
                         options: m.options ?? [:], disks: [m.adf], hdd: m.hdd, unsupported: nil,
                         prep: ["eject 0", cmd])
    }

    var subtitle: String {
        if isWorkbench { return [profile, kickstart.map { "Kickstart \($0)" }].compactMap { $0 }.joined(separator: " · ") }
        return [developer, year].compactMap { $0 }.filter { !$0.isEmpty }.joined(separator: ", ")
    }
}

/// A system's titles, read from this phone's copy of its title list (`Launcher/library/`, kept by LibrarySync).
@MainActor
@Observable
final class Library {
    let systemID: UUID
    /// The Acorn list (docs/card-format-acorn.md) instead of the Amiga's.
    let acorn: Bool
    private(set) var index: CatalogIndex?
    private(set) var sections: [String: [CatalogTitle]] = [:]
    /// The list's system.json: the machines, Play WHDLoad's machine.
    private(set) var system = SystemInfo.none
    private(set) var error: String?
    /// The Acorn list's system.json, and every disk's title by its number (the pages show only those marked "more").
    private(set) var acornSystem: AcornSystem?
    private(set) var acornDisks: [Int: CatalogTitle] = [:]
    /// Disks being added, or whose adding was cut off.
    private(set) var acornAdding: [Int: CatalogTitle] = [:]

    @ObservationIgnored private var images: [String: UIImage] = [:]

    init(systemID: UUID, acorn: Bool = false) {
        self.systemID = systemID
        self.acorn = acorn
    }

    /// This phone's copy of the list.
    var root: URL { systemCacheRoot(systemID: systemID, remoteRoot: acorn ? TitleList.acornRemote : TitleList.remote) }

    var isLoaded: Bool { index != nil }

    /// version.txt's date at the last load (every change writes it last): the list is read again only when it changed.
    @ObservationIgnored private var loadedStamp: Date?
    @ObservationIgnored private var loading = false

    /// Reads the list again if the copy changed since the last load, and the bundles' indexes if a bundle arrived.
    func reloadIfChanged() async {
        let stamp = (try? root.appendingPathComponent("version.txt").resourceValues(forKeys: [.contentModificationDateKey]))?
            .contentModificationDate ?? .distantPast
        if stamp != loadedStamp, !loading {
            loading = true
            await load()
            loadedStamp = stamp
            loading = false
        }
        let ps = packStamp()
        if ps != loadedPackStamp {
            loadPacks(ps)
            loadedPackStamp = ps
        }
    }

    // MARK: - Picture bundles

    /// Where each picture is: its bundle, and its offset and size there.
    @ObservationIgnored private var packed: [String: (url: URL, offset: UInt64, size: Int)] = [:]
    @ObservationIgnored private var loadedPackStamp: [String: Date] = [:]
    /// Changes when pictures arrive, so pictures shown as missing are looked for again (views read it in image()).
    private(set) var picturesGeneration = 0

    private func packFiles() -> [URL] {
        let packs = root.appendingPathComponent("packs")
        guard let e = FileManager.default.enumerator(at: packs, includingPropertiesForKeys: [.contentModificationDateKey]) else { return [] }
        return e.compactMap { $0 as? URL }.filter { $0.pathExtension == "pack" }
    }

    private func packStamp() -> [String: Date] {
        var stamp = [String: Date]()
        for f in packFiles() {
            stamp[f.path] = (try? f.resourceValues(forKeys: [.contentModificationDateKey]))?.contentModificationDate
        }
        return stamp
    }

    private func loadPacks(_ stamp: [String: Date]) {
        var map = [String: (url: URL, offset: UInt64, size: Int)]()
        for path in stamp.keys.sorted() {
            let url = URL(fileURLWithPath: path)
            guard let idx = try? PicturePack.readIndex(url) else { continue }
            for (name, e) in idx.files { map[name] = (url, idx.dataStart + e.offset, e.size) }
        }
        packed = map
        images.removeAll()
        picturesGeneration += 1
    }

    /// Pictures that arrived as their own files (a sync, or this phone's own edit): looked for again.
    func picturesArrived() {
        images.removeAll()
        picturesGeneration += 1
    }

    /// A picture from the copy, if it has been fetched: from its bundle or its own file.
    func image(_ rel: String?) -> UIImage? {
        _ = picturesGeneration   // observed: a view showing no picture is redrawn when pictures arrive
        guard let rel, isSafePath(rel) else { return nil }
        if let i = images[rel] { return i }
        var image: UIImage?
        if let p = packed[rel] {
            if let h = try? FileHandle(forReadingFrom: p.url) {
                defer { try? h.close() }
                if (try? h.seek(toOffset: p.offset)) != nil, let d = try? h.read(upToCount: p.size), d.count == p.size {
                    image = UIImage(data: d)
                }
            }
        } else {
            image = UIImage(contentsOfFile: root.appendingPathComponent(rel).path)
        }
        guard let image else { return nil }
        images[rel] = image
        return image
    }

    /// What `read` made of the copy.
    struct Loaded: Sendable {
        var index: CatalogIndex
        var sections: [String: [CatalogTitle]]
        var system: SystemInfo
        var acornSystem: AcornSystem?
        var disks: [Int: CatalogTitle]
        var adding: [Int: CatalogTitle]
    }

    /// The copy read into titles, off the main thread (a few MB of records).
    nonisolated static func read(_ root: URL, acorn: Bool = false) throws -> Loaded? {
        let vf = root.appendingPathComponent("version.txt")
        guard let vtext = try? String(contentsOf: vf, encoding: .utf8) else { return nil }   // not fetched yet
        let versions = TitleList.Versions.parse(vtext)
        let sysURL = root.appendingPathComponent("system.json")
        let sysText = try? String(contentsOf: sysURL, encoding: .utf8)
        let sys = sysText.flatMap { try? SystemInfo.parse($0) } ?? .none
        var disks = [Int: CatalogTitle]()
        var adding = [Int: CatalogTitle]()
        var secs = [String: [CatalogTitle]]()
        for (key, _) in versions.keys {
            guard let text = try? String(contentsOf: root.appendingPathComponent("\(key).txt"), encoding: .utf8) else { continue }
            let parts = key.split(separator: "/").map(String.init)
            for line in TitleList.parseLetterFile(text) {
                guard let t = try? CatalogTitle.fromLine(section: parts[0], letter: parts[1], line: line) else { continue }
                if acorn {
                    let a = AcornTitles.forPages(t)
                    if parts[0] == "disks" {
                        if a.acorn?.adding == true { adding[line.entry] = a } else { disks[line.entry] = a }
                        if a.acorn?.more != true { continue }
                    }
                    if a.acorn?.adding != true { secs[parts[0], default: []].append(a) }
                    continue
                }
                secs[parts[0], default: []].append(t)
            }
        }
        // the web launcher's order: by folder, then name; the demos (and Workbench) by number within a folder
        for (sid, list) in secs {
            if sid == "demos" || sid == "workbench" {
                secs[sid] = list.sorted { ($0.folder ?? "", $0.entry ?? 0) < ($1.folder ?? "", $1.entry ?? 0) }
            } else {
                secs[sid] = list.sorted { ($0.folder ?? "", $0.title.lowercased()) < ($1.folder ?? "", $1.title.lowercased()) }
            }
        }
        let idx = CatalogIndex(format: 1, system: sys.name, host: sys.host,
                               sections: (acorn ? TitleList.acornSections : TitleList.sections).filter { !(secs[$0.id] ?? []).isEmpty }
                                   .map { CatalogIndex.Section(id: $0.id, name: $0.name, count: secs[$0.id]?.count ?? 0, file: $0.id) },
                               kickstarts: nil, profiles: sys.profiles, whd: sys.whd)
        return Loaded(index: idx, sections: secs, system: sys, acornSystem: acorn ? try sysText.map(AcornSystem.parse) : nil,
                      disks: disks, adding: adding)
    }

    func load() async {
        let root = self.root, acorn = self.acorn
        do {
            let r = try await Task.detached(priority: .userInitiated) { try Library.read(root, acorn: acorn) }.value
            index = r?.index
            sections = r?.sections ?? [:]
            system = r?.system ?? .none
            acornSystem = r?.acornSystem
            acornDisks = r?.disks ?? [:]
            acornAdding = r?.adding ?? [:]
            error = nil
            images.removeAll()
        } catch {
            self.error = "The title list could not be read: \(error.localizedDescription)"
            index = nil
            sections = [:]
        }
    }

    func titles(_ section: String) -> [CatalogTitle] { sections[section] ?? [] }

    /// The title as the list has it now (a page follows changes made on any device); nil if it went.
    func current(_ t: CatalogTitle) -> CatalogTitle? {
        guard let e = t.entry else { return t }
        if t.section == "disks" { return acornDisks[e] }
        return titles(t.section).first { $0.entry == e }
    }

    /// Play WHDLoad's machine (system.json "whd").
    var whdMachine: CatalogIndex.WHDMachine? { system.whd }

    func search(_ q: String) -> [CatalogTitle] {
        let k = TitleSearch.key(q)                   // the shared search rule (tools/search_cases.json)
        guard !k.isEmpty else { return [] }
        let order = index?.sections.map(\.id) ?? []
        return order.flatMap { titles($0) }.filter { TitleSearch.matches($0.title, queryKey: k) }
    }
}

/// A picture bundle (docs/phone-data-format.md, format 2): b"RNPACK1\n", a 4-byte big-endian header length, the
/// header JSON {"files": {"<path>": [offset, size]}}, then the files; offsets count from the end of the header.
enum PicturePack {
    static let magic = Data("RNPACK1\n".utf8)

    struct Index {
        var dataStart: UInt64
        var files: [String: (offset: UInt64, size: Int)]
    }

    enum PackError: Error { case notAPack, badHeader }

    static func readIndex(_ url: URL) throws -> Index {
        let h = try FileHandle(forReadingFrom: url)
        defer { try? h.close() }
        guard let head = try h.read(upToCount: magic.count + 4), head.count == magic.count + 4,
              head.prefix(magic.count) == magic else { throw PackError.notAPack }
        let len = head.suffix(4).reduce(0) { ($0 << 8) | Int($1) }
        guard len > 0, len < 64 << 20, let json = try h.read(upToCount: len), json.count == len else { throw PackError.badHeader }
        struct Head: Decodable { var files: [String: [UInt64]] }
        let parsed = try JSONDecoder().decode(Head.self, from: json)
        var files = [String: (offset: UInt64, size: Int)]()
        for (name, v) in parsed.files where v.count == 2 { files[name] = (v[0], Int(v[1])) }
        return Index(dataStart: UInt64(magic.count + 4 + len), files: files)
    }
}
