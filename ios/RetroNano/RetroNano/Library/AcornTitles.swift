import Foundation

/// What the pages need from an Acorn title's record (docs/card-format-acorn.md; Android's library/AcornTitles.kt). The title
/// itself is a `CatalogTitle`, so the lists, searches and pictures are the Amiga's.
enum AcornTitles {
    /// What a list asks of every title, read once: parsing a thousand records at each redraw would be slow.
    struct Info: Decodable, Hashable, Sendable {
        /// Its disk's number.
        var disk: Int?
        var tested: String?
        /// A disk being added, by whichever launcher.
        var adding: Bool?
        var more: Bool?
    }

    static func info(_ recordText: String?) -> Info {
        recordText.flatMap { try? JSONDecoder().decode(Info.self, from: Data($0.utf8)) } ?? Info()
    }

    static func id(_ t: CatalogTitle) -> String { "\(t.section)/\(t.entry ?? 0)" }

    /// The title as the pages show it. Its folder is its title's letter (a disk's letter file is its hundreds, `libLetter`).
    static func forPages(_ t: CatalogTitle) -> CatalogTitle {
        var a = t
        a.acorn = info(t.recordText)
        a.key = "\(t.entry ?? 0)"
        a.folder = TitleListWriter.folderOf(t.title)
        a.added = t.record(has: "added")
        if a.publisher == nil, t.section == "disks" { a.publisher = "Disk \(t.entry ?? 0)" }
        return a
    }

    private static func text(_ r: JSONValue?, _ k: String) -> String? { r?[k]?.string.flatMap { $0.isEmpty ? nil : $0 } }

    static func notes(_ r: JSONValue) -> String? { text(r, "notes") }
    static func tested(_ r: JSONValue) -> String? { text(r, "tested") }
    static func genre(_ r: JSONValue) -> String? { text(r, "genre") }
    static func collections(_ r: JSONValue) -> String? {
        r["collections"]?.array.map { $0.compactMap(\.string).joined(separator: ", ") }.flatMap { $0.isEmpty ? nil : $0 }
    }
    static func instructions(_ r: JSONValue) -> String? { text(r, "instructions") }
    static func ownAbout(_ r: JSONValue) -> String? { text(r, "about") }
    static func wikiText(_ r: JSONValue) -> String? { text(r["wiki"], "text") }
    static func wikiTitle(_ r: JSONValue) -> String? { text(r["wiki"], "title") }
    static func wikiUrl(_ r: JSONValue) -> String? { text(r["wiki"], "url") }
    static func about(_ r: JSONValue) -> String? { ownAbout(r) ?? wikiText(r) }
    static func profile(_ r: JSONValue) -> String { text(r, "profile") ?? "beeb" }
    static func name(_ disk: JSONValue) -> String? { text(disk, "name") }
    static func first(_ disk: JSONValue) -> Int? { disk["first"]?.int }
    static func second(_ disk: JSONValue) -> Int? { disk["second"]?.int }
    /// The number of the disk it is on; nil for the Atom.
    static func disk(_ t: CatalogTitle) -> Int? { t.section == "disks" ? t.entry : t.acorn?.disk }
}

private extension CatalogTitle {
    /// The record has the field, without parsing it all where the text can't have it.
    func record(has key: String) -> Bool {
        recordText?.contains("\"\(key)\":") == true && record?[key] != nil
    }
}
