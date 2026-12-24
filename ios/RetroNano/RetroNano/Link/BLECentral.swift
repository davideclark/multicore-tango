import CoreBluetooth
import Foundation
import Observation

/// The Pico's Bluetooth shell service (Nordic UART style), as in the Pico's `rp2040/ble_link.c`.
enum PicoBLE {
    static let service = CBUUID(string: "6E400001-B5A3-F393-E0A9-E50E24DCCA9E")
    /// Phone -> Pico, write without response.
    static let rx = CBUUID(string: "6E400002-B5A3-F393-E0A9-E50E24DCCA9E")
    /// Pico -> phone, notify.
    static let tx = CBUUID(string: "6E400003-B5A3-F393-E0A9-E50E24DCCA9E")
}

/// A Pico seen in a scan.
struct DiscoveredPico: Identifiable, Equatable {
    /// CoreBluetooth's per-phone identifier for the Pico (iOS does not show Bluetooth addresses).
    let id: UUID
    /// The system name from the scan response, if it has arrived.
    var name: String?
    /// Bit 0 of the manufacturer data flags (`FF FF 'T' <flags>`); nil when no such data was seen.
    var isNamed: Bool?
    var rssi: Int
    var lastSeen: Date
}

/// Owns the one CBCentralManager: scans for Picos and connects for `BLELink`.
@MainActor
@Observable
final class BLECentral: NSObject {
    private(set) var state: CBManagerState = .unknown
    private(set) var picos: [UUID: DiscoveredPico] = [:]
    private(set) var isScanning = false

    @ObservationIgnored private var manager: CBCentralManager!
    @ObservationIgnored private var peripherals: [UUID: CBPeripheral] = [:]
    @ObservationIgnored private var wantScan = false
    @ObservationIgnored private var pruneTimer: Timer?
    /// The link waiting for connect/disconnect events of each peripheral.
    @ObservationIgnored private var listeners: [UUID: BLELink] = [:]

    /// Picos not heard from for this long drop out of the list.
    static let forgetAfter: TimeInterval = 10

    override init() {
        super.init()
        manager = CBCentralManager(delegate: self, queue: .main)
    }

    var sortedPicos: [DiscoveredPico] {
        picos.values.sorted { ($0.name ?? "~") .localizedCaseInsensitiveCompare($1.name ?? "~") == .orderedAscending }
    }

    func startScan() {
        wantScan = true
        guard state == .poweredOn, !manager.isScanning else { return }
        // Duplicates on, so the signal strength and the name (from the scan response) keep updating.
        manager.scanForPeripherals(withServices: [PicoBLE.service],
                                   options: [CBCentralManagerScanOptionAllowDuplicatesKey: true])
        isScanning = true
        pruneTimer?.invalidate()
        pruneTimer = Timer.scheduledTimer(withTimeInterval: 2, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated { self?.prune() }
        }
    }

    func stopScan() {
        wantScan = false
        pauseScan()
    }

    /// Stop the radio scan without forgetting that the app wants one (used during a session).
    func pauseScan() {
        if manager.isScanning { manager.stopScan() }
        isScanning = false
        pruneTimer?.invalidate()
        pruneTimer = nil
    }

    func resumeScan() {
        if wantScan { startScan() }
    }

    func peripheral(for id: UUID) -> CBPeripheral? {
        peripherals[id] ?? manager.retrievePeripherals(withIdentifiers: [id]).first
    }

    func connect(_ p: CBPeripheral, for link: BLELink) {
        listeners[p.identifier] = link
        manager.connect(p, options: nil)
    }

    func cancel(_ p: CBPeripheral) {
        manager.cancelPeripheralConnection(p)
    }

    func release(_ p: CBPeripheral) {
        listeners[p.identifier] = nil
    }

    private func prune() {
        let cutoff = Date().addingTimeInterval(-Self.forgetAfter)
        for (id, p) in picos where p.lastSeen < cutoff { picos[id] = nil }
    }

    /// `FF FF 'T' <flags>`: company 0xFFFF, the byte 'T', then flags (bit 0 = named).
    nonisolated static func namedFlag(_ data: Data?) -> Bool? {
        guard let d = data, d.count >= 4 else { return nil }
        let b = [UInt8](d)
        guard b[0] == 0xFF, b[1] == 0xFF, b[2] == UInt8(ascii: "T") else { return nil }
        return b[3] & 0x01 != 0
    }
}

extension BLECentral: CBCentralManagerDelegate {
    nonisolated func centralManagerDidUpdateState(_ central: CBCentralManager) {
        MainActor.assumeIsolated {
            state = central.state
            if state == .poweredOn { resumeScan() } else { isScanning = false }
        }
    }

    nonisolated func centralManager(_ central: CBCentralManager, didDiscover peripheral: CBPeripheral,
                                    advertisementData: [String: Any], rssi RSSI: NSNumber) {
        MainActor.assumeIsolated {
            let id = peripheral.identifier
            peripherals[id] = peripheral
            let rssi = RSSI.intValue
            var p = picos[id] ?? DiscoveredPico(id: id, name: nil, isNamed: nil, rssi: rssi, lastSeen: Date())
            if let n = advertisementData[CBAdvertisementDataLocalNameKey] as? String, !n.isEmpty {
                p.name = n
            } else if p.name == nil, let n = peripheral.name, !n.isEmpty {
                p.name = n
            }
            if let named = Self.namedFlag(advertisementData[CBAdvertisementDataManufacturerDataKey] as? Data) {
                p.isNamed = named
            }
            if rssi != 127 { p.rssi = rssi }   // 127 = not available
            p.lastSeen = Date()
            if picos[id] != p { picos[id] = p }
        }
    }

    nonisolated func centralManager(_ central: CBCentralManager, didConnect peripheral: CBPeripheral) {
        MainActor.assumeIsolated { listeners[peripheral.identifier]?.didConnect() }
    }

    nonisolated func centralManager(_ central: CBCentralManager, didFailToConnect peripheral: CBPeripheral,
                                    error: Error?) {
        MainActor.assumeIsolated {
            listeners[peripheral.identifier]?.didFailToConnect(error?.localizedDescription ?? "unknown error")
        }
    }

    nonisolated func centralManager(_ central: CBCentralManager, didDisconnectPeripheral peripheral: CBPeripheral,
                                    error: Error?) {
        MainActor.assumeIsolated {
            listeners[peripheral.identifier]?.didDisconnect(error?.localizedDescription)
        }
    }
}
