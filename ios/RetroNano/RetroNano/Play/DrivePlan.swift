import Foundation

/// One drive of a title's plan: one of its disks (index into its disks), empty, or one of My disks (by name).
enum Slot: Hashable, Sendable {
    case disk(Int)
    case empty
    case mine(String)
}

/// Floppy drives per title and the disk plan (2026-12-14), as `web/server.py` `drives_why()` / `plan_of()`, the
/// screens and Android's `play/DrivePlan.kt`: the title's own count ("drives" 1-4 in its record) > its machine's D
/// (0-3 in system.json) > automatic, one drive per disk up to 4 (a hard-disk or system title 2). The plan ("plan": per
/// drive a disk index, -1 empty, or a My disks name) says which disk Play puts in each drive; without one, Disk 1 in
/// DF0, Disk 2 in DF1...
enum DrivePlan {
    /// A My disks name as the Pico makes them (1-30 characters, no path).
    static func myDiskName(_ n: String) -> Bool {
        (1...30).contains(n.count) && !n.contains(where: { "/\\:\"".contains($0) })
    }

    /// The title's own drive count, or nil.
    static func own(_ t: CatalogTitle) -> Int? {
        guard let v = t.record?["drives"], case .number = v, let n = v.int, (1...4).contains(n) else { return nil }
        return n
    }

    /// The drives it plays with. `useOwn` false: what it would be without its own choice (its default).
    static func count(_ t: CatalogTitle, _ machines: [String: [String: Int]], useOwn: Bool = true) -> Int {
        if useOwn, let n = own(t) { return n }
        if let d = machines[t.machineName]?["D"], (0...3).contains(d) { return d + 1 }
        if !(t.hdd ?? []).isEmpty || t.system == true { return 2 }
        return min(max(t.disks?.count ?? 0, 1), 4)
    }

    /// Whether the record has a plan of its own.
    static func hasOwnPlan(_ t: CatalogTitle) -> Bool { t.record?["plan"]?.array != nil }

    private static func slot(_ e: JSONValue?, disks: Int) -> Slot? {
        switch e {
        case .string(let s)?: return myDiskName(s) ? .mine(s) : nil
        case .number?:
            guard let k = e?.int else { return nil }
            if k == -1 { return .empty }
            return (0..<disks).contains(k) ? .disk(k) : nil
        default: return nil
        }
    }

    /// One slot per drive: the saved plan where it is good, else disk k in DF(k) when not used already.
    static func plan(_ t: CatalogTitle, _ machines: [String: [String: Int]], useOwn: Bool = true, n: Int? = nil) -> [Slot] {
        let n = n ?? count(t, machines)
        let disks = t.disks?.count ?? 0
        let saved = useOwn ? t.record?["plan"]?.array : nil
        var p: [Slot?] = (0..<n).map { d in slot(saved.flatMap { d < $0.count ? $0[d] : nil }, disks: disks) }
        for d in 0..<n where p[d] == nil {
            p[d] = d < disks && !p.contains(.disk(d)) ? .disk(d) : .empty
        }
        return p.map { $0! }
    }

    /// `plan` with `slot` in drive `drive`: a disk taken from another drive swaps with what was there.
    static func choose(_ plan: [Slot], drive: Int, _ slot: Slot) -> [Slot] {
        var p = plan
        guard p.indices.contains(drive), p[drive] != slot else { return p }
        if slot != .empty, let o = p.firstIndex(of: slot) { p[o] = p[drive] }
        p[drive] = slot
        return p
    }

    static func json(_ plan: [Slot]) -> JSONValue {
        .array(plan.map {
            switch $0 {
            case .disk(let k): return .number("\(k)")
            case .empty: return .number("-1")
            case .mine(let n): return .string(n)
            }
        })
    }

    /// The record with its own drive count (`n` nil, or its default: taken out, so its default applies).
    static func withDrives(_ rec: JSONValue, _ t: CatalogTitle, _ machines: [String: [String: Int]], _ n: Int?) -> JSONValue {
        if let n, n != count(t, machines, useOwn: false) { return rec.setting("drives", .number("\(n)")) }
        return rec.setting("drives", nil)
    }

    /// The record with `plan` (nil, or exactly the default: taken out).
    static func withPlan(_ rec: JSONValue, _ t: CatalogTitle, _ machines: [String: [String: Int]], _ plan: [Slot]?) -> JSONValue {
        let n = count(t, machines)
        guard let plan, !(plan.count == n && plan == self.plan(t, machines, useOwn: false)) else {
            return rec.setting("plan", nil)
        }
        return rec.setting("plan", json(plan))
    }

    /// The card path Play mounts for a slot; nil: the drive is left empty.
    static func path(_ t: CatalogTitle, _ s: Slot) -> String? {
        switch s {
        case .disk(let k): return t.disks.flatMap { k < $0.count ? $0[k].path : nil }
        case .empty: return nil
        case .mine(let n): return "\(Steps.savedDir)/\(n).adf"
        }
    }

    /// What Play needs for `t` with its drives and plan (Play and Boot; Play WHDLoad keeps its own 2 drives).
    static func playTitle(_ t: CatalogTitle, _ machines: [String: [String: Int]]) -> PlayTitle {
        let p = plan(t, machines)
        var pt = t.playTitle()
        pt.mounts = p.map { path(t, $0) }
        pt.writable = p.contains { if case .mine = $0 { return true } else { return false } }
        return pt
    }

    /// "1" or "A" reads "Disk 1" / "Disk A"; a named disk (Workbench's Fonts) keeps its name.
    static func diskName(_ label: String) -> String {
        let l = label.trimmingCharacters(in: .whitespaces)
        return l.count <= 2 ? "Disk \(l)" : l
    }
}
