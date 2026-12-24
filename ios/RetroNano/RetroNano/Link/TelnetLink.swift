import Foundation
import Network

/// The Pico's shell over WiFi: telnet on port 23 (Network framework).
///
/// One `run` = connect, read the banner up to the prompt, then for each command send `command\r\n` and read up to the
/// first prompt, then close. The Pico serves one telnet client and drops idle ones after about 13 s, so the session is
/// never kept. A command is never resent.
@MainActor
final class TelnetLink: PicoLink {
    let host: String
    let port: UInt16

    private var connection: NWConnection?
    private var buffer = Data()
    private var running = false
    private let waiter = StepWaiter()
    private var waitingForPrompt = false
    /// How many prompts end the reply (a group of commands joined with "\r" gets one each).
    private var promptsWanted = 1
    private var closedReason: String?

    static let connectTimeout: TimeInterval = 5
    static let bannerTimeout: TimeInterval = 5

    init(host: String, port: UInt16 = 23) {
        self.host = host
        self.port = port
    }

    func run(_ commands: [String], timeout: TimeInterval = 8,
             stopWhen: ((CommandReply) -> Bool)? = nil) async -> BatchResult {
        var result = BatchResult(link: .wifi, target: host)
        guard !running else { result.failure = .busy; return result }
        running = true
        defer { running = false }

        buffer.removeAll()
        closedReason = nil
        let params = NWParameters.tcp
        if let tcp = params.defaultProtocolStack.transportProtocol as? NWProtocolTCP.Options {
            tcp.noDelay = true
            tcp.connectionTimeout = Int(Self.connectTimeout)
        }
        let c = NWConnection(host: NWEndpoint.Host(host), port: NWEndpoint.Port(rawValue: port)!, using: params)
        connection = c
        defer {
            c.stateUpdateHandler = nil
            c.cancel()
            connection = nil
        }

        let t0 = Date()
        do {
            try await waiter.wait(Self.connectTimeout,
                                  onTimeout: LinkError.connectFailed("\(host) did not answer within \(Int(Self.connectTimeout)) s")) {
                c.stateUpdateHandler = { [weak self] state in
                    MainActor.assumeIsolated { self?.stateChanged(state) }
                }
                c.start(queue: .main)
            }
            result.connectTime = Date().timeIntervalSince(t0)
            receive(on: c)
            let banner = try await readToPrompt(Self.bannerTimeout, onTimeout: .noBanner)
            result.banner = ShellReply.lines(banner, command: nil)
        } catch {
            result.failure = (error as? LinkError) ?? .connectFailed(error.localizedDescription)
            return result
        }

        for command in commands {
            if let ms = pauseMilliseconds(command) {
                try? await Task.sleep(for: .milliseconds(ms))
                continue
            }
            let started = Date()
            do {
                buffer.removeAll()   // debug-log lines that came after the last prompt
                try send(command + "\r\n", on: c)
                result.sentAny = true
                let text = try await readToPrompt(timeout, prompts: groupSize(command),
                                                  onTimeout: .noPrompt(command: command, partial: ""))
                result.replies.append(CommandReply(command: command, lines: ShellReply.lines(text, command: command),
                                                   elapsed: Date().timeIntervalSince(started)))
                if let stopWhen, stopWhen(result.replies.last!) { break }
            } catch LinkError.noPrompt(let cmd, _) {
                let partial = ShellReply.lines(ShellReply.clean(buffer), command: cmd).joined(separator: " | ")
                result.failure = .noPrompt(command: cmd, partial: partial)
                break
            } catch {
                result.failure = (error as? LinkError) ?? .disconnected(error.localizedDescription)
                break
            }
        }
        return result
    }

    private func stateChanged(_ state: NWConnection.State) {
        switch state {
        case .ready:
            waiter.finish(.success(()))
        case .waiting(let e):
            // Refused (another client has the Pico's telnet), no route, or the name did not resolve.
            waiter.finish(.failure(LinkError.connectFailed("\(host): \(Self.describe(e))")))
        case .failed(let e):
            closedReason = Self.describe(e)
            waiter.finish(.failure(LinkError.connectFailed("\(host): \(Self.describe(e))")))
        case .cancelled:
            closedReason = closedReason ?? "closed"
        default:
            break
        }
    }

    private func receive(on c: NWConnection) {
        c.receive(minimumIncompleteLength: 1, maximumLength: 4096) { [weak self] data, _, isComplete, error in
            MainActor.assumeIsolated {
                guard let self, self.connection === c else { return }
                if let data, !data.isEmpty {
                    self.buffer.append(data)
                    if self.waitingForPrompt, ShellReply.beforePrompt(self.buffer, n: self.promptsWanted) != nil {
                        self.waiter.finish(.success(()))
                    }
                }
                if let error {
                    self.closedReason = Self.describe(error)
                    self.waiter.finish(.failure(LinkError.disconnected(Self.describe(error))))
                } else if isComplete {
                    self.closedReason = "the Pico closed the connection"
                    self.waiter.finish(.failure(LinkError.disconnected("the Pico closed the connection")))
                } else {
                    self.receive(on: c)
                }
            }
        }
    }

    private func send(_ text: String, on c: NWConnection) throws {
        if let closedReason { throw LinkError.disconnected(closedReason) }
        c.send(content: Data(text.utf8), completion: .contentProcessed { _ in })
    }

    private func readToPrompt(_ seconds: TimeInterval, prompts: Int = 1, onTimeout: LinkError) async throws -> String {
        promptsWanted = prompts
        waitingForPrompt = true
        defer { waitingForPrompt = false }
        try await waiter.wait(seconds, onTimeout: onTimeout) {
            if ShellReply.beforePrompt(buffer, n: promptsWanted) != nil { waiter.finish(.success(())) }
            else if let closedReason { waiter.finish(.failure(LinkError.disconnected(closedReason))) }
        }
        return ShellReply.beforePrompt(buffer, n: promptsWanted) ?? ""
    }

    /// The Pico refused the connection: its one telnet session is taken.
    nonisolated static func isRefused(_ failure: LinkError?) -> Bool {
        if case .connectFailed(let s, _)? = failure { return s.contains("refused") }
        return false
    }

    nonisolated static func describe(_ e: NWError) -> String {
        switch e {
        case .posix(let code):
            switch code {
            case .ECONNREFUSED: return "refused (another client, such as a screen or the PC launcher, may have the Pico's telnet)"
            case .ETIMEDOUT: return "timed out"
            case .EHOSTUNREACH, .ENETUNREACH: return "not reachable on this network"
            case .ECONNRESET: return "connection reset by the Pico"
            default: return "\(code)"
            }
        case .dns(let code):
            return "name not found (\(code)): is the phone on the same WiFi as the system?"
        default:
            return e.localizedDescription
        }
    }
}
