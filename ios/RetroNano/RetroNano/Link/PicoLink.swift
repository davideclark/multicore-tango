import Foundation

/// A way to reach a Pico's shell: `BLELink` (Bluetooth LE) or `TelnetLink` (WiFi, port 23).
/// `PicoConnector` picks between them (the screens' "auto" rule).
///
/// Rules every link follows (same as the screens):
/// * connect, run one batch of commands, disconnect: the link is never held open;
/// * a command is written once and never resent; if its prompt does not come back in time the batch stops;
/// * only a failed *connection* (nothing sent yet) may be retried, by the caller.
@MainActor
protocol PicoLink: AnyObject {
    /// `stopWhen`: checked after each reply; true stops the batch there (e.g. an "ERROR" reply).
    /// A command "pause <ms>" is a wait inside the session, not sent to the Pico (as `web/server.py` run()).
    func run(_ commands: [String], timeout: TimeInterval, stopWhen: ((CommandReply) -> Bool)?) async -> BatchResult
}

/// "pause <ms>": a wait between commands, not sent. Returns the milliseconds, or nil for a real command.
func pauseMilliseconds(_ command: String) -> Int? {
    guard command.hasPrefix("pause ") else { return nil }
    return Int(command.dropFirst(6).trimmingCharacters(in: .whitespaces))
}

/// Several commands in one message, joined with "\r" (keys for an Acorn): how many prompts answer it.
func groupSize(_ command: String) -> Int { command.filter { $0 == "\r" }.count + 1 }

enum LinkKind: String, Codable, Sendable {
    case bluetooth = "Bluetooth"
    case wifi = "WiFi"
}

/// One command's reply.
struct CommandReply: Identifiable, Sendable {
    let id = UUID()
    let command: String
    /// Reply lines, without the echoed command and the prompt, trimmed, no empty lines.
    let lines: [String]
    /// Write of the command to its prompt.
    let elapsed: TimeInterval
}

/// What a batch produced. Replies that came back before a failure are kept.
struct BatchResult: Sendable {
    var link: LinkKind?
    /// Where the link went (Bluetooth: the system name; WiFi: host or address).
    var target: String?
    var connectTime: TimeInterval?
    var banner: [String] = []
    var replies: [CommandReply] = []
    /// True once any command has been written: from then on nothing may be resent or sent another way.
    var sentAny = false
    var failure: LinkError?

    /// A failure before anything was sent: the caller may try again or use the other link.
    var isConnectionFailure: Bool { failure != nil && !sentAny }

    /// A connect that got no answer at all within its time (not refused, not dropped).
    var noAnswer: Bool { if case .connectFailed(_, true) = failure { return true }; return false }

    /// Connected, but the shell did not answer: another client has the Pico's one shell (telnet holds it; Bluetooth
    /// is only served while no telnet client is connected, `telnetd.c`). Wait and try again; the link itself is fine.
    var isPicoBusy: Bool { !sentAny && failure == .noBanner }
}

enum LinkError: Error, Equatable, Sendable, CustomStringConvertible {
    case bluetoothUnavailable(String)
    /// `noAnswer`: nothing at all came back within the connect's time (not refused, not dropped).
    case connectFailed(String, noAnswer: Bool = false)
    case serviceNotFound
    case noBanner
    /// No prompt after this command: it may have reached the Pico, so it is not resent.
    case noPrompt(command: String, partial: String)
    case disconnected(String)
    case noAddress
    case busy
    /// The Pico's one shell stayed in use by another client for the whole wait (seconds).
    case picoBusy(Int)
    /// The command is for another machine than the one that runs: nothing was done.
    case wrongMachine(String)

    var description: String {
        switch self {
        case .bluetoothUnavailable(let s): return "Bluetooth is not available (\(s))."
        case .connectFailed(let s, _): return "Could not connect: \(s)"
        case .serviceNotFound: return "Connected, but the Pico's shell service was not found."
        case .noBanner:
            return "Connected, but the Pico's shell did not answer: it is busy with another client (the PC launcher, a screen or a telnet session). Nothing was sent."
        case .noPrompt(let c, let p):
            let tail = p.isEmpty ? "" : " Partial reply: \(p)"
            return "No prompt after \"\(c)\". It may have reached the Pico, so it was not sent again.\(tail)"
        case .disconnected(let s): return "The link dropped: \(s)"
        case .noAddress: return "No WiFi address known for this system yet (connect once over Bluetooth)."
        case .busy: return "Another batch is still running in this app."
        case .picoBusy(let s): return "The Pico stayed busy with another client for \(s) s. Nothing was sent; try again in a moment."
        case .wrongMachine(let s): return s
        }
    }
}

/// Reading the shell's output, the same way as the screens (`esp32p4/main/pico.c`) and `web/server.py`.
///
/// * Telnet option negotiation (IAC verb option) and carriage returns are dropped.
/// * The prompt is "> " at the start of a line. The Pico mirrors its debug log into the session and a command's log
///   lines can arrive *after* its prompt, so a reply ends at the **first** prompt, not at the end of the data.
/// * Our own echo is the command at the start of the first line, as a whole word ("name: Amiga-1" is a reply to
///   `name`, not an echo).
enum ShellReply {
    /// The received bytes as text: Latin-1, without telnet negotiation and without "\r".
    static func clean(_ data: Data) -> String {
        var out = [UInt8]()
        out.reserveCapacity(data.count)
        var i = data.startIndex
        while i < data.endIndex {
            let c = data[i]
            if c == 255 { i = data.index(i, offsetBy: 3, limitedBy: data.endIndex) ?? data.endIndex; continue }
            if c != 0x0D { out.append(c) }
            i = data.index(after: i)
        }
        return removeDebugLog(String(bytes: out, encoding: .isoLatin1) ?? "")
    }

    /// The Pico's mirrored debug log is coloured (ESC[0;36m ... ESC[0m) and can land anywhere, even inside our echo:
    /// "n" ESC[0;36m "USB: JOY0: ..." ESC[0m "\n" "ame" (seen 2026-12-01). Cut each coloured message and the line end
    /// after it, then any stray colour codes.
    static func removeDebugLog(_ text: String) -> String {
        guard text.contains("\u{1B}") else { return text }
        var t = text.replacingOccurrences(of: "\u{1B}\\[[0-9;]*m[^\u{1B}]*?\u{1B}\\[0?m\n?", with: "",
                                          options: .regularExpression)
        t = t.replacingOccurrences(of: "\u{1B}\\[[0-9;]*[A-Za-z]", with: "", options: .regularExpression)
        return t
    }

    /// The text before the first prompt (the `n`th, for a group of commands), or nil if it has not arrived.
    static func beforePrompt(_ text: String, n: Int = 1) -> String? {
        var seen = 0
        if text.hasPrefix("> ") { seen += 1; if seen == n { return "" } }
        var from = text.startIndex
        while let r = text.range(of: "\n> ", range: from..<text.endIndex) {
            seen += 1
            if seen == n { return String(text[..<r.lowerBound]) }
            from = text.index(after: r.lowerBound)
        }
        return nil
    }

    static func beforePrompt(_ data: Data, n: Int = 1) -> String? { beforePrompt(clean(data), n: n) }

    /// Reply lines from the text before the prompt: our echo removed, trimmed, empty lines dropped.
    static func lines(_ text: String, command: String?) -> [String] {
        var out = [String]()
        for (i, raw) in text.components(separatedBy: "\n").enumerated() {
            var l = Substring(raw)
            if i == 0, let command, !command.isEmpty, l.hasPrefix(command) {
                let rest = l.dropFirst(command.count)
                if rest.isEmpty || rest.first!.isWhitespace { l = rest }
            }
            let t = l.trimmingCharacters(in: .whitespaces)
            if !t.isEmpty { out.append(t) }
        }
        return out
    }
}

/// One pending step at a time (connect, discovery, read to the prompt...), finished by a callback or a timeout.
@MainActor
final class StepWaiter {
    private var pending: CheckedContinuation<Void, Error>?
    private var token = 0
    private var timeoutTask: Task<Void, Never>?

    var isWaiting: Bool { pending != nil }

    /// Runs `start`, then waits until `finish` is called or `seconds` pass (then fails with `onTimeout`).
    func wait(_ seconds: TimeInterval, onTimeout: Error, start: () -> Void) async throws {
        try await withCheckedThrowingContinuation { (cont: CheckedContinuation<Void, Error>) in
            token += 1
            let mine = token
            pending = cont
            timeoutTask = Task { @MainActor [weak self] in
                try? await Task.sleep(for: .seconds(seconds))
                guard let self, !Task.isCancelled, self.token == mine else { return }
                self.finish(.failure(onTimeout))
            }
            start()
        }
    }

    func finish(_ r: Result<Void, Error>) {
        guard let c = pending else { return }
        pending = nil
        token += 1
        timeoutTask?.cancel()
        timeoutTask = nil
        c.resume(with: r)
    }
}
