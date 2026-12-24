import Foundation
import Network

enum FTPError: Error, CustomStringConvertible, Equatable {
    case connect(String)
    case timeout(String)
    case reply(Int, String)
    case closed
    case protocolError(String)

    var description: String {
        switch self {
        case .connect(let s): return "FTP: could not connect (\(s))"
        case .timeout(let s): return "FTP: no answer (\(s))"
        case .reply(let c, let s): return "FTP: \(c) \(s)"
        case .closed: return "FTP: the Pico closed the connection"
        case .protocolError(let s): return "FTP: \(s)"
        }
    }
}

@MainActor
private final class Flag { var value = false }

/// One TCP connection with async send/receive and a deadline per call.
@MainActor
final class TCPConnection {
    private let connection: NWConnection
    private(set) var isOpen = false

    init(host: String, port: UInt16) {
        let params = NWParameters.tcp
        if let tcp = params.defaultProtocolStack.transportProtocol as? NWProtocolTCP.Options { tcp.noDelay = true }
        connection = NWConnection(host: NWEndpoint.Host(host), port: NWEndpoint.Port(rawValue: port)!, using: params)
    }

    func open(timeout: TimeInterval) async throws {
        let c = connection
        try await withDeadline(timeout, what: "connect") {
            try await withCheckedThrowingContinuation { (cont: CheckedContinuation<Void, Error>) in
                let done = Flag()
                c.stateUpdateHandler = { state in
                    MainActor.assumeIsolated {   // started on the main queue
                        guard !done.value else { return }
                        switch state {
                        case .ready: done.value = true; cont.resume()
                        case .waiting(let e), .failed(let e):
                            done.value = true; cont.resume(throwing: FTPError.connect(TelnetLink.describe(e)))
                        case .cancelled: done.value = true; cont.resume(throwing: FTPError.closed)
                        default: break
                        }
                    }
                }
                c.start(queue: .main)
            }
        }
        isOpen = true
    }

    func send(_ data: Data) async throws {
        let c = connection
        try await withCheckedThrowingContinuation { (cont: CheckedContinuation<Void, Error>) in
            c.send(content: data, completion: .contentProcessed { e in
                if let e { cont.resume(throwing: FTPError.connect(TelnetLink.describe(e))) } else { cont.resume() }
            })
        }
    }

    /// Ends the stream (an upload's end of file) without waiting: the FTP reply says when it has all arrived.
    func endOfStream() {
        connection.send(content: nil, contentContext: .finalMessage, isComplete: true, completion: .contentProcessed { _ in })
    }

    /// Sends part of an upload; `final` ends the stream (the end of the file).
    func sendPiece(_ data: Data, final: Bool, wait: TimeInterval) async throws {
        let c = connection
        try await withDeadline(wait, what: final ? "send, end of file" : "send") {
            try await withCheckedThrowingContinuation { (cont: CheckedContinuation<Void, Error>) in
                c.send(content: data, contentContext: final ? .finalMessage : .defaultMessage, isComplete: final,
                       completion: .contentProcessed { e in
                    if let e { cont.resume(throwing: FTPError.connect(TelnetLink.describe(e))) } else { cont.resume() }
                })
            }
        }
    }

    /// Up to `max` bytes; nil at the end of the stream.
    func receive(max: Int = 65536, timeout: TimeInterval) async throws -> Data? {
        let c = connection
        return try await withDeadline(timeout, what: "receive") {
            try await withCheckedThrowingContinuation { (cont: CheckedContinuation<Data?, Error>) in
                c.receive(minimumIncompleteLength: 1, maximumLength: max) { data, _, isComplete, error in
                    if let data, !data.isEmpty { cont.resume(returning: data) }
                    // ENODATA: the peer has closed and nothing is left (the Pico closes the data connection at the
                    // end of each file): the end of the stream, not a failure.
                    else if case .posix(.ENODATA)? = error { cont.resume(returning: nil) }
                    else if let error { cont.resume(throwing: FTPError.connect(TelnetLink.describe(error))) }
                    else if isComplete { cont.resume(returning: nil) }
                    else { cont.resume(returning: Data()) }
                }
            }
        }
    }

    func close() {
        connection.stateUpdateHandler = nil
        connection.cancel()
        isOpen = false
    }

    /// What the phone says about its own network, for the log (WiFi off, local network access refused, a VPN...).
    private static func network(_ c: NWConnection) -> String {
        guard let p = c.currentPath else { return "state \(c.state), no network path" }
        return "state \(c.state), path \(p.status), reason \(p.unsatisfiedReason), over "
            + p.availableInterfaces.map { "\($0.name) \($0.type)" }.joined(separator: ", ")
    }

    /// Runs `body`; if it has not finished in time the connection is cancelled (which ends the pending callback)
    /// and a timeout is thrown.
    private func withDeadline<T>(_ seconds: TimeInterval, what: String,
                                 _ body: () async throws -> T) async throws -> T {
        let c = connection
        let timedOut = Flag()
        let timer = Task { @MainActor in
            try? await Task.sleep(for: .seconds(seconds))
            if !Task.isCancelled {
                timedOut.value = true
                FTPClient.log("\(what) timed out; \(Self.network(c))")
                c.cancel()
            }
        }
        defer { timer.cancel() }
        do {
            return try await body()
        } catch {
            if timedOut.value { throw FTPError.timeout(what) }
            throw error
        }
    }
}

/// A small FTP client for the Pico's server (`ftpd.c`): passive mode only, binary, RETR with REST, SIZE.
/// One control connection for a whole sync; one data connection per transfer.
@MainActor
final class FTPClient {
    let host: String
    private var control: TCPConnection?
    private var dataConnection: TCPConnection?
    private var pending = Data()
    private(set) var aborted = false

    nonisolated static let replyTimeout: TimeInterval = 10
    static let dataTimeout: TimeInterval = 15

    private let user: String
    private let password: String
    /// Data connections to the address in the PASV reply (the Pico); false: to `host` itself, as Python's ftplib (a
    /// server on the internet may name an address behind its NAT: grandis).
    private let trustPasvAddress: Bool

    init(host: String, user: String = "retronano", password: String = "retronano", trustPasvAddress: Bool = true) {
        self.host = host
        self.user = user
        self.password = password
        self.trustPasvAddress = trustPasvAddress
    }

    func connect() async throws {
        let c = TCPConnection(host: host, port: 21)
        try await c.open(timeout: 8)
        control = c
        pending.removeAll()
        _ = try await expect([220])
        _ = try await command("USER \(user)", expect: [230, 331])
        if lastCode == 331 { _ = try await command("PASS \(password)", expect: [230]) }
        _ = try await command("TYPE I", expect: [200])
    }

    /// Cuts off a transfer in progress at once (Stop): both connections close and the pending call throws.
    func abort() {
        aborted = true
        dataConnection?.close()
        dataConnection = nil
        control?.close()
        control = nil
    }

    func close() {
        if let c = control, c.isOpen {
            Task { try? await c.send(Data("QUIT\r\n".utf8)); c.close() }
        }
        control = nil
    }

    func size(_ path: String) async throws -> Int? {
        do {
            let r = try await command("SIZE \(path)", expect: [213])
            return Int(r.trimmingCharacters(in: .whitespaces))
        } catch FTPError.reply(550, _) {
            return nil
        }
    }

    /// Downloads `path`, passing each chunk to `sink`. `offset` > 0 resumes (REST). Returns the bytes received.
    @discardableResult
    func retrieve(_ path: String, offset: Int = 0, sink: (Data) throws -> Void) async throws -> Int {
        let data = try await openPassive()
        dataConnection = data
        defer { data.close(); dataConnection = nil }
        if offset > 0 { _ = try await command("REST \(offset)", expect: [350]) }
        _ = try await command("RETR \(path)", expect: [150, 125])
        var total = 0
        while let chunk = try await data.receive(timeout: Self.dataTimeout) {
            if chunk.isEmpty { continue }
            try sink(chunk)
            total += chunk.count
        }
        _ = try await expect([226, 250])
        return total
    }

    /// `count` bytes of `path` from `offset` (REST), then the transfer is cut off (the Pico answers 426).
    func retrieveRange(_ path: String, offset: Int, count: Int) async throws -> Data {
        let data = try await openPassive()
        dataConnection = data
        defer { data.close(); dataConnection = nil }
        if offset > 0 { _ = try await command("REST \(offset)", expect: [350]) }
        _ = try await command("RETR \(path)", expect: [150, 125])
        var out = Data()
        while out.count < count, let chunk = try await data.receive(max: count - out.count, timeout: Self.dataTimeout) {
            out.append(chunk)
        }
        data.close()
        dataConnection = nil
        _ = try await expect([226, 250, 426, 451])
        return out.prefix(count)
    }

    /// Uploads `data` as `path` (replacing it). `progress` gets the bytes handed over so far; the Pico may still be
    /// writing the end to the card after the last of them, so its 226 is waited for as long as the file could take.
    /// `offset`: into the file, which keeps its size and the rest.
    func store(_ path: String, _ data: Data, offset: Int? = nil, progress: (Int) -> Void = { _ in }) async throws {
        let started = Date()
        let conn = try await openPassive()
        dataConnection = conn
        defer { conn.close(); dataConnection = nil }
        if let offset { _ = try await command("REST \(offset)", expect: [350]) }
        _ = try await command("STOR \(path)", expect: [150, 125])
        let piece = 32 * 1024
        var off = 0
        while off < data.count {
            let end = min(data.count, off + piece)
            try await conn.sendPiece(data.subdata(in: off..<end), final: false, wait: FTPClient.dataTimeout)
            off = end
            progress(off)
        }
        // The end of the file. What is still buffered goes to the Pico no faster than it writes the card (an 880K
        // disk took 38 s from a Mac, slowing as the file grows), so its "226 Transfer complete" is what is waited
        // for, as ftplib and Android do; the data connection stays open until then.
        let buffered = Date()
        conn.endOfStream()
        _ = try await expect([226, 250], timeout: Self.replyTimeout + Double(data.count) / 8_000)
        Self.log("STOR \(path): \(data.count) bytes, buffered in \(Self.secs(buffered, started)), card done after \(Self.secs(Date(), buffered)) more")
    }

    static func secs(_ a: Date, _ b: Date) -> String { String(format: "%.1f s", a.timeIntervalSince(b)) }
    static func log(_ s: String) { print("FTP: \(s)"); fflush(stdout) }

    /// Makes each folder of `path` that is missing.
    func mkdirs(_ path: String) async throws {
        let parts = path.split(separator: "/").map(String.init)
        for i in 1...max(1, parts.count) where i <= parts.count {
            do {
                _ = try await command("MKD /" + parts.prefix(i).joined(separator: "/"), expect: [257])
            } catch FTPError.reply {
                // already there
            }
        }
    }

    /// Deletes a file; false if it was not there.
    @discardableResult
    func delete(_ path: String) async throws -> Bool {
        do {
            _ = try await command("DELE \(path)", expect: [250])
            return true
        } catch FTPError.reply(550, _) {
            return false
        }
    }

    /// Renames or moves; false if the card refuses it (the new name exists, or the file is in a drive).
    func rename(_ from: String, _ to: String) async throws -> Bool {
        do {
            _ = try await command("RNFR \(from)", expect: [350])
            _ = try await command("RNTO \(to)", expect: [250])
            return true
        } catch FTPError.reply(550, _) {
            return false
        }
    }

    /// Changes the working folder (names with [ ] etc. are fine here, unlike in a LIST argument).
    func cwd(_ path: String) async throws {
        _ = try await command("CWD \(path)", expect: [250])
    }

    /// `LIST` lines (latin-1) of the working folder, or of `path` (a plain name). With a path nothing is entered first: the
    /// Pico's CWD restarts a running Atom (its ftpd.c checks the folder with the lock for writing), LIST doesn't.
    func list(_ path: String? = nil) async throws -> [String] {
        let data = try await openPassive()
        dataConnection = data
        defer { data.close(); dataConnection = nil }
        _ = try await command(path.map { "LIST \($0)" } ?? "LIST", expect: [150, 125])
        var text = Data()
        while let chunk = try await data.receive(timeout: Self.dataTimeout) { text.append(chunk) }
        _ = try await expect([226, 250])
        return latin1(text).components(separatedBy: "\n")
            .map { $0.trimmingCharacters(in: CharacterSet(charactersIn: "\r")) }
            .filter { !$0.trimmingCharacters(in: .whitespaces).isEmpty }
    }

    /// The whole file in memory (small files: the manifest).
    func retrieveData(_ path: String) async throws -> Data {
        var out = Data()
        try await retrieve(path) { out.append($0) }
        return out
    }

    // MARK: - Control channel

    private(set) var lastCode = 0

    @discardableResult
    private func command(_ line: String, expect codes: [Int]) async throws -> String {
        guard let control else { throw FTPError.closed }
        try await control.send(Data((line + "\r\n").utf8))
        return try await expect(codes)
    }

    /// Reads one reply (multi-line replies "123-..." end at "123 ..."); throws unless its code is in `codes`.
    private func expect(_ codes: [Int], timeout: TimeInterval = FTPClient.replyTimeout) async throws -> String {
        let (code, text): (Int, String)
        do {
            (code, text) = try await readReply(timeout)
        } catch {
            Self.log("no reply (\(codes.map(String.init).joined(separator: "/")) wanted) within \(Int(timeout)) s: \(error)")
            throw error
        }
        lastCode = code
        guard codes.contains(code) else { throw FTPError.reply(code, text) }
        return text
    }

    private func readReply(_ timeout: TimeInterval) async throws -> (Int, String) {
        var first: Int?
        while true {
            let line = try await readLine(timeout)
            guard line.count >= 3, let code = Int(line.prefix(3)) else {
                if first == nil { throw FTPError.protocolError("unexpected \"\(line)\"") }
                continue
            }
            if first == nil { first = code }
            let sep = line.dropFirst(3).first
            if code == first, sep != "-" {
                return (code, String(line.dropFirst(4)))
            }
        }
    }

    private func readLine(_ timeout: TimeInterval) async throws -> String {
        guard let control else { throw FTPError.closed }
        while true {
            if let r = pending.firstRange(of: Data([0x0D, 0x0A])) {
                let line = pending[pending.startIndex..<r.lowerBound]
                pending.removeSubrange(pending.startIndex..<r.upperBound)
                return String(decoding: line, as: UTF8.self)
            }
            guard let chunk = try await control.receive(timeout: timeout) else { throw FTPError.closed }
            pending.append(chunk)
        }
    }

    private func openPassive() async throws -> TCPConnection {
        let text = try await command("PASV", expect: [227])
        // "Entering Passive Mode (h1,h2,h3,h4,p1,p2)"
        guard let open = text.firstIndex(of: "("), let close = text.firstIndex(of: ")") else {
            throw FTPError.protocolError("bad PASV reply \"\(text)\"")
        }
        let n = text[text.index(after: open)..<close].split(separator: ",").compactMap { Int($0) }
        guard n.count == 6 else { throw FTPError.protocolError("bad PASV reply \"\(text)\"") }
        let host = trustPasvAddress ? n[0..<4].map(String.init).joined(separator: ".") : self.host
        let c = TCPConnection(host: host, port: UInt16(n[4] * 256 + n[5]))
        try await c.open(timeout: 8)
        return c
    }
}
