import SwiftUI

/// A system's title list on this phone: the copy of `Launcher/library/` on the Tang's card, fetched over WiFi (FTP).
struct TitleListView: View {
    @Environment(SystemStore.self) private var store
    let session: SystemSession
    var acorn = false

    var body: some View {
        if acorn { page.keepAcornFresh(session) } else { page.keepListFresh(session) }
    }

    private var page: some View {
        let sync = (acorn ? session.acornSync : session.sync)
        let library = (acorn ? session.acornLibrary : session.library)
        let host = store.system(session.systemID)?.telnetHosts.first
        return List {
            Section {
                LabeledContent("From", value: host ?? "no WiFi address known")
                LabeledContent("Version", value: sync.hasCopy ? "\(sync.version)" : "none yet")
                LabeledContent("Titles", value: SyncText.count(library.sections.values.reduce(0) { $0 + $1.count }))
                LabeledContent("Machines") {
                    Text(library.system.profiles.isEmpty ? "none defined" : library.system.profiles.joined(separator: ", "))
                        .foregroundStyle(library.system.profiles.isEmpty && sync.hasCopy ? Theme.warn : Theme.text)
                }
                HStack {
                    if sync.isActive {
                        Button("Stop", role: .destructive) { sync.stop() }
                    } else {
                        Button(sync.actionLabel) {
                            guard let host else { return }
                            Task { await sync.sync(host: host) }
                        }
                        .disabled(host == nil)
                        Spacer()
                        Button("Clear copy", role: .destructive) {
                            sync.clearCopy()
                            Task { await library.reloadIfChanged() }
                        }
                    }
                }
                .buttonStyle(.bordered)
            } footer: {
                Text("The Pico keeps the one list on the Tang's card; every screen, phone and the web launcher keeps a copy and checks it every 15 s. Needs WiFi: the phone and the system on the same network.")
            }

            if sync.state != .idle || !sync.log.isEmpty {
                Section("Progress") {
                    TimelineView(.periodic(from: .now, by: 1)) { _ in
                        SyncStatusView(sync: sync)
                    }
                    if sync.filesTotal > 0 {
                        LabeledContent("Files", value: "\(sync.filesDone) of \(sync.filesTotal)")
                    }
                    if let c = sync.current {
                        Text(c).font(.caption.monospaced()).foregroundStyle(.secondary)
                    }
                }
                Section("Log") {
                    ReplyText(lines: sync.log)
                }
            }
        }
        .amigaPage("Title list")
        .navigationBarTitleDisplayMode(.inline)
    }
}
