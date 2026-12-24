import Foundation
import zlib

/// Adding a WHDLoad game from a ready-made pack (docs/whdload-add-game-design-2026-12-11.md), port of tools/whdpack.py
/// and Android's WhdPack.kt. A pack is a .lha with the whole installed game: one drawer (slave, icons, data already
/// imaged) and its icon, as Retroplay's packs on ftp.grandis.nu are. This reads a pack, finds and fetches packs on
/// grandis, makes the install floppy (the Amiga, booted into the Networking Workbench with it in DF0, fetches the pack
/// from the Pico over PPP, checks it, unpacks it into Games:<letter>/ with LhA, checks every file and writes its
/// result on the floppy) and reads the result back.
enum WhdPack {
    struct Failure: Error, CustomStringConvertible { var description: String }

    static let pppAddr = "192.168.253.1"                  // the Pico, as the Amiga sees it over PPP
    static let cardDir = "Launcher/whdinstall"
    static let cardPack = "\(cardDir)/pack.lha"            // the pack being installed (one at a time)
    static let cardFloppy = "\(cardDir)/install.adf"       // its install floppy
    static let amigaPack = "Games:whdinstall.lha"          // where the Amiga puts the pack before unpacking
    static let doneFile = "done"                           // "OK" or "FAILED <why>", written by the Amiga
    static let checkLog = "check.log"                      // crc -c's output when the unpacked files did not check out
    static let grandisHost = "ftp.grandis.nu"
    static let grandisDir = "/Retroplay WHDLoad Packs/Commodore_Amiga_-_WHDLoad_-_Games"
    static let lhaURL = "https://aminet.net/util/arc/lha_68k.lha"
    static let lhaMember = "lha_68k"
    /// The Workbench the install boots (server.py WHD_NET_WORKBENCH): Roadshow's PPP to the Pico.
    static let netWorkbench = "Workbench 3.1 Networking"

    struct Slave: Equatable {
        var release: String
        var sha256: String
        var dir: String
    }

    struct Launch: Equatable {
        var label: String
        var slave: String
        var args: [String]
    }

    struct Pack {
        var name: String
        var drawer: String
        var files: [(String, [UInt8])]
        var slaves: [(String, Slave)]
        var launch: [Launch]
        var aga: Bool
        var size: Int
        var crc: UInt32
        var dataSize: Int
    }

    /// whdload.de's package name from a Retroplay file name: Xenon2_v1.13_2Disk_0297.lha -> Xenon2.
    static func packageName(_ filename: String) -> String {
        var n = String(filename.split(separator: "/", omittingEmptySubsequences: false).last ?? "")
        if n.lowercased().hasSuffix(".lha") { n.removeLast(4) }
        if let r = n.range(of: #"_v\d"#, options: .regularExpression) { n = String(n[..<r.lowerBound]) }
        return n
    }

    static func crc32(_ b: [UInt8]) -> UInt32 {
        b.withUnsafeBufferPointer { UInt32(zlib.crc32(0, $0.baseAddress, uInt($0.count))) }
    }

    /// What a pack holds. Throws `Failure` if it is not a WHDLoad pack of one drawer.
    static func read(_ archive: [UInt8], filename: String = "") throws -> Pack {
        let files: [(String, [UInt8])]
        do { files = try Lha.unpack(archive) } catch { throw Failure(description: "cannot unpack: \(error)") }
        let tops = Set(files.map(\.0).filter { $0.contains("/") }.map { String($0.split(separator: "/")[0]) }).sorted()
        guard tops.count == 1 else {
            throw Failure(description: "a pack should hold one drawer, this one has \(tops.count): "
                          + (tops.isEmpty ? "none" : tops.joined(separator: ", ")))
        }
        let drawer = tops[0]
        let loose = files.map(\.0).filter { !$0.contains("/") && $0.caseInsensitiveCompare("\(drawer).info") != .orderedSame }
        if !loose.isEmpty { throw Failure(description: "files outside the drawer: \(loose.prefix(5).joined(separator: ", "))") }
        let inside: [(String, [UInt8])] = files.filter { $0.0.hasPrefix("\(drawer)/") }.map { (String($0.0.dropFirst(drawer.count + 1)), $0.1) }
        func file(_ n: String) -> [UInt8]? { inside.first { $0.0 == n }?.1 }
        var slaveNames = [String: String]()
        var slaveOrder = [String]()
        for (n, _) in inside where !n.contains("/") && n.lowercased().hasSuffix(".slave") {
            if slaveNames[n.lowercased()] == nil { slaveOrder.append(n.lowercased()) }
            slaveNames[n.lowercased()] = n
        }
        guard !slaveNames.isEmpty else { throw Failure(description: "no .slave in the drawer: not a WHDLoad pack") }
        var slaves = [(String, Slave)]()
        for k in slaveOrder {
            let n = slaveNames[k]!
            let i: WhdCheck.SlaveInfo
            do { i = try WhdCheck.slaveInfo(file(n)!) } catch { throw Failure(description: "\(n): \(error)") }
            slaves.append((n, Slave(release: WhdCheck.release(i), sha256: i.sha256, dir: i.currentDir)))
        }
        var launch = [Launch]()
        for n in inside.map(\.0).sorted() where !n.contains("/") && n.lowercased().hasSuffix(".info") {
            guard let icon = AmigaIcon.read(file(n)!), icon.defaultTool?.lowercased().contains("whdload") == true else { continue }
            guard let tt = icon.toolTypes.first(where: { $0.uppercased().hasPrefix("SLAVE=") }),
                  let eq = tt.firstIndex(of: "="),
                  let real = slaveNames[tt[tt.index(after: eq)...].trimmingCharacters(in: .whitespaces).lowercased()] else { continue }
            launch.append(Launch(label: String(n.dropLast(5)), slave: real, args: AmigaIcon.whdloadArgs(icon.toolTypes)))
        }
        guard !launch.isEmpty else { throw Failure(description: "no WHDLoad icon in the drawer names one of its slaves") }
        let name = filename.isEmpty ? drawer : packageName(filename)
        let base = String(filename.split(separator: "/").last ?? "")
        let aga = base.range(of: "(^|_)AGA(_|$)", options: [.regularExpression, .caseInsensitive]) != nil
            || drawer.uppercased().contains("AGA")
        return Pack(name: name, drawer: drawer, files: files, slaves: slaves, launch: launch, aga: aga, size: archive.count,
                    crc: crc32(archive), dataSize: files.reduce(0) { $0 + $1.1.count })
    }

    /// The folder on games.hdf a title goes in (as the phone's Add and tools/build_hdd.py).
    static func letterOf(_ title: String) -> String { TitleListWriter.folderOf(title) }

    /// The Pico's `whd` line for a start (tools/whdlaunch.py pico_command).
    static func picoCommand(_ directory: String, _ slave: String, _ args: [String]) -> String {
        func q(_ s: String) -> String {
            "\"" + s.replacingOccurrences(of: "\\", with: "\\\\").replacingOccurrences(of: "\"", with: "\\\"") + "\""
        }
        let plain = args.map { a in
            !a.isEmpty && !a.contains(where: { $0.isWhitespace || $0 == "\"" || $0 == "\\" }) ? a : q(a)
        }
        return (["whd", q(directory), q(slave)] + plain).joined(separator: " ")
    }

    /// The title's whd block for this pack installed in DH1:<letter>/<drawer>.
    static func whdBlock(_ p: Pack, letter: String) -> JSONValue {
        let d = "\(letter)/\(p.drawer)"
        return .object([
            ("title", .string(p.name)), ("dir", .string(d)), ("aga", .bool(p.aga)),
            ("launch", .array(p.launch.map { x in
                .object([("label", .string(x.label)), ("slave", .string(x.slave)), ("args", .array(x.args.map { .string($0) })),
                         ("command", .string(picoCommand("DH1:\(d)", x.slave, x.args)))])
            })),
            ("slaves", .object(p.slaves.map { n, s in
                (n, .object([("release", .string(s.release)), ("sha256", .string(s.sha256)), ("dir", .string(s.dir))]))
            })),
        ])
    }

    // MARK: - grandis

    @MainActor private static func grandis() async throws -> FTPClient {
        let f = FTPClient(host: grandisHost, user: "ftp", password: "amiga", trustPasvAddress: false)
        try await f.connect()
        return f
    }

    struct Found: Hashable {
        var path: String
        var name: String
        var size: Int
    }

    /// Packs on grandis whose name contains every word of `text` (case ignored), in its letter folder.
    @MainActor static func grandisFind(_ text: String) async throws -> [Found] {
        let words = text.lowercased().components(separatedBy: CharacterSet.alphanumerics.union(CharacterSet(charactersIn: "_")).inverted)
            .filter { !$0.isEmpty }
        guard !words.isEmpty else { return [] }
        let folder = "\(grandisDir)/\(letterOf(text.trimmingCharacters(in: .whitespaces)))"   // A..Z, and "0" for digits
        let f = try await grandis()
        defer { f.close() }
        try await f.cwd(folder)            // the folder names hold [ ] etc.: change into it, then list it plainly
        return try await f.list().compactMap { line -> Found? in
            var parts = [String]()
            var rest = Substring(line.trimmingCharacters(in: .whitespaces))
            while parts.count < 8, let sp = rest.firstIndex(where: \.isWhitespace) {
                parts.append(String(rest[..<sp]))
                rest = rest[sp...].drop(while: \.isWhitespace)
            }
            if !rest.isEmpty { parts.append(String(rest)) }
            guard parts.count == 9, parts[0].hasPrefix("-") else { return nil }
            let name = parts[8]
            guard name.lowercased().hasSuffix(".lha"), words.allSatisfy({ name.lowercased().contains($0) }) else { return nil }
            return Found(path: "\(folder)/\(name)", name: name, size: Int(parts[4]) ?? 0)
        }.sorted { $0.path < $1.path }
    }

    /// A pack's bytes from grandis; `got` hears the bytes so far.
    @MainActor static func grandisGet(_ path: String, got: @escaping (Int) -> Void = { _ in }) async throws -> [UInt8] {
        guard path.hasPrefix("\(grandisDir)/"), let slash = path.lastIndex(of: "/") else { throw Failure(description: "not a grandis pack") }
        let f = try await grandis()
        defer { f.close() }
        try await f.cwd(String(path[..<slash]))
        var out = Data()
        try await f.retrieve(String(path[path.index(after: slash)...])) { chunk in
            out.append(chunk)
            got(out.count)
        }
        return [UInt8](out)
    }

    // MARK: - The floppy

    /// LhA for the floppy ("LhA Freeware Version", Aminet util/arc/lha_68k.lha): fetched once, kept in `cache`.
    static func lhaTool(cache: URL) async throws -> [UInt8] {
        let p = cache.appendingPathComponent(lhaMember)
        if let d = try? Data(contentsOf: p), !d.isEmpty { return [UInt8](d) }
        var req = URLRequest(url: URL(string: lhaURL)!, timeoutInterval: 60)
        req.setValue("nanomig-launcher", forHTTPHeaderField: "User-Agent")
        let (archive, resp) = try await URLSession.shared.data(for: req)
        let code = (resp as? HTTPURLResponse)?.statusCode ?? 0
        guard code == 200 else { throw Failure(description: "\(lhaURL): HTTP \(code)") }
        guard let data = try Lha.unpack([UInt8](archive)).first(where: { $0.0 == lhaMember })?.1 else {
            throw Failure(description: "\(lhaURL) has no \(lhaMember)")
        }
        try FileManager.default.createDirectory(at: cache, withIntermediateDirectories: true)
        try Data(data).write(to: p)
        return data
    }

    /// files.crc: every unpacked file as "crc32 size Games:<letter>/<path>" (tools/amiga/crc.c -c).
    static func crcList(_ p: Pack, letter: String) -> [UInt8] {
        let lines = p.files.sorted { $0.0 < $1.0 }.map { path, d in
            String(format: "%08x %ld Games:%@/%@", crc32(d), d.count, letter, path)
        }
        return latin1Bytes(lines.joined(separator: "\n") + "\n")
    }

    /// The install floppy's launch script (run by S:User-Startup, as the update floppies are).
    static func script(_ p: Pack, letter: String, title: String, start: Bool = true) -> [UInt8] {
        func q(_ s: String) -> String { "\"" + s.replacingOccurrences(of: "\"", with: "'") + "\"" }
        let target = "Games:\(letter)/\(p.drawer)"
        func done(_ text: String) -> String { "Echo >WHDLAUNCH:\(doneFile) \(q(text))" }
        let packLine = String(format: "%08x %ld %@", p.crc, p.size, amigaPack)
        var lines = [
            "; NanoMig: add a WHDLoad game, made by the phone app (WhdPack.swift, as tools/whdpack.py)", "FailAt 21",
            "Echo \(q("Adding \(title) (WHDLoad) as \(target)"))",
            "Echo \"Waiting for the network...\"",
            "Set n 0", "Lab waitnet",
            "ping -c 1 \(pppAddr) >NIL:",
            "If VAL $RC GT 0",
            "  Set n `Eval $n + 1`",
            "  If VAL $n GT 90", "    " + done("FAILED no network after 90 s"), "    Skip fail", "  EndIf",
            "  Wait 1", "  Skip waitnet BACK",
            "EndIf",
            "If EXISTS \(q(target))", "  " + done("FAILED \(target) is already there"), "  Skip fail", "EndIf",
            "Echo \(q("Fetching the pack (\(p.size / 1024) KB, about \(max(1, p.size / 9000 / 60)) min)..."))",
            "Delete >NIL: \(amigaPack) QUIET",
            "wget -nv --tries=3 --timeout=60 -o RAM:wget.log -O \(amigaPack) ftp://\(pppAddr)/\(cardPack)",
            "Echo >RAM:pack.crc \(q(packLine))",
            "WHDLAUNCH:crc -c RAM:pack.crc",
            "If WARN", "  " + done("FAILED the pack did not arrive whole"), "  Skip cleanup", "EndIf",
            "If NOT EXISTS Games:\(letter)", "  MakeDir Games:\(letter)", "EndIf",
            "Echo \"Unpacking...\"",
            "WHDLAUNCH:lha -N -m -q x \(amigaPack) Games:\(letter)/",
            "If WARN", "  " + done("FAILED LhA could not unpack it (disk full?)"), "  Skip undo", "EndIf",
            "Echo \"Checking the files...\"",
            "WHDLAUNCH:crc -c WHDLAUNCH:files.crc >RAM:\(checkLog)",
            "If WARN", "  Copy RAM:\(checkLog) WHDLAUNCH:\(checkLog) QUIET",
            "  " + done("FAILED some files differ after unpacking"), "  Skip undo", "EndIf",
            "Delete >NIL: \(amigaPack) QUIET",
            done("OK"),
            "Echo \(q("Done: \(title) is installed in \(target)."))",
        ]
        let x = p.launch[0]
        if start {
            lines += ["Echo \"Starting it...\"", "Wait 3", "cd \(q(target))",
                      "WHDLoad SLAVE=\(q(x.slave))" + x.args.map { " \($0)" }.joined()]
        }
        lines += ["Skip end",
                  "Lab undo", "Delete >NIL: \(q(target)) \(q("\(target).info")) ALL QUIET",
                  "Lab cleanup", "Delete >NIL: \(amigaPack) QUIET",
                  "Lab fail", "Echo \"*** The install did not work (see above). Nothing was added. ***\"", "Wait 30",
                  "Lab end"]
        return latin1Bytes(lines.joined(separator: "\n") + "\n")
    }

    /// The install floppy's bytes (OFS, volume WHDLAUNCH). `crcTool`: tools/amiga/crc (in the app's bundle).
    static func disk(_ p: Pack, letter: String, title: String, crcTool: [UInt8], lhaTool: [UInt8], start: Bool = true) throws -> [UInt8] {
        try Ofs.make(volume: WhdCheck.volume, files: [
            ("launch", script(p, letter: letter, title: title, start: start)),
            (WhdCheck.reportsFile, Array("This floppy records the install's result in the file 'done' (WhdPack.swift).\n".utf8)),
            ("crc", crcTool),
            ("lha", lhaTool),
            ("files.crc", crcList(p, letter: letter)),
        ])
    }

    /// The install's result from the floppy: nil while not done, true, or false with why (and check.log).
    static func result(_ adf: [UInt8]) -> (Bool?, String) {
        guard let raw = Ofs.readFile(adf, doneFile) else { return (nil, "") }
        let text = latin1(raw).trimmingCharacters(in: .whitespacesAndNewlines)
        if text.hasPrefix("OK") { return (true, "") }
        let log = Ofs.readFile(adf, checkLog).map(latin1)
        let why = text.hasPrefix("FAILED ") ? String(text.dropFirst(7)) : text.replacingOccurrences(of: "FAILED ", with: "")
        return (false, why + (log.map { "\n\($0)" } ?? ""))
    }
}
