import Foundation
import Observation
import UIKit

/// A lock for work on the main actor that waits across awaits (a sync and this phone's own change never write the
/// copy at once).
@MainActor
final class MainLock {
    private var held = false
    private var waiters: [CheckedContinuation<Void, Never>] = []

    func lock() async {
        if !held { held = true; return }
        await withCheckedContinuation { waiters.append($0) }
    }

    func unlock() {
        if waiters.isEmpty { held = false } else { waiters.removeFirst().resume() }
    }

    func with<T>(_ body: () async throws -> T) async rethrows -> T {
        await lock()
        defer { unlock() }
        return try await body()
    }
}

/// This phone's copy of a system's title list (`Launcher/library/` on the Tang's card), kept by FTP as the web
/// launcher's web/cardlib.py and Android's sync/LibrarySync.kt do (docs/master-title-list-design-2026-12-07.md):
///
/// * `version.txt` first: the same version, nothing to do. Otherwise `system.json` when its line changed, and each
///   letter file whose version changed; letter files gone from the list are deleted; `version.txt` is written last,
///   so a sync cut off is simply done again.
/// * Then the phone-size pictures the copy has no file for: the base library's bundles (`packs/<section>/<L>.pack`,
///   about 100 MB in all, once) and a later title's own `cover-phone.jpg` / `shot-phone.jpg`. A picture cut off is
///   resumed (FTP REST) next time.
/// * This phone's own changes go into the copy straight away (`applyOwn`) when nothing else changed in between.
@MainActor
@Observable
final class LibrarySync {
    typealias State = SyncState

    let systemID: UUID
    private(set) var state: State = .idle {
        didSet { KeepAwake.set(ObjectIdentifier(self), isActive) }
    }
    private(set) var filesTotal = 0
    private(set) var filesDone = 0
    private(set) var bytesTotal = 0
    private(set) var bytesCompleted = 0
    private(set) var bytesCurrent = 0
    var bytesDone: Int { bytesCompleted + bytesCurrent }
    private(set) var current: String?
    private(set) var startedAt: Date?
    private(set) var finishedAt: Date?
    private(set) var log: [String] = [] {
        didSet { if let l = log.last, log.count > oldValue.count { print("LibrarySync: \(l)"); fflush(stdout) } }   // the device console
    }
    /// The version of the copy (0: none yet). Changes whenever the copy does: the pages read it again.
    private(set) var version = 0
    /// Bumped when pictures arrive, so pictures shown as missing are looked for again.
    private(set) var picturesGeneration = 0

    /// Held while the copy is written.
    @ObservationIgnored let lock = MainLock()
    @ObservationIgnored private var checkedAt = Date.distantPast
    @ObservationIgnored private var running = false
    @ObservationIgnored private var checking = false
    @ObservationIgnored private var stopRequested = false
    /// Files fetched since the app started.
    @ObservationIgnored private var arrived = 0
    @ObservationIgnored private var ftp: FTPClient?
    /// The last try could not reach the system at all (no connection made), not a connection cut off part-way.
    private(set) var unreachable = false

    /// Drops in a row with nothing fetched in between; a file that arrived starts the count again.
    static let maxRetries = 5
    static let retryDelay: TimeInterval = 5
    static let checkEvery: TimeInterval = 15
    private static let picturesDone = "pictures.txt"

    /// False while the board runs an Acorn that a look at the card would restart (an old core).
    @ObservationIgnored private let allowed: () -> Bool

    init(systemID: UUID, allowed: @escaping () -> Bool = { true }) {
        self.systemID = systemID
        self.allowed = allowed
        version = local().top
        // the phone data of before the title list (Launcher/phone): not used any more
        let old = systemCacheRoot(systemID: systemID, remoteRoot: "Launcher/phone")
        if FileManager.default.fileExists(atPath: old.path) {
            Task.detached(priority: .background) { try? FileManager.default.removeItem(at: old) }
        }
    }

    /// Application Support/Systems/<id>/Launcher/library/
    nonisolated static func copyRoot(systemID: UUID) -> URL {
        systemCacheRoot(systemID: systemID, remoteRoot: TitleList.remote)
    }

    var root: URL { Self.copyRoot(systemID: systemID) }

    var isActive: Bool {
        switch state {
        case .running, .retrying: return true
        default: return false
        }
    }
    var isProblem: Bool { if case .failed = state { return true } else { return false } }
    var hasCopy: Bool { FileManager.default.fileExists(atPath: url("version.txt").path) }

    func url(_ rel: String) -> URL { root.appendingPathComponent(rel) }

    func local() -> TitleList.Versions {
        (try? String(contentsOf: url("version.txt"), encoding: .utf8)).map(TitleList.Versions.parse) ?? .none
    }

    var elapsed: TimeInterval? { startedAt.map { (finishedAt ?? Date()).timeIntervalSince($0) } }

    func stop() {
        stopRequested = true
        ftp?.abort()
    }

    /// A quick look at the card at most every 15 s (the pages call it while open); a change is fetched at once. It
    /// runs on its own, never in a page's task: leaving the page must not cut a download off half-way.
    func check(host: String) {
        if !allowed() || running || checking || Date().timeIntervalSince(checkedAt) < Self.checkEvery { return }
        syncSoon(host: host)
    }

    /// A quiet sync now (after this phone's own change, when the copy could not be patched).
    func syncSoon(host: String) {
        if checking { return }
        checking = true
        Task { @MainActor in
            _ = await sync(host: host, quiet: true)
            checking = false
        }
    }

    /// Brings the copy up to the card's list. `quiet`: a routine check, shown only if it finds work. True if the
    /// copy changed.
    @discardableResult
    func sync(host: String, quiet: Bool = false) async -> Bool {
        // one at a time, quiet checks included (two fetched the same bundle side by side on Android)
        if running { return false }
        running = true
        defer { running = false }
        return await syncOnce(host: host, quiet: quiet)
    }

    private func syncOnce(host: String, quiet: Bool) async -> Bool {
        stopRequested = false
        filesTotal = 0; filesDone = 0; bytesTotal = 0; bytesCompleted = 0; bytesCurrent = 0
        current = nil; stepFrom = nil; pictureStep = "Fetching pictures"
        if !quiet {
            state = .running
            startedAt = Date(); finishedAt = nil
            log = []
        }
        var failures = 0
        var arrivedBefore = arrived
        var changed = false
        defer {
            ftp?.close()
            ftp = nil
            current = nil
            // never left "running" with nothing running: the next one may start
            if isActive { state = .stopped }
            if !quiet || (startedAt != nil && finishedAt == nil) { finishedAt = Date() }
        }
        while true {
            let client = FTPClient(host: host)
            ftp = client
            var connected = false
            do {
                try await lock.with {
                    try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
                    try await client.connect()
                    connected = true
                    unreachable = false
                    checkedAt = Date()
                    if try await lists(client, quiet: quiet) { changed = true }
                }
                try await pictures(client)
                break
            } catch {
                print("LibrarySync: \(quiet ? "check" : "sync") failed at \(current ?? "connect"): \(error)")
                fflush(stdout)
                unreachable = !connected
                client.close()
                checkedAt = Date()
                if stopRequested { break }
                if arrived != arrivedBefore { failures = 0; arrivedBefore = arrived }
                failures += 1
                let retryable = Self.isRetryable(error)
                let routine = quiet && !isActive
                guard retryable, failures <= Self.maxRetries, !routine else {
                    if routine { return changed }   // a routine check: quietly
                    state = !connected && retryable
                        ? .failed("Can't reach the system over WiFi (\(host)). Is the phone on the same WiFi network as the system?")
                        : retryable ? .paused("The connection kept dropping (\(Self.maxRetries) tries).")
                        : .failed(Self.explain(error, host: host))
                    log.append("\(error)")
                    return changed
                }
                log.append((connected ? "Connection dropped" : "Can't reach the system at \(host)")
                           + " (\(error)); trying again in \(Int(Self.retryDelay)) s, try \(failures) of \(Self.maxRetries)")
                state = .retrying(attempt: failures, of: Self.maxRetries, at: Date().addingTimeInterval(Self.retryDelay))
                let until = Date().addingTimeInterval(Self.retryDelay)
                while Date() < until, !stopRequested { try? await Task.sleep(for: .milliseconds(200)) }
                if stopRequested { break }
                state = .running
            }
        }
        if stopRequested {
            state = .stopped
            log.append("Stopped. Everything fetched is kept: Carry on continues from here.")
        } else if !quiet || isActive {
            state = .done
            log.append("Up to date (version \(version)).")
        }
        return changed
    }

    /// version.txt, system.json and the letter files. True if the copy changed.
    private func lists(_ client: FTPClient, quiet: Bool) async throws -> Bool {
        let vdata: Data
        do {
            vdata = try await client.retrieveData("/\(TitleList.remote)/version.txt")
        } catch FTPError.reply(550, _) {
            throw FTPError.protocolError("this system's card has no title list yet (/\(TitleList.remote))")
        }
        let vtext = String(decoding: vdata, as: UTF8.self)
        let remote = TitleList.Versions.parse(vtext)
        guard remote.top > 0 else { throw FTPError.protocolError("the title list's version.txt could not be read") }
        let local = local()
        if remote.top == local.top && hasCopy { return false }
        let again = remote.top < local.top          // a different (older) card: take everything again
        let fm = FileManager.default
        var wanted = [String]()
        if again || remote.system != local.system || !fm.fileExists(atPath: url("system.json").path) { wanted.append("system.json") }
        for (k, v) in remote.keys where again || local.version(of: k) != v || !fm.fileExists(atPath: url("\(k).txt").path) {
            wanted.append("\(k).txt")
        }
        if quiet && !isActive {
            state = .running; startedAt = Date(); finishedAt = nil
        }
        filesTotal += wanted.count
        var media = MediaWatch(root: root)
        for rel in wanted {
            if stopRequested { throw FTPError.closed }
            current = rel
            let data = try await client.retrieveData("/\(TitleList.remote)/\(rel)")
            if rel != "system.json" { media.before(rel) }
            try write(rel, data)
            arrived += 1
            if rel != "system.json" { media.after(rel) }
            filesDone += 1
        }
        if media.dropReplaced() { try? fm.removeItem(at: url(Self.picturesDone)) }
        for (k, _) in local.keys where remote.version(of: k) == nil { try? fm.removeItem(at: url("\(k).txt")) }
        try write("version.txt", Data(vtext.utf8))           // last: a sync cut off is done again
        version = remote.top
        log.append("Title list: version \(local.top) -> \(remote.top), \(wanted.count) file(s) fetched")
        return true
    }

    /// Titles whose pictures were replaced while letter files were written: their phone pictures in the copy go, so
    /// the next picture check fetches them again (a replaced picture keeps its file name; its record's media changes).
    private struct MediaWatch {
        let root: URL
        var beforeMedia = [String: [Int: String]]()
        var afterMedia = [String: [Int: String]]()

        private func read(_ rel: String) -> [Int: String] {
            (try? String(contentsOf: root.appendingPathComponent(rel), encoding: .utf8)).map(TitleList.mediaOf) ?? [:]
        }
        private func section(_ rel: String) -> String { String(rel.split(separator: "/").first ?? "") }
        mutating func before(_ rel: String) { beforeMedia[section(rel), default: [:]].merge(read(rel)) { $1 } }
        mutating func after(_ rel: String) { afterMedia[section(rel), default: [:]].merge(read(rel)) { $1 } }

        /// True if any title's pictures were dropped.
        func dropReplaced() -> Bool {
            var any = false
            for (section, now) in afterMedia {
                for e in TitleList.picturesChanged(before: beforeMedia[section] ?? [:], after: now) {
                    try? FileManager.default.removeItem(at: root.appendingPathComponent(TitleList.mediaDir(section, e)))
                    any = true
                }
            }
            return any
        }
    }

    /// The phone-size pictures the copy has no file for yet.
    private func pictures(_ client: FTPClient) async throws {
        let top = local().top
        let done = url(Self.picturesDone)
        if (try? String(contentsOf: done, encoding: .utf8))?.trimmingCharacters(in: .whitespacesAndNewlines) == "\(top)" { return }
        let fm = FileManager.default
        let wanted = picturesWanted().filter { !fm.fileExists(atPath: url($0).path) }
        if !wanted.isEmpty {
            if !isActive { state = .running; startedAt = Date(); finishedAt = nil }
            // the bundles first: they hold most of the pictures. A single picture's size is asked only when it is fetched:
            // asking for all 2,449 at once took over 4 minutes with nothing to show for it (2026-12-24)
            let bundles = wanted.filter { $0.hasPrefix("packs/") }
            let singles = wanted.filter { !$0.hasPrefix("packs/") }
            if !bundles.isEmpty {
                try await fetchAll("Fetching picture bundles", bundles, top: top, client, sizesFirst: true, showEvery: 1)
            }
            if !singles.isEmpty {
                try await fetchAll("Fetching later pictures", singles, top: top, client, sizesFirst: false, showEvery: 100)
            }
            runs.removeAll()
            picturesGeneration += 1
        }
        try Data("\(top)\n".utf8).write(to: done, options: .atomic)
    }

    /// One kind of picture files, with its own count: "Fetching picture bundles: 12 of 55". `showEvery`: so many files
    /// arrived, the pages look for their pictures again.
    private func fetchAll(_ name: String, _ wanted: [String], top: Int, _ client: FTPClient, sizesFirst: Bool,
                          showEvery: Int) async throws {
        // a run cut off (connection dropped, then tried again; or Stop, then Carry on) carries on counting:
        // "250 of 1691", not back to "0 of 1441"
        let run: PictureRun
        if let r = runs[name], r.top == top, Set(r.files).isSuperset(of: wanted) { run = r }
        else { run = PictureRun(top: top, files: wanted); runs[name] = run }
        filesTotal = 0; filesDone = 0; bytesTotal = 0; bytesCompleted = 0
        pictureStep = name
        if sizesFirst {
            for rel in run.files where run.sizes[rel] == nil {
                if stopRequested { throw FTPError.closed }
                run.sizes[rel] = .some(try await client.size("/\(TitleList.remote)/\(rel)"))
            }
        }
        let have = Set(run.files.filter { FileManager.default.fileExists(atPath: url($0).path) })
        filesTotal = run.files.count
        filesDone = have.count
        if sizesFirst {
            bytesTotal = run.files.reduce(0) { $0 + run.size($1) }
            bytesCompleted = have.reduce(0) { $0 + run.size($1) }
        }
        stepFrom = (Date(), filesDone, bytesCompleted)
        log.append("\(name): \(filesTotal - filesDone) to fetch" + (sizesFirst ? " (\(SyncText.mb(bytesTotal - bytesCompleted)))" : ""))
        for rel in run.files where !have.contains(rel) {
            if stopRequested { throw FTPError.closed }
            current = rel
            if run.sizes[rel] == nil { run.sizes[rel] = .some(try await client.size("/\(TitleList.remote)/\(rel)")) }
            if case .some(.some(let size)) = run.sizes[rel] { try await fetch(rel, size: size, client) }   // none: not on the card
            filesDone += 1
            if filesDone % showEvery == 0 { picturesGeneration += 1 }
        }
    }

    /// The files one step set out to fetch, kept until all steps finish; a size of nil = not on the card.
    private final class PictureRun {
        let top: Int
        let files: [String]
        var sizes = [String: Int?]()
        init(top: Int, files: [String]) { self.top = top; self.files = files }
        func size(_ rel: String) -> Int { (sizes[rel] ?? nil) ?? 0 }
    }
    @ObservationIgnored private var runs = [String: PictureRun]()
    /// What the page calls the step that runs.
    private var pictureStep = "Fetching pictures"
    /// Where the step started, for the time left.
    @ObservationIgnored private var stepFrom: (at: Date, files: Int, bytes: Int)?

    private var timeLeft: String? {
        guard let f = stepFrom else { return nil }
        let bytes = bytesTotal > 0
        return SyncText.left(elapsed: Date().timeIntervalSince(f.at), done: bytes ? bytesDone - f.bytes : filesDone - f.files,
                             rest: bytes ? bytesTotal - bytesDone : filesTotal - filesDone)
            .map { "about \(SyncText.duration($0)) left" }
    }

    /// Every picture file the copy's records name: bundles and later titles' own phone pictures.
    func picturesWanted() -> [String] {
        var out = [String]()
        var seen = Set<String>()
        func add(_ s: String) { if seen.insert(s).inserted { out.append(s) } }
        for (key, _) in local().keys {
            guard let text = try? String(contentsOf: url("\(key).txt"), encoding: .utf8) else { continue }
            let section = String(key.split(separator: "/")[0])
            for line in TitleList.parseLetterFile(text) {
                // a text match, not a parse of every record (this runs after every change)
                if let r = line.json.range(of: "\"phone\":\"packs/") {
                    let rest = line.json[line.json.index(r.lowerBound, offsetBy: 9)...]
                    if let end = rest.firstIndex(of: "\"") { add(String(rest[..<end])) }
                }
                if line.json.contains("\"phone_files\"") {
                    for n in (try? line.record())?["media"]?["phone_files"]?.array ?? [] {
                        if let s = n.string { add("\(TitleList.mediaDir(section, line.entry))/\(s)") }
                    }
                }
            }
        }
        return out.filter { isSafePath($0) }
    }

    private func fetch(_ rel: String, size: Int, _ client: FTPClient) async throws {
        let fm = FileManager.default
        let final = url(rel)
        let part = final.appendingPathExtension("part")
        if (try? final.resourceValues(forKeys: [.fileSizeKey]).fileSize) == size { try? fm.removeItem(at: part); return }
        try fm.createDirectory(at: final.deletingLastPathComponent(), withIntermediateDirectories: true)
        var offset = (try? part.resourceValues(forKeys: [.fileSizeKey]).fileSize) ?? 0
        if offset > size { try? fm.removeItem(at: part); offset = 0 }
        if !fm.fileExists(atPath: part.path) { fm.createFile(atPath: part.path, contents: nil) }
        bytesCurrent = offset
        defer { bytesCurrent = 0 }
        if offset < size {
            let h = try FileHandle(forWritingTo: part)
            defer { try? h.close() }
            try h.seekToEnd()
            try await client.retrieve("/\(TitleList.remote)/\(rel)", offset: offset) { chunk in
                try h.write(contentsOf: chunk)
                self.bytesCurrent += chunk.count
            }
        }
        let got = (try? part.resourceValues(forKeys: [.fileSizeKey]).fileSize) ?? -1
        guard got == size else {
            try? fm.removeItem(at: part)
            throw FTPError.protocolError("\(rel): got \(got) bytes, the card has \(size)")
        }
        if fm.fileExists(atPath: final.path) { try fm.removeItem(at: final) }
        try fm.moveItem(at: part, to: final)
        arrived += 1
        bytesCompleted += size
    }

    private func write(_ rel: String, _ data: Data) throws {
        let f = url(rel)
        try FileManager.default.createDirectory(at: f.deletingLastPathComponent(), withIntermediateDirectories: true)
        try data.write(to: f, options: .atomic)
    }

    /// Pictures this phone made and put in the copy itself (an edit's new pictures).
    func picturesChanged() { picturesGeneration += 1 }

    /// This phone's own change, into the copy without reading anything back: the Pico answered version `v` and the
    /// copy is at v - 1 (nothing else changed in between), so the new lines are known exactly (cardlib.py
    /// `_apply_own`). `changes`: letter file key ("games/A") -> (entry, its new line, or nil when it left that file).
    /// False: the caller syncs instead. Call it holding `lock`.
    func applyOwn(_ changes: [String: (Int, String?)], version v: Int) -> Bool {
        let local = local()
        guard local.top == v - 1, changes.allSatisfy({ k, c in local.version(of: k) != nil || c.1 != nil }) else { return false }
        var keys = local.keys
        var media = MediaWatch(root: root)
        do {
            for (key, c) in changes {
                let old = (try? String(contentsOf: url("\(key).txt"), encoding: .utf8)) ?? ""
                media.before("\(key).txt")
                try write("\(key).txt", Data(TitleList.replaceLine(old, entry: c.0, line: c.1).utf8))
                media.after("\(key).txt")
                if let i = keys.firstIndex(where: { $0.0 == key }) { keys[i].1 = v } else { keys.append((key, v)) }
            }
            if media.dropReplaced() { try? FileManager.default.removeItem(at: url(Self.picturesDone)) }
            try write("version.txt", Data(TitleList.Versions(top: v, keys: keys, system: local.system).text.utf8))
        } catch {
            return false
        }
        version = v
        return true
    }

    private static func isRetryable(_ error: Error) -> Bool {
        switch error as? FTPError {
        case .connect?, .timeout?, .closed?: return true
        case .reply(let code, _)?: return code == 421 || code == 425 || code == 426
        case .protocolError(let s)?: return s.contains("got ") && s.contains(" bytes")
        default: return false
        }
    }

    private static func explain(_ error: Error, host: String) -> String {
        switch error as? FTPError {
        case .connect?, .timeout?, .closed?:
            return "Can't reach the system over WiFi (\(host)). Is the phone on the same network as the system?"
        case .protocolError(let s)?:
            return s.prefix(1).uppercased() + s.dropFirst()
        default:
            return "\(error)"
        }
    }

    func clearCopy() {
        try? FileManager.default.removeItem(at: root)
        runs.removeAll()
        version = 0
        state = .idle
        log = ["Copy cleared."]
        picturesGeneration += 1
    }

    // MARK: - Words for the screen

    var headline: String {
        switch state {
        case .idle: return hasCopy ? "Title list on this phone (version \(version))" : "No title list on this phone yet"
        case .running:
            if filesTotal == 0 {
                return current == nil ? "Checking the system for changes..." : "Looking which pictures are missing..."
            }
            if let c = current, c.hasSuffix(".txt") || c == "system.json" { 
                return "Fetching the title list: \(SyncText.count(filesDone)) of \(SyncText.count(filesTotal)) files"
            }
            return "\(pictureStep): \(SyncText.count(filesDone)) of \(SyncText.count(filesTotal))"
        case .retrying(let attempt, let of, let at) where unreachable:
            return "Can't reach the system: is the phone on the same WiFi? Trying again in \(max(0, Int(at.timeIntervalSinceNow.rounded(.up)))) s (try \(attempt) of \(of))"
        case .retrying(let attempt, let of, let at):
            return "Connection dropped, carrying on in \(max(0, Int(at.timeIntervalSinceNow.rounded(.up)))) s... (try \(attempt) of \(of))"
        case .done: return "Up to date (version \(version))"
        case .paused(let why): return "Paused at \(SyncText.count(filesDone)) of \(SyncText.count(filesTotal)). \(why)"
        case .stopped: return "Stopped at \(SyncText.count(filesDone)) of \(SyncText.count(filesTotal))"
        case .failed(let why): return why
        }
    }

    var detail: String? {
        switch state {
        case .running, .retrying:
            guard filesTotal > 0, let t = elapsed else { return nil }
            return [bytesTotal > 0 ? "\(SyncText.mb(bytesDone)) of \(SyncText.mb(bytesTotal))" : nil,
                    timeLeft ?? "\(SyncText.duration(t)) so far", "you can browse while this runs"]
                .compactMap { $0 }.joined(separator: " · ")
        case .done:
            guard filesTotal > 0, let t = elapsed else { return nil }
            return "Fetched in \(SyncText.duration(t))."
        case .paused, .stopped: return "Everything fetched is kept: Carry on continues from here."
        default: return nil
        }
    }

    var actionLabel: String {
        switch state {
        case .paused, .stopped: return "Carry on"
        case .failed: return "Try again"
        default: return hasCopy ? "Check for changes" : "Get the title list"
        }
    }

    /// 0...1 while running: by bytes when there are pictures, else by files.
    var progress: Double {
        if bytesTotal > 0 { return min(1, Double(bytesDone) / Double(bytesTotal)) }
        return filesTotal > 0 ? Double(filesDone) / Double(filesTotal) : 0
    }
}
