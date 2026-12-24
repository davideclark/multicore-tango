import Compression
import CryptoKit
import ImageIO
import XCTest
@testable import RetroNano

/// The title list on the Tang's card, as the phone reads and changes it (docs/master-title-list-design-2026-12-07.md);
/// the same cases as Android's TitleListTest.
@MainActor
final class TitleListTests: XCTestCase {
    private let game = #"{"title":"Pang","entry":1534,"section":"games","folder":"P","key":"P/Pang","aga":false,"# +
        #""disks":[{"label":"1","path":"Games/P/Pang.adf"}],"media":{"cover":"media/games/15/1534/cover.jpg","# +
        #""screen":["cover-s.jpg"],"phone":"packs/games/P.pack"}}"#

    private func rec(_ s: String) throws -> JSONValue { try JSONValue.parse(s) }

    func testJSONKeepsOrderAndText() throws {
        let s = #"{"b":1,"a":[true,null,-2.5e3],"t":"é \"q\" \\ \n\u0001","o":{}}"#
        let v = try rec(s)
        XCTAssertEqual(v.compact, #"{"b":1,"a":[true,null,-2.5e3],"t":"é \"q\" \\ \n\u0001","o":{}}"#)
        XCTAssertEqual(v["b"]?.int, 1)
        XCTAssertEqual(try rec(#""😀""#).string, "😀")
        XCTAssertEqual(v.setting("b", nil).compact, #"{"a":[true,null,-2.5e3],"t":"é \"q\" \\ \n\u0001","o":{}}"#)
        XCTAssertEqual(v.setting("z", .string("x")).compact.suffix(9), #","z":"x"}"#)
        XCTAssertThrowsError(try rec("{\"a\":1} x"))
    }

    func testVersionsRoundTrip() {
        let text = "189\ndemos/0 182\ngames/A 186\nsystem 177\n"
        let v = TitleList.Versions.parse(text)
        XCTAssertEqual(v.top, 189)
        XCTAssertEqual(v.keys.map(\.0), ["demos/0", "games/A"])
        XCTAssertEqual(v.version(of: "games/A"), 186)
        XCTAssertEqual(v.system, 177)
        XCTAssertEqual(v.text, text)
        XCTAssertEqual(TitleList.Versions.parse("12\ngames/A 3\n").system, 0)
        XCTAssertEqual(TitleList.Versions.parse("").top, 0)
    }

    func testLetterFileLines() throws {
        let lines = TitleList.parseLetterFile("1534\t7\t\(game)\r\nnot a line\n31\t1\t{\"title\":\"x\"}\n")
        XCTAssertEqual(lines.map(\.entry), [1534, 31])
        XCTAssertEqual(lines[0].rev, 7)
        XCTAssertEqual(try lines[0].record()["title"]?.string, "Pang")
    }

    func testReplaceLineAsThePico() {
        let f = "1\t1\ta\n2\t1\tb\n"
        XCTAssertEqual(TitleList.replaceLine(f, entry: 2, line: "2\t5\tB"), "1\t1\ta\n2\t5\tB\n")
        XCTAssertEqual(TitleList.replaceLine(f, entry: 3, line: "3\t6\tc"), "1\t1\ta\n2\t1\tb\n3\t6\tc\n")   // new: at the end
        XCTAssertEqual(TitleList.replaceLine(f, entry: 1, line: nil), "2\t1\tb\n")
        XCTAssertEqual(TitleList.replaceLine("", entry: 4, line: nil), "")
    }

    func testLettersAndMedia() {
        XCTAssertEqual(TitleList.letter("a"), "A")
        XCTAssertEqual(TitleList.letter("0"), "0")
        XCTAssertEqual(TitleList.letter(""), "_")
        XCTAssertEqual(TitleList.letter(nil), "_")
        XCTAssertEqual(TitleList.mediaDir("games", 1534), "media/games/15/1534")
        XCTAssertEqual(TitleList.mediaDir("demos", 7), "media/demos/00/7")
    }

    func testRecordToTitle() throws {
        let t = try CatalogTitle.fromRecord("games", "P", 1534, 7, rec(game))
        XCTAssertEqual(t.id, "games/P/Pang")
        XCTAssertEqual(t.cover, "media/games/1534/cover.jpg")   // its place in the letter's bundle
        XCTAssertNil(t.shot)                                     // none on the card
        XCTAssertEqual(t.libLetter, "P")
        XCTAssertEqual(t.libRev, 7)
        XCTAssertEqual(t.machineName, "A500")
        let added = try CatalogTitle.fromRecord("games", "X", 2600, 1, rec(
            #"{"title":"Xor","folder":"X","machine":"A500+","warn":"boot off disk 2","media":{"cover":"media/games/26/2600/cover.png","phone_files":["cover-phone.jpg"]}}"#))
        XCTAssertEqual(added.cover, "media/games/26/2600/cover-phone.jpg")
        XCTAssertEqual(added.machineName, "A500+")
        XCTAssertEqual(added.playTitle().profile, "A500+")
        XCTAssertEqual(added.warn, "boot off disk 2")
        XCTAssertEqual(added.key, "X/Xor")
    }

    func testSlaveUpdateText() throws {
        let t = try CatalogTitle.fromRecord("games", "A", 5, 1, rec(
            #"{"title":"Agony","whd":{"dir":"Games/Agony","launch":[],"update":{"adf":"Launcher/whdupdate/games-5.adf","slaves":[{"slave":"Agony.slave","from":"1.2","to":"1.3"}]}}}"#))
        XCTAssertEqual(t.whd?.update?.adf, "Launcher/whdupdate/games-5.adf")
        XCTAssertEqual(t.whd?.update?.text, "Agony.slave: 1.2 -> 1.3")
        let done = try XCTUnwrap(TitleListWriter.withSlaveUpdated(XCTUnwrap(t.record)))
        let w = try XCTUnwrap(done["whd"])
        XCTAssertNil(w["update"])
        XCTAssertEqual(w["updated"]?.array?.count, 1)
        XCTAssertEqual(w["dir"]?.string, "Games/Agony")
        XCTAssertNil(TitleListWriter.withSlaveUpdated(done))       // nothing waiting any more
        XCTAssertNil(try CatalogTitle.fromRecord("games", "A", 5, 2, done).whd?.update)
    }

    func testMachineChoice() throws {
        let r = try rec(game)
        let chosen = TitleListWriter.withMachine(r, "A1200")
        XCTAssertTrue(chosen.compact.hasSuffix(#""machine":"A1200"}"#))
        XCTAssertNil(TitleListWriter.withMachine(chosen, nil)["machine"])
        // the rest of the record stays as it was, in its order
        XCTAssertEqual(TitleListWriter.withMachine(chosen, nil).compact, r.compact)
        XCTAssertEqual(r.compact, game)
    }

    func testPicturesToFetch() throws {
        let sync = LibrarySync(systemID: UUID())
        defer { sync.clearCopy() }
        let root = sync.root
        try FileManager.default.createDirectory(at: root.appendingPathComponent("games"), withIntermediateDirectories: true)
        try "5\ngames/P 5\ngames/X 4\n".write(to: root.appendingPathComponent("version.txt"), atomically: true, encoding: .utf8)
        try "1534\t5\t\(game)\n1535\t1\t{\"title\":\"No pictures\"}\n"
            .write(to: root.appendingPathComponent("games/P.txt"), atomically: true, encoding: .utf8)
        try "2600\t4\t{\"title\":\"Xor\",\"media\":{\"phone_files\":[\"cover-phone.jpg\",\"shot-phone.jpg\"]}}\n"
            .write(to: root.appendingPathComponent("games/X.txt"), atomically: true, encoding: .utf8)
        XCTAssertEqual(sync.picturesWanted(),
                       ["packs/games/P.pack", "media/games/26/2600/cover-phone.jpg", "media/games/26/2600/shot-phone.jpg"])
    }

    func testApplyOwn() async throws {
        let sync = LibrarySync(systemID: UUID())
        defer { sync.clearCopy() }
        let root = sync.root
        try FileManager.default.createDirectory(at: root.appendingPathComponent("games"), withIntermediateDirectories: true)
        try "5\ngames/P 5\nsystem 2\n".write(to: root.appendingPathComponent("version.txt"), atomically: true, encoding: .utf8)
        try "1534\t5\t\(game)\n".write(to: root.appendingPathComponent("games/P.txt"), atomically: true, encoding: .utf8)
        // another device changed the list meanwhile (the Pico answered 7, the copy is at 5): no
        XCTAssertFalse(sync.applyOwn(["games/P": (1534, "1534\t7\tx")], version: 7))
        // renamed into another letter: out of P, into Q (a new letter file)
        XCTAssertTrue(sync.applyOwn(["games/Q": (1534, "1534\t6\ty"), "games/P": (1534, nil)], version: 6))
        XCTAssertEqual(try String(contentsOf: root.appendingPathComponent("games/P.txt"), encoding: .utf8), "")
        XCTAssertEqual(try String(contentsOf: root.appendingPathComponent("games/Q.txt"), encoding: .utf8), "1534\t6\ty\n")
        XCTAssertEqual(sync.local().version(of: "games/Q"), 6)
        XCTAssertEqual(sync.local().system, 2)
        XCTAssertEqual(sync.version, 6)
    }

    func testEditDetails() throws {
        let r = try rec(game)
        let (d, why) = TitleListWriter.check(.init(title: "  Pang   Deluxe ", developer: " Mitchell ", publisher: "",
                                                   year: "1990", description: " Fun. \n", aga: true))
        XCTAssertNil(why)
        let out = TitleListWriter.withDetails(r, try XCTUnwrap(d))
        let t = try CatalogTitle.fromRecord("games", "P", 1534, 8, out)
        XCTAssertEqual(t.title, "Pang Deluxe")
        XCTAssertEqual(t.key, "P/Pang")                // the key stays: the web launcher knows the title by it
        XCTAssertEqual(t.developer, "Mitchell")
        XCTAssertNil(t.publisher)                       // empty: taken out
        XCTAssertEqual(t.year, "1990")
        XCTAssertEqual(t.description, "Fun.")
        XCTAssertEqual(t.aga, true)
        XCTAssertEqual(t.disks?.map(\.path), ["Games/P/Pang.adf"])
        XCTAssertEqual(t.pack, "packs/games/P.pack")    // the rest of the record stays
        // a record without a key keeps the one it had before the rename
        let nokey = TitleListWriter.withDetails(try rec(#"{"title":"Old","folder":"O"}"#), d!)
        XCTAssertEqual(nokey["key"]?.string, "O/Old")
        let bad = TitleListWriter.check(.init(title: "A/B", developer: "", publisher: "", year: "", description: "", aga: false))
        XCTAssertNil(bad.0)
        XCTAssertEqual(bad.1, "A title is 1-60 characters, without \\ / : * ? \" < > | ;")
        XCTAssertNil(TitleListWriter.check(.init(title: "", developer: "", publisher: "", year: "", description: "", aga: false)).0)
        XCTAssertNil(TitleListWriter.check(.init(title: "X", developer: "", publisher: "", year: "90", description: "", aga: false)).0)
    }

    func testPictureRecord() throws {
        // a bundled title gets its own cover: the cover's own phone file, the screens' names, a stamp; the bundle stays
        let r = try rec(game)
        let dir = TitleList.mediaDir("games", 1534)
        let files: [(String, Data)] = [("cover.jpg", Data([1])), ("cover-phone.jpg", Data([2])), ("cover-s.jpg", Data([3])),
                                       ("cover-l.jpg", Data([4])), ("icon-s.565", Data([5])), ("icon-l.565", Data([6]))]
        let out = Pictures.withFiles(r, dir: dir, files: files)
        let t = try CatalogTitle.fromRecord("games", "P", 1534, 8, out)
        XCTAssertEqual(t.cover, "\(dir)/cover-phone.jpg")
        XCTAssertNil(t.shot)                                          // it has none: none made up
        XCTAssertEqual(t.pack, "packs/games/P.pack")                  // the bundle stays (its other pictures)
        let media = try XCTUnwrap(out["media"])
        XCTAssertEqual(media["cover"]?.string, "\(dir)/cover.jpg")
        XCTAssertNotNil(media["stamp"])
        // the same names with other bytes: another stamp (what makes every copy fetch them again)
        var other = files
        other[0].1 = Data([9])
        let again = Pictures.withFiles(out, dir: dir, files: other)
        XCTAssertNotEqual(again["media"]?["stamp"], media["stamp"])
        XCTAssertEqual(TitleList.mediaOf("1534\t8\t" + out.compact).count, 1)
        XCTAssertEqual(TitleList.picturesChanged(before: TitleList.mediaOf("1534\t8\t" + out.compact),
                                                 after: TitleList.mediaOf("1534\t9\t" + again.compact)), [1534])
        // a title only moving letter file (not in before) is no replaced picture
        XCTAssertEqual(TitleList.picturesChanged(before: [:], after: [1534: "x"]), [])
    }

    func testRemoveDeletesOwnDisksOnly() throws {
        // a program's data disk booted with a Workbench: the Workbench disk is shared and stays
        let t = try CatalogTitle.fromRecord("utils", "P", 7, 1, rec(
            #"{"title":"Pro","folder":"P","disks":[{"label":"WB","path":"Workbench/Workbench 1.3.adf"},{"label":"1","path":"Utils/P/Pro.adf"}]}"#))
        XCTAssertEqual(TitleListWriter.ownDisks(t), ["Utils/P/Pro.adf"])
        let g = try CatalogTitle.fromRecord("games", "P", 1534, 8, rec(game))
        XCTAssertEqual(TitleListWriter.ownDisks(g), ["Games/P/Pang.adf"])
        XCTAssertEqual(TitleListWriter.parseDrives(["0: Games/P/Pang.adf", "1: -", "4: HDD/system.hdf", "OK"]),
                       [0: "Games/P/Pang.adf", 4: "HDD/system.hdf"])
    }

    func testAddRules() throws {
        // the drawn floppy icons are the PC's byte for byte (sha1 of build_esp32_card's icon_disk, 2026-12-09)
        func sha(_ d: Data) -> String { Insecure.SHA1.hash(data: d).map { String(format: "%02x", $0) }.joined() }
        let icons = Dictionary(uniqueKeysWithValues: Pictures.drawnIcons())
        XCTAssertEqual(sha(icons["icon-s.565"]!), "403d04472a155cfa836b8ca322c6d080ac05ca3a")
        XCTAssertEqual(sha(icons["icon-l.565"]!), "ae7f45fb5b7ab8e12e71c0d2f6b6c3a3056a2bde")
        XCTAssertEqual(TitleListWriter.folderOf("pang"), "P")
        XCTAssertEqual(TitleListWriter.folderOf("4D Sports"), "0")
        XCTAssertEqual(TitleListWriter.diskNames("Pang", 1), ["Pang.adf"])
        XCTAssertEqual(TitleListWriter.diskNames("Lure", 2), ["Lure_Disk1.adf", "Lure_Disk2.adf"])
        // an FFS boot disk on the default A500: A500+; an AGA title (A1200) or an OFS disk: the default stays
        var ffs = Data(count: TitleListWriter.adfSize)
        ffs.replaceSubrange(0..<4, with: [0x44, 0x4F, 0x53, 1])
        var ofs = Data(count: TitleListWriter.adfSize)
        ofs.replaceSubrange(0..<4, with: [0x44, 0x4F, 0x53, 0])
        XCTAssertEqual(TitleListWriter.machineFor(aga: false, disk1: ffs), "A500+")
        XCTAssertNil(TitleListWriter.machineFor(aga: true, disk1: ffs))
        XCTAssertNil(TitleListWriter.machineFor(aga: false, disk1: ofs))
        XCTAssertThrowsError(try TitleListWriter.disksIn(name: "x.adf", data: Data(count: 10)))
        XCTAssertThrowsError(try TitleListWriter.disksIn(name: "x.lha", data: ofs))
    }

    /// A zip (stored and deflated entries, one in a folder, a file that is no disk) and an .adz, built here: the ADFs
    /// come out whole, in name order.
    func testZipAndAdz() throws {
        let tmp = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        try FileManager.default.createDirectory(at: tmp.appendingPathComponent("b"), withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: tmp) }
        var adf = Data(count: TitleListWriter.adfSize)
        adf.replaceSubrange(0..<4, with: [0x44, 0x4F, 0x53, 0])
        for i in stride(from: 1024, to: adf.count, by: 977) { adf[i] = UInt8(i & 0xFF) }
        let zip = try XCTUnwrap(Self.zipFixture(adf))
        let disks = try TitleListWriter.disksIn(name: "Game.zip", data: zip)
        XCTAssertEqual(disks.map(\.0), ["Game_Disk1.adf", "Game_Disk2.adf"])
        XCTAssertEqual(disks[0].1, adf)
        XCTAssertEqual(disks[1].1, adf)
        // a gzip of it
        let gz = try XCTUnwrap(Self.gzipFixture(adf))
        XCTAssertEqual(try TitleListWriter.disksIn(name: "Game.adz", data: gz).first?.1, adf)
    }

    /// A zip with "b/Game_Disk2.adf" (deflated), "Game_Disk1.adf" (stored) and "readme.txt", built here by hand.
    static func zipFixture(_ adf: Data) -> Data? {
        guard let deflated = deflate(adf) else { return nil }
        var out = Data()
        var central = Data()
        func u16(_ v: Int) -> Data { Data([UInt8(v & 0xFF), UInt8(v >> 8 & 0xFF)]) }
        func u32(_ v: Int) -> Data { u16(v & 0xFFFF) + u16(v >> 16 & 0xFFFF) }
        let entries: [(String, Int, Data, Int)] = [("b/Game_Disk2.adf", 8, deflated, adf.count),
                                                   ("Game_Disk1.adf", 0, adf, adf.count),
                                                   ("readme.txt", 0, Data([1]), 1)]
        for (name, method, data, size) in entries {
            let offset = out.count
            let n = Data(name.utf8)
            for part in [u32(0x0403_4B50), u16(20), u16(0), u16(method), u32(0), u32(0), u32(data.count), u32(size),
                         u16(n.count), u16(0), n, data] { out.append(part) }
            for part in [u32(0x0201_4B50), u16(20), u16(20), u16(0), u16(method), u32(0), u32(0), u32(data.count),
                         u32(size), u16(n.count), u16(0), u16(0), u16(0), u16(0), u32(0), u32(offset), n] { central.append(part) }
        }
        let cdOffset = out.count
        out.append(central)
        for part in [u32(0x0605_4B50), u16(0), u16(0), u16(entries.count), u16(entries.count), u32(central.count),
                     u32(cdOffset), u16(0)] { out.append(part) }
        return out
    }

    /// Files made by the Mac's own zip and gzip (ARCHIVE_DIR=<folder> with Game.zip, Game.adz and Game_Disk1.adf).
    func testRealZipAndGzip() throws {
        guard let dir = ProcessInfo.processInfo.environment["ARCHIVE_DIR"] else { throw XCTSkip("ARCHIVE_DIR not set") }
        let d = URL(fileURLWithPath: dir)
        let adf = try Data(contentsOf: d.appendingPathComponent("Game_Disk1.adf"))
        let disks = try TitleListWriter.disksIn(name: "Game.zip", data: Data(contentsOf: d.appendingPathComponent("Game.zip")))
        XCTAssertEqual(disks.map(\.0), ["Game_Disk1.adf", "Game_Disk2.adf"])
        XCTAssertTrue(disks.allSatisfy { $0.1 == adf })
        XCTAssertEqual(try TitleListWriter.disksIn(name: "Game.adz", data: Data(contentsOf: d.appendingPathComponent("Game.adz"))).first?.1, adf)
    }

    static func gzipFixture(_ data: Data) -> Data? {
        guard let d = deflate(data) else { return nil }
        let n = data.count
        var out = Data([0x1F, 0x8B, 8, 8, 0, 0, 0, 0, 0, 3])
        out.append(Data("Game.adf".utf8))
        out.append(0)
        out.append(d)
        out.append(contentsOf: [0, 0, 0, 0])
        let size: [UInt8] = [UInt8(n & 0xFF), UInt8((n >> 8) & 0xFF), UInt8((n >> 16) & 0xFF), UInt8((n >> 24) & 0xFF)]
        out.append(contentsOf: size)
        return out
    }

    static func deflate(_ data: Data) -> Data? {
        let cap = data.count + 1024
        var out = Data(count: cap)
        let n = out.withUnsafeMutableBytes { dst in
            data.withUnsafeBytes { src in
                compression_encode_buffer(dst.bindMemory(to: UInt8.self).baseAddress!, cap,
                                          src.bindMemory(to: UInt8.self).baseAddress!, data.count, nil, COMPRESSION_ZLIB)
            }
        }
        return n > 0 ? out.prefix(n) : nil
    }

    func testIcon565() {
        // white, pure red, pure blue: RGB565 little-endian, as build_esp32_card.rgb565
        XCTAssertEqual([UInt8](Pictures.rgb565([0xFFFF_FFFF, 0xFFFF_0000, 0xFF00_00FF])), [0xFF, 0xFF, 0x00, 0xF8, 0x1F, 0x00])
    }

    /// Pictures made from a real image: every size, baseline JPEGs of the right size, icons the right length.
    func testPictureSizes() throws {
        let ctx = CGContext(data: nil, width: 2000, height: 1000, bitsPerComponent: 8, bytesPerRow: 8000,
                            space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue)!
        ctx.setFillColor(CGColor(red: 1, green: 0, blue: 0, alpha: 1))
        ctx.fill(CGRect(x: 0, y: 0, width: 2000, height: 1000))
        let img = try Pictures.load(Pictures.jpeg(ctx.makeImage()!, 90))
        let files = Dictionary(uniqueKeysWithValues: Pictures.files(section: "games", cover: img, shot: img))
        XCTAssertEqual(Set(files.keys), ["cover.jpg", "cover-phone.jpg", "cover-s.jpg", "cover-l.jpg", "icon-s.565", "icon-l.565",
                                         "shot.jpg", "shot-phone.jpg", "shot-s.jpg", "shot-l.jpg"])
        func size(_ n: String) -> (Int, Int) {
            let s = CGImageSourceCreateWithData(files[n]! as CFData, nil)!
            let p = CGImageSourceCopyPropertiesAtIndex(s, 0, nil) as! [CFString: Any]
            let jfif = p[kCGImagePropertyJFIFDictionary] as? [CFString: Any]
            XCTAssertNotEqual(jfif?[kCGImagePropertyJFIFIsProgressive] as? Bool, true, "\(n) is progressive")
            return (p[kCGImagePropertyPixelWidth] as! Int, p[kCGImagePropertyPixelHeight] as! Int)
        }
        XCTAssertTrue(size("cover.jpg") == (1280, 640))
        XCTAssertTrue(size("cover-phone.jpg") == (600, 300))
        XCTAssertTrue(size("cover-s.jpg") == (120, 60))
        XCTAssertTrue(size("shot-phone.jpg") == (480, 240))
        XCTAssertTrue(size("shot-l.jpg") == (960, 480))
        XCTAssertEqual(files["icon-s.565"]?.count, 36 * 48 * 2)
        XCTAssertEqual(files["icon-l.565"]?.count, 72 * 96 * 2)
        // the icon: red in the middle, black bars above and below (centred, as icon_from_cover)
        let px = [UInt8](files["icon-s.565"]!)
        XCTAssertEqual([px[0], px[1]], [0, 0])
        let mid = (24 * 36 + 18) * 2
        let v = Int(px[mid]) | Int(px[mid + 1]) << 8
        XCTAssertGreaterThanOrEqual(v >> 11, 29, "red")               // a JPEG's red is nearly, not exactly, pure
        XCTAssertLessThan((v >> 5) & 0x3F, 16, "green")
        XCTAssertLessThan(v & 0x1F, 8, "blue")
    }

    func testAnswerLine() {
        XCTAssertEqual(TitleListWriter.answer(["some console line", "OK 190"]), "OK 190")
        XCTAssertEqual(TitleListWriter.answer(["ERROR: CHANGED 7", "[net] x"]), "ERROR: CHANGED 7")
        XCTAssertNil(TitleListWriter.answer(["nothing"]))
    }

    func testSystemMachines() throws {
        let s = try SystemInfo.parse(#"{"system":"Amiga-1","profiles":["A500","A1200","Gone"],"machines":{"A1200":{"T":1,"K":1},"A500":{"T":0},"Extra":{"T":0}},"whd":{"workbench":"Workbench 3.1 HD","profile":"A1200","options":{"I":1},"hdd":["HDD/system.hdf","HDD/games.hdf"]}}"#)
        XCTAssertEqual(s.profiles, ["A500", "A1200", "Extra"])
        XCTAssertEqual(s.machines["A1200"], ["T": 1, "K": 1])
        XCTAssertEqual(s.whd?.adf, "Launcher/whdlaunch.adf")
        XCTAssertEqual(s.whd?.hdd, ["HDD/system.hdf", "HDD/games.hdf"])
    }

    func testNoMachinesRefusesPlay() throws {
        let t = try CatalogTitle.fromRecord("games", "P", 1534, 7, rec(game))
        XCTAssertThrowsError(try PlayPlan.make(t.playTitle(), current: [:], machines: [:])) { e in
            XCTAssertTrue("\(e)".contains("No machines"))
        }
        var p = t.playTitle()
        p.profile = "A3000"
        XCTAssertThrowsError(try PlayPlan.make(p, current: [:], machines: testMachines)) { e in
            XCTAssertTrue("\(e)".contains("A3000"))
        }
    }

    /// A copy of a real list (LIBRARY_COPY=<folder>, or the web launcher's web/cache/amiga-1 next to this repo, as
    /// Android's test): every record reads, every playable title plans with the list's own machines, and its
    /// pictures are found in the bundles when the copy has them.
    func testRealList() throws {
        let env = ProcessInfo.processInfo.environment["LIBRARY_COPY"]
        let repo = URL(fileURLWithPath: #filePath).appendingPathComponent("../../../../web/cache/amiga-1").standardized
        let root = env.map { URL(fileURLWithPath: $0) } ?? repo
        guard FileManager.default.fileExists(atPath: root.appendingPathComponent("version.txt").path) else {
            throw XCTSkip("no list copy at \(root.path)")
        }
        let r = try XCTUnwrap(Library.read(root))
        let sys = r.system
        XCTAssertFalse(sys.machines.isEmpty)
        var packed = Set<String>()
        if let e = FileManager.default.enumerator(at: root.appendingPathComponent("packs"), includingPropertiesForKeys: nil) {
            for case let u as URL in e where u.pathExtension == "pack" {
                packed.formUnion(try PicturePack.readIndex(u).files.keys)
            }
        }
        var titles = 0, pictures = 0, missing = 0
        for (_, list) in r.sections {
            for t in list {
                if t.unsupported == nil { _ = try PlayPlan.make(t.playTitle(), current: [:], machines: sys.machines) }
                titles += 1
                for rel in [t.cover, t.shot].compactMap({ $0 }) where t.pack != nil && !rel.hasSuffix("-phone.jpg") {
                    if packed.contains(rel) { pictures += 1 } else { missing += 1 }
                }
            }
        }
        let v = TitleList.Versions.parse(try String(contentsOf: root.appendingPathComponent("version.txt"), encoding: .utf8))
        var lines = 0
        for (k, _) in v.keys {
            let text = (try? String(contentsOf: root.appendingPathComponent("\(k).txt"), encoding: .utf8)) ?? ""
            lines += TitleList.parseLetterFile(text).count
        }
        print("real list: version \(v.top), \(titles) titles, \(sys.profiles), \(pictures) pictures in bundles, \(missing) not found")
        XCTAssertEqual(titles, lines, "every line of every letter file")
        XCTAssertGreaterThan(titles, 1000)
        if !packed.isEmpty { XCTAssertLessThanOrEqual(missing * 100, pictures, "\(missing) of \(pictures + missing) pictures not in a bundle") }
    }
}
