import CoreBluetooth
import SwiftUI

/// The systems: those seen over Bluetooth now, and those saved before (reachable over WiFi when out of Bluetooth range).
struct ScanView: View {
    @Environment(BLECentral.self) private var central
    @Environment(SystemStore.self) private var store
    @State private var path = NavigationPath()   // any page: system, section, title...

    var body: some View {
        NavigationStack(path: $path) {
            List {
                if central.state != .poweredOn {
                    Section {
                        Label(BLELink.describe(central.state), systemImage: "exclamationmark.triangle")
                            .foregroundStyle(.secondary)
                    }
                }
                Section {
                    if central.picos.isEmpty {
                        HStack(spacing: 12) {
                            if central.isScanning { ProgressView() }
                            Text(central.isScanning ? "Looking for systems..." : "Not scanning")
                                .foregroundStyle(.secondary)
                        }
                    }
                    ForEach(central.sortedPicos) { pico in
                        Button {
                            let s = store.remember(bleID: pico.id, name: pico.name)
                            path.append(s.id)
                        } label: {
                            PicoRow(pico: pico, saved: store.match(bleID: pico.id, name: pico.name))
                        }
                        .tint(Theme.text)
                        .listRowBackground(Theme.rowA)
                    }
                } header: {
                    Text("In Bluetooth range")
                }

                let others = savedOutOfRange
                if !others.isEmpty {
                    Section {
                        ForEach(others) { s in
                            NavigationLink(value: s.id) { SavedRow(system: s) }
                                .listRowBackground(Theme.rowB)
                        }
                        .onDelete { idx in idx.map { others[$0].id }.forEach(store.forget) }
                    } header: {
                        Text("Saved systems")
                    } footer: {
                        Text("Not seen over Bluetooth now; they can still be reached over WiFi.")
                    }
                }
            }
            .amigaPage("Multicore")
            .navigationDestination(for: UUID.self) { id in
                MachineView(systemID: id)
            }
            .navigationDestination(for: BoardPage.self) { page in
                switch page {
                case .amiga(let id): SystemHomeView(systemID: id)
                }
            }
        }
        .onAppear {
            central.startScan()
            #if DEBUG
            // Screenshots in the simulator: -RNOpen <saved system id> [-RNSection <id>] [-RNTitle <section/key>]
            let d = UserDefaults.standard
            if path.isEmpty, let s = d.string(forKey: "RNOpen"), let id = UUID(uuidString: s) {
                path.append(id)
                let lib = SystemSession.of(id).library
                // one page at a time, as a person taps: each page has appeared before the next opens
                Task { @MainActor in
                    await lib.reloadIfChanged()
                    try? await Task.sleep(for: .milliseconds(800))
                    path.append(BoardPage.amiga(id))
                    try? await Task.sleep(for: .milliseconds(800))
                    if let sec = d.string(forKey: "RNSection"), let x = lib.index?.sections.first(where: { $0.id == sec }) {
                        path.append(x)
                    }
                    DispatchQueue.main.asyncAfter(deadline: .now() + 0.8) {
                        if let t = d.string(forKey: "RNTitle"),
                           let x = lib.index?.sections.flatMap({ lib.titles($0.id) }).first(where: { $0.id == t }) {
                            path.append(x)
                        }
                    }
                }
            }
            #endif
        }
    }

    private var savedOutOfRange: [SavedSystem] {
        store.systems.filter { s in
            !central.picos.values.contains { p in
                p.id == s.bleID || (p.name.map { $0.caseInsensitiveCompare(s.name) == .orderedSame } ?? false)
            }
        }
        .sorted { $0.name.localizedCaseInsensitiveCompare($1.name) == .orderedAscending }
    }
}

struct PicoRow: View {
    let pico: DiscoveredPico
    let saved: SavedSystem?

    var body: some View {
        HStack {
            VStack(alignment: .leading, spacing: 2) {
                Text(pico.name ?? "Unknown name")
                    .font(.headline)
                Text(namedText)
                    .font(.caption)
                    .foregroundStyle(pico.isNamed == false ? Theme.accent : Theme.dim)
                if let saved, let wifi = saved.telnetHosts.first {
                    Text("WiFi: \(wifi)").font(.caption).foregroundStyle(Theme.dim)
                }
            }
            Spacer()
            SignalView(rssi: pico.rssi)
            Image(systemName: "chevron.right").font(.caption).foregroundStyle(.tertiary)
        }
        .contentShape(Rectangle())
    }

    private var namedText: String {
        switch pico.isNamed {
        case true?: return "Named system"
        case false?: return "New system (not set up)"
        case nil: return "Named? not advertised"
        }
    }
}

struct SavedRow: View {
    let system: SavedSystem

    var body: some View {
        VStack(alignment: .leading, spacing: 2) {
            Text(system.name).font(.headline)
            Text(system.telnetHosts.first.map { "WiFi: \($0)" } ?? "No WiFi address known")
                .font(.caption).foregroundStyle(Theme.dim)
        }
    }
}

struct SignalView: View {
    let rssi: Int

    var body: some View {
        HStack(spacing: 6) {
            Image(systemName: "cellularbars", variableValue: level)
            Text("\(rssi) dBm")
                .font(.caption.monospacedDigit())
                .foregroundStyle(.secondary)
        }
        .accessibilityLabel("Signal \(rssi) dBm")
    }

    /// -50 dBm or better = full, -95 or worse = empty.
    private var level: Double {
        min(1, max(0, Double(rssi + 95) / 45))
    }
}
