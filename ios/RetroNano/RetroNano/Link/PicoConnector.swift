import Foundation
import Observation

enum LinkMode: String, CaseIterable, Identifiable, Sendable {
    case auto = "Auto"
    case bluetooth = "Bluetooth"
    case wifi = "WiFi"
    var id: String { rawValue }
}

/// Runs a batch on a system over the right link: the screens' "auto" rule (`esp32p4/main/pico.c`).
///
/// * Bluetooth first, unless it failed for this system in the last 60 s.
/// * A Bluetooth connect that fails before anything was sent is tried again, up to 3 times, 0.5 s apart.
/// * Then WiFi (telnet): the last reported address first, then `<host>.local`; again only while nothing was sent.
/// * Once a command may have reached the Pico, nothing is resent and no other link is tried.
/// * While this phone copies lists or pictures from the board (`copying`), WiFi goes first: the Pico has one radio for both,
///   and a copy at full speed leaves Bluetooth no answer (2026-12-24: nine tries in a row), while telnet answers in 0.1 s.
/// * No answer at all to a Bluetooth connect, and WiFi known: WiFi next, instead of two more waits.
/// * While the Pico's shell is busy with another client, it waits and tries again for up to 20 s.
@MainActor
@Observable
final class PicoConnector {
    let central: BLECentral
    let store: SystemStore
    /// What the batch in progress is doing, for the screen.
    private(set) var activity: String?

    @ObservationIgnored private var bleFailedAt: [UUID: Date] = [:]
    /// Set by the app: this phone is copying from that system's card.
    @ObservationIgnored var copying: (UUID) -> Bool = { _ in false }

    /// The board restarted on purpose (another machine): a Bluetooth failure meanwhile says nothing about the next try.
    func tryBluetoothAgain(_ systemID: UUID) { bleFailedAt[systemID] = nil }

    static let bleRetryAfter: TimeInterval = 60
    static let bleConnectTries = 3

    init(central: BLECentral, store: SystemStore) {
        self.central = central
        self.store = store
    }

    /// Every attempt made, for the screen (the last one is the result).
    struct Outcome {
        var result: BatchResult
        var attempts: [String] = []
    }

    /// How long to keep retrying while the Pico's shell is busy with another client. The PC launcher hangs up after
    /// 3 s idle and the screens hold it for one command, so a real wait is short.
    static let busyWait: TimeInterval = 20

    func run(systemID: UUID, commands: [String], mode: LinkMode = .auto, timeout: TimeInterval = 8,
             stopWhen: ((CommandReply) -> Bool)? = nil) async -> Outcome {
        defer { activity = nil }
        let deadline = Date().addingTimeInterval(Self.busyWait)
        var attempts = [String]()
        var round = 0
        while true {
            round += 1
            var o = await attemptOnce(systemID: systemID, commands: commands, mode: mode, timeout: timeout,
                                      stopWhen: stopWhen, round: round)
            attempts += o.attempts
            o.attempts = attempts
            for a in o.attempts { print("PicoConnector: \(commands.first ?? "") -> \(a)") }
            fflush(stdout)
            guard o.sawBusy, o.result.isConnectionFailure else { return o.outcome(attempts) }
            if Date() >= deadline {
                attempts.append("Gave up: the Pico was busy for \(Int(Self.busyWait)) s")
                var r = o.result
                r.failure = .picoBusy(Int(Self.busyWait))
                return Outcome(result: r, attempts: attempts)
            }
            activity = "Pico busy with another client, waiting..."
            try? await Task.sleep(for: .seconds(1))
        }
    }

    private struct Attempt {
        var result: BatchResult
        var attempts: [String] = []
        /// The shell answered on no link because another client had it.
        var sawBusy = false
        func outcome(_ all: [String]) -> Outcome { Outcome(result: result, attempts: all) }
    }

    /// One pass of the auto rule. Nothing is retried here once a command has been written.
    private func attemptOnce(systemID: UUID, commands: [String], mode: LinkMode, timeout: TimeInterval,
                             stopWhen: ((CommandReply) -> Bool)?, round: Int) async -> Attempt {
        guard let system = store.system(systemID) else {
            return Attempt(result: BatchResult(failure: .connectFailed("unknown system")))
        }
        let tag = round > 1 ? " (round \(round))" : ""
        var attempts = [String]()
        var last: BatchResult?

        let bleUsable = system.bleID != nil && central.state == .poweredOn
        let bleRecentlyFailed = bleFailedAt[systemID].map { Date().timeIntervalSince($0) < Self.bleRetryAfter } ?? false
        let tryBLE: Bool
        switch mode {
        case .bluetooth: tryBLE = true
        case .wifi: tryBLE = false
        case .auto: tryBLE = bleUsable && !bleRecentlyFailed
        }
        if mode == .auto, bleUsable, bleRecentlyFailed, round == 1 {
            attempts.append("Bluetooth skipped: it failed less than \(Int(Self.bleRetryAfter)) s ago")
        }

        if mode == .auto, copying(systemID),
           let r = await overWifi(systemID: systemID, commands: commands, timeout: timeout, stopWhen: stopWhen,
                                  round: round, tag: tag, attempts: &attempts),
           !r.result.isConnectionFailure || r.sawBusy || !tryBLE {
            return r
        }

        if tryBLE {
            guard let bleID = system.bleID else {
                return Attempt(result: BatchResult(link: .bluetooth,
                                                   failure: .connectFailed("this system has not been seen over Bluetooth")),
                               attempts: attempts)
            }
            for attempt in 1...Self.bleConnectTries {
                activity = round > 1 ? "Pico busy, trying Bluetooth again..." : "Bluetooth, try \(attempt)..."
                let r = await BLELink(picoID: bleID, central: central).run(commands, timeout: timeout, stopWhen: stopWhen)
                last = r
                if !r.isConnectionFailure {
                    bleFailedAt[systemID] = nil
                    attempts.append("Bluetooth\(tag): \(r.failure == nil ? "ok" : "failed after sending")")
                    store.learn(systemID, from: r)
                    return Attempt(result: r, attempts: attempts)
                }
                if r.isPicoBusy {
                    // Bluetooth works; the shell is taken (a telnet client has it). Telnet would be busy too.
                    attempts.append("Bluetooth\(tag): connected, the Pico is busy with another client")
                    bleFailedAt[systemID] = nil
                    return Attempt(result: r, attempts: attempts, sawBusy: true)
                }
                attempts.append("Bluetooth try \(attempt)\(tag): \(r.failure!.description)")
                if case .bluetoothUnavailable = r.failure { break }
                if mode == .auto, r.noAnswer, !(store.system(systemID)?.telnetHosts.isEmpty ?? true) { break }
                if attempt < Self.bleConnectTries { try? await Task.sleep(for: .milliseconds(500)) }
            }
            if mode == .bluetooth { return Attempt(result: last!, attempts: attempts) }
            bleFailedAt[systemID] = Date()
        }

        guard let w = await overWifi(systemID: systemID, commands: commands, timeout: timeout, stopWhen: stopWhen,
                                     round: round, tag: tag, attempts: &attempts) else {
            attempts.append("WiFi: no address or hostname known yet")
            return Attempt(result: last ?? BatchResult(link: .wifi, failure: .noAddress), attempts: attempts)
        }
        // neither answers: the next batch may try Bluetooth again
        if w.result.isConnectionFailure, !w.sawBusy { bleFailedAt[systemID] = nil }
        return w
    }

    /// Nil: no address known.
    private func overWifi(systemID: UUID, commands: [String], timeout: TimeInterval, stopWhen: ((CommandReply) -> Bool)?,
                          round: Int, tag: String, attempts: inout [String]) async -> Attempt? {
        let hosts = store.system(systemID)?.telnetHosts ?? []
        if hosts.isEmpty { return nil }
        var last: BatchResult?
        var sawBusy = false
        for host in hosts {
            activity = round > 1 ? "Pico busy, trying WiFi again..." : "WiFi, \(host)..."
            let r = await TelnetLink(host: host).run(commands, timeout: timeout, stopWhen: stopWhen)
            last = r
            if !r.isConnectionFailure {
                attempts.append("WiFi \(host)\(tag): \(r.failure == nil ? "ok" : "failed after sending")")
                store.learn(systemID, from: r)
                return Attempt(result: r, attempts: attempts)
            }
            attempts.append("WiFi \(host)\(tag): \(r.failure!.description)")
            // Accepted but no banner, or refused: another client has the Pico's one telnet session.
            if r.isPicoBusy || TelnetLink.isRefused(r.failure) { sawBusy = true; break }
        }
        return Attempt(result: last!, attempts: attempts, sawBusy: sawBusy)
    }
}
