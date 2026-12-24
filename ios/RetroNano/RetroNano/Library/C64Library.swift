import CoreGraphics
import Foundation
import libwebp
import Observation
import UIKit

/// This phone's copy of the C64's list: the names in the card's two folders, and the pictures (Android's library/C64Library.kt).
@MainActor
@Observable
final class C64Library {
    private(set) var games: [C64Game]
    private(set) var error: String?
    private(set) var looked: Bool
    /// How far fetching pictures is, or nil.
    private(set) var fetching: String?
    /// Changes when a picture arrived.
    private(set) var arrived = 0

    @ObservationIgnored private let root: URL
    @ObservationIgnored private var names: [String]
    @ObservationIgnored private var picNames: [String]
    @ObservationIgnored private var images: [String: UIImage] = [:]
    @ObservationIgnored private let one = MainLock()
    private var pictures: URL { root.appendingPathComponent("pictures") }

    init(root: URL) {
        self.root = root
        func read(_ f: String) -> [String] {
            ((try? String(contentsOf: root.appendingPathComponent(f), encoding: .utf8)) ?? "").split(separator: "\n").map(String.init)
        }
        names = read("files.txt")
        picNames = read("pictures.txt")
        looked = !names.isEmpty
        games = C64Games.games(names, picNames)
    }

    private func write(_ url: URL, _ data: Data) throws {
        try FileManager.default.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
        try data.write(to: url, options: .atomic)
    }

    /// The card's list and the pictures this phone doesn't have yet.
    func refresh(host: String) async { await one.with { await look(host) } }

    private func look(_ host: String) async {
        defer { fetching = nil }
        let f = FTPClient(host: host)
        defer { f.close() }
        do {
            try await f.connect()
            let c = FTPCard(f)
            let n = try await c.list(C64Games.folder), p = try await c.list(C64Games.pictures), o = try await c.list(C64Games.originals)
            if n != names { try write(root.appendingPathComponent("files.txt"), Data(n.joined(separator: "\n").utf8)) }
            if p != picNames { try write(root.appendingPathComponent("pictures.txt"), Data(p.joined(separator: "\n").utf8)) }
            names = n
            picNames = p
            let now = C64Games.games(n, p, o)
            if now != games { games = now }
            looked = true
            error = nil
            let want = games.compactMap(\.picture).filter { !FileManager.default.fileExists(atPath: pictures.appendingPathComponent($0).path) }
            for (i, name) in want.enumerated() where isSafePath(name) {
                fetching = "Fetching pictures: \(i + 1) of \(want.count)"
                try write(pictures.appendingPathComponent(name), try await c.get("\(C64Games.pictures)/\(name)"))
                arrived += 1
            }
            for old in (try? FileManager.default.contentsOfDirectory(atPath: pictures.path)) ?? [] where !p.contains(old) {
                try? FileManager.default.removeItem(at: pictures.appendingPathComponent(old))   // copies of pictures that were replaced
                images[old] = nil
            }
        } catch {
            self.error = "\(error)"
        }
    }

    func image(_ name: String?) -> UIImage? {
        _ = arrived                                     // observed: looked for again when pictures arrive
        guard let name, isSafePath(name) else { return nil }
        if let i = images[name] { return i }
        let i = UIImage(contentsOfFile: pictures.appendingPathComponent(name).path)
        images[name] = i
        return i
    }

    /// As gamepics.py: WebP; a C64 screen keeps every pixel.
    nonisolated static func webp(_ b: CGImage) throws -> Data {
        let img = Pictures.fit(b, 960, 960)
        let small = max(b.width, b.height) <= 400
        let rgb = Pictures.pixels(img).flatMap { [UInt8($0 >> 16 & 0xFF), UInt8($0 >> 8 & 0xFF), UInt8($0 & 0xFF)] }
        let w = Int32(img.width), h = Int32(img.height)
        var out: UnsafeMutablePointer<UInt8>?
        let n = small ? WebPEncodeLosslessRGB(rgb, w, h, w * 3, &out) : WebPEncodeRGB(rgb, w, h, w * 3, 86, &out)
        defer { WebPFree(out) }
        guard n > 0, let out else { throw C64Problem(description: "the picture could not be made") }
        return Data(bytes: out, count: n)
    }
}
