import CoreBluetooth
import Foundation

/// The Pico's shell over Bluetooth LE.
///
/// One `run` = connect, discover, subscribe to TX, wait for the banner's prompt, then for each command write
/// `command\r\n` to RX (without response, chunked to the link's limit) and read TX up to the first prompt, then
/// disconnect. A command is never resent.
@MainActor
final class BLELink: NSObject, PicoLink {
    let picoID: UUID
    private let central: BLECentral

    private var peripheral: CBPeripheral?
    private var rxChar: CBCharacteristic?
    private var txChar: CBCharacteristic?
    private var buffer = Data()
    private var running = false
    private let waiter = StepWaiter()
    /// Set while the step in progress is "read up to the prompt".
    private var waitingForPrompt = false
    /// How many prompts end the reply (a group of commands joined with "\r" gets one each).
    private var promptsWanted = 1
    /// Set while we are the ones disconnecting, so that it is not reported as a dropped link.
    private var disconnecting = false

    /// A normal connect takes about 0.45 s. While another client holds the Pico's one Bluetooth link the Pico does
    /// not advertise and iOS waits; this bounds that wait.
    static let connectTimeout: TimeInterval = 4
    static let setupTimeout: TimeInterval = 5
    static let bannerTimeout: TimeInterval = 3   // the screens' value
    static let disconnectTimeout: TimeInterval = 3

    init(picoID: UUID, central: BLECentral) {
        self.picoID = picoID
        self.central = central
    }

    func run(_ commands: [String], timeout: TimeInterval = 8,
             stopWhen: ((CommandReply) -> Bool)? = nil) async -> BatchResult {
        var result = BatchResult(link: .bluetooth)
        guard !running else { result.failure = .busy; return result }
        running = true
        defer { running = false }

        guard central.state == .poweredOn else {
            result.failure = .bluetoothUnavailable(Self.describe(central.state))
            return result
        }
        guard let p = central.peripheral(for: picoID) else {
            result.failure = .connectFailed("this Pico is not known to the phone any more; scan again")
            return result
        }
        result.target = central.picos[picoID]?.name ?? p.name
        peripheral = p
        p.delegate = self
        buffer.removeAll()
        central.pauseScan()
        defer {
            central.release(p)
            p.delegate = nil
            peripheral = nil
            rxChar = nil
            txChar = nil
            central.resumeScan()
        }

        // Connect and set up. Failures up to here are connection failures (safe to retry).
        let t0 = Date()
        do {
            try await waiter.wait(Self.connectTimeout,
                                  onTimeout: LinkError.connectFailed("no answer within \(Int(Self.connectTimeout)) s (out of range, or another client has the link)", noAnswer: true)) {
                central.connect(p, for: self)
            }
            result.connectTime = Date().timeIntervalSince(t0)
            try await waiter.wait(Self.setupTimeout, onTimeout: LinkError.serviceNotFound) {
                p.discoverServices([PicoBLE.service])
            }
            guard let service = p.services?.first(where: { $0.uuid == PicoBLE.service }) else {
                throw LinkError.serviceNotFound
            }
            try await waiter.wait(Self.setupTimeout, onTimeout: LinkError.serviceNotFound) {
                p.discoverCharacteristics([PicoBLE.rx, PicoBLE.tx], for: service)
            }
            rxChar = service.characteristics?.first { $0.uuid == PicoBLE.rx }
            txChar = service.characteristics?.first { $0.uuid == PicoBLE.tx }
            guard let tx = txChar, rxChar != nil else { throw LinkError.serviceNotFound }
            try await waiter.wait(Self.setupTimeout, onTimeout: LinkError.serviceNotFound) {
                p.setNotifyValue(true, for: tx)
            }
            let banner = try await readToPrompt(Self.bannerTimeout, onTimeout: .noBanner)
            result.banner = ShellReply.lines(banner, command: nil)
        } catch {
            result.failure = (error as? LinkError) ?? .connectFailed(error.localizedDescription)
            await disconnect(p)
            return result
        }

        // Commands: each written once.
        for command in commands {
            if let ms = pauseMilliseconds(command) {
                try? await Task.sleep(for: .milliseconds(ms))
                continue
            }
            let started = Date()
            do {
                buffer.removeAll()   // debug-log lines that came after the last prompt
                try write(command + "\r\n", to: p)
                result.sentAny = true
                let text = try await readToPrompt(timeout, prompts: groupSize(command),
                                                  onTimeout: .noPrompt(command: command, partial: ""))
                result.replies.append(CommandReply(command: command, lines: ShellReply.lines(text, command: command),
                                                   elapsed: Date().timeIntervalSince(started)))
                if let stopWhen, stopWhen(result.replies.last!) { break }
            } catch LinkError.noPrompt(let c, _) {
                let partial = ShellReply.lines(ShellReply.clean(buffer), command: c).joined(separator: " | ")
                result.failure = .noPrompt(command: c, partial: partial)
                break
            } catch {
                result.failure = (error as? LinkError) ?? .disconnected(error.localizedDescription)
                break
            }
        }

        await disconnect(p)
        return result
    }

    /// Waits for the prompt and returns the text before it.
    private func readToPrompt(_ seconds: TimeInterval, prompts: Int = 1, onTimeout: LinkError) async throws -> String {
        promptsWanted = prompts
        waitingForPrompt = true
        defer { waitingForPrompt = false }
        try await waiter.wait(seconds, onTimeout: onTimeout) {
            if ShellReply.beforePrompt(buffer, n: promptsWanted) != nil { waiter.finish(.success(())) }
        }
        return ShellReply.beforePrompt(buffer, n: promptsWanted) ?? ""
    }

    private func write(_ text: String, to p: CBPeripheral) throws {
        guard let rx = rxChar, p.state == .connected else { throw LinkError.disconnected("not connected") }
        let data = Data(text.utf8)
        let chunk = max(20, p.maximumWriteValueLength(for: .withoutResponse))
        var i = 0
        while i < data.count {
            let end = min(i + chunk, data.count)
            p.writeValue(data.subdata(in: i..<end), for: rx, type: .withoutResponse)
            i = end
        }
    }

    private func disconnect(_ p: CBPeripheral) async {
        guard p.state == .connected || p.state == .connecting else { return }
        // a connect that never came up gets no "disconnected" either: waiting for it cost 3 s a try
        guard p.state == .connected else { central.cancel(p); return }
        disconnecting = true
        defer { disconnecting = false }
        try? await waiter.wait(Self.disconnectTimeout, onTimeout: LinkError.disconnected("disconnect timed out")) {
            central.cancel(p)
        }
    }

    // MARK: - Events from BLECentral

    func didConnect() { waiter.finish(.success(())) }

    func didFailToConnect(_ reason: String) { waiter.finish(.failure(LinkError.connectFailed(reason))) }

    func didDisconnect(_ reason: String?) {
        if disconnecting {
            waiter.finish(.success(()))
        } else {
            waiter.finish(.failure(LinkError.disconnected(reason ?? "disconnected")))
        }
    }

    static func describe(_ s: CBManagerState) -> String {
        switch s {
        case .poweredOff: return "Bluetooth is off"
        case .unauthorized: return "TangoLauncher is not allowed to use Bluetooth (Settings > TangoLauncher)"
        case .unsupported: return "this device has no Bluetooth LE"
        case .resetting: return "Bluetooth is restarting"
        case .poweredOn: return "on"
        default: return "not ready yet"
        }
    }
}

extension BLELink: CBPeripheralDelegate {
    private func setupStep(_ error: Error?) {
        if let error { waiter.finish(.failure(LinkError.connectFailed(error.localizedDescription))) }
        else { waiter.finish(.success(())) }
    }

    nonisolated func peripheral(_ peripheral: CBPeripheral, didDiscoverServices error: Error?) {
        MainActor.assumeIsolated { setupStep(error) }
    }

    nonisolated func peripheral(_ peripheral: CBPeripheral, didDiscoverCharacteristicsFor service: CBService,
                                error: Error?) {
        MainActor.assumeIsolated { setupStep(error) }
    }

    nonisolated func peripheral(_ peripheral: CBPeripheral, didUpdateNotificationStateFor characteristic: CBCharacteristic,
                                error: Error?) {
        MainActor.assumeIsolated { setupStep(error) }
    }

    nonisolated func peripheral(_ peripheral: CBPeripheral, didUpdateValueFor characteristic: CBCharacteristic,
                                error: Error?) {
        let value = characteristic.value
        let isTX = characteristic.uuid == PicoBLE.tx
        MainActor.assumeIsolated {
            guard isTX, let value else { return }
            buffer.append(value)
            if waitingForPrompt, ShellReply.beforePrompt(buffer, n: promptsWanted) != nil { waiter.finish(.success(())) }
        }
    }
}
