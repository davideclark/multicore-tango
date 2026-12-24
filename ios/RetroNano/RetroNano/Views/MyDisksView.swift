import SwiftUI

/// My disks: the user's writable disks on the card (Saved/), put one in a drive, make a new one, eject.
struct MyDisksView: View {
    @Environment(PicoConnector.self) private var connector
    let systemID: UUID
    let drives: DriveState

    @State private var running: String?
    @State private var lastLog: StepLog?
    @State private var lastAction = ""
    @State private var askName = false
    @State private var newName = ""

    private var shell: ConnectorShell { ConnectorShell(connector: connector, systemID: systemID) }

    var body: some View {
        List {
            Section {
                // the drives the Amiga has now
                Picker("Drive", selection: Binding(get: { drives.selected < drives.count ? drives.selected : 0 },
                                                   set: { drives.selected = $0 })) {
                    ForEach(0..<drives.count, id: \.self) { d in Text("DF\(d)").tag(d) }
                }
                .pickerStyle(.segmented)
                .onChange(of: drives.count) { if drives.selected >= drives.count { drives.selected = 0 } }
                LabeledContent("DF\(drives.selected) now", value: drives.loaded ? drives.describe(drives.selected) : "...")
                HStack {
                    Button("New disk in DF\(drives.selected)...") { newName = ""; askName = true }
                    Spacer()
                    Button("Eject") { Task { await act("Eject") {
                        await Steps.myDisk(new: false, eject: true, drive: drives.selected, name: "", on: shell) } } }
                        .disabled(drives.drives[drives.selected].isEmpty)
                }
                .buttonStyle(.amigaCompact)
                .disabled(running != nil)
                if let running {
                    HStack(spacing: 10) { ProgressView(); Text(connector.activity ?? running).foregroundStyle(Theme.dim) }
                }
                if let lastLog { ResultView(action: lastAction, log: lastLog) }
            } footer: {
                Text("Putting one of your disks in a drive also enables writing, so games can save to it.")
            }
            .listRowBackground(Theme.rowA)

            Section {
                if drives.myDisks.isEmpty {
                    Text(drives.loaded ? "No disks yet." : "Reading...").foregroundStyle(Theme.dim)
                }
                ForEach(drives.myDisks, id: \.self) { n in
                    let here = drives.drives[drives.selected] == "\(Steps.savedDir)/\(n).adf"
                    Button {
                        Task { await act("Insert \(n)") {
                            await Steps.myDisk(new: false, eject: false, drive: drives.selected, name: n, on: shell) } }
                    } label: {
                        HStack {
                            Text(n)
                            Spacer()
                            if here { Text("in DF\(drives.selected)").font(.caption).foregroundStyle(Theme.accent) }
                        }
                    }
                    .disabled(running != nil || here)
                }
                if drives.moreDisks { Text("More on the card than the Pico lists.").font(.caption).foregroundStyle(Theme.dim) }
            } header: {
                Text("My disks")
            } footer: {
                if let e = drives.error { Text(e).foregroundStyle(Theme.warn) }
            }
            .listRowBackground(Theme.rowA)
        }
        .amigaPage("My disks")
        .navigationBarTitleDisplayMode(.inline)
        .refreshable { await drives.refresh(on: shell) }
        .task { await drives.refresh(on: shell) }
        .alert("New disk in DF\(drives.selected)", isPresented: $askName) {
            TextField("Name", text: $newName)
            Button("Make it") {
                let n = newName
                Task { await act("New disk \(n)") {
                    await Steps.myDisk(new: true, eject: false, drive: drives.selected, name: n, on: shell) } }
            }
            Button("Cancel", role: .cancel) {}
        } message: {
            Text("A blank formatted disk, kept on the card. 1-30 characters.")
        }
    }

    private func act(_ name: String, _ body: () async -> StepLog) async {
        running = name
        lastAction = name
        lastLog = nil
        lastLog = await body()
        await drives.refresh(on: shell)
        running = nil
    }
}
