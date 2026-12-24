import SwiftUI
import UIKit

/// The pages the first page opens. By value, as the sections and titles below them: a page opened with a view link is not
/// in the stack's path, and a value link on it (Games) then goes nowhere.
enum BoardPage: Hashable {
    case amiga(UUID)
    case acorn(UUID)
    case acornSection(UUID, CatalogIndex.Section)
    case acornTitle(UUID, CatalogTitle)
    case acornControls(UUID, CatalogTitle)
    case acornList(UUID)
    case acornAddDisk(UUID)
    case c64(UUID)
    case c64Title(UUID, String)
    case c64Add(UUID)

    @MainActor @ViewBuilder
    var view: some View {
        switch self {
        case .amiga(let id): SystemHomeView(systemID: id)
        case .acorn(let id): AcornHomeView(systemID: id)
        case .acornSection(let id, let s): AcornSectionView(systemID: id, section: s)
        case .acornTitle(let id, let t): AcornTitleView(systemID: id, title: t)
        case .acornControls(let id, let t): AcornControlsView(systemID: id, title: t)
        case .acornList(let id): TitleListView(session: SystemSession.of(id), acorn: true)
        case .acornAddDisk(let id): AcornAddDiskView(systemID: id)
        case .c64(let id): C64HomeView(systemID: id)
        case .c64Title(let id, let key): C64TitleView(systemID: id, key: key)
        case .c64Add(let id): C64AddView(systemID: id)
        }
    }
}

/// A board's first page (the web launcher's): which machine to use, what runs now, and updates from the stick in the
/// board (Android's MachineScreen).
struct MachineView: View {
    @Environment(SystemStore.self) private var store
    @Environment(PicoConnector.self) private var connector
    let systemID: UUID

    @State private var session: SystemSession
    @State private var busy = false
    @State private var update: UpdateInfo?

    private var board: Board { session.board }

    init(systemID: UUID) {
        self.systemID = systemID
        _session = State(initialValue: SystemSession.of(systemID))
    }

    var body: some View {
        let system = store.system(systemID)
        let now = board.now
        ScrollView {
            VStack(alignment: .leading, spacing: 14) {
                if let step = board.step {
                    busyRow(step)
                } else if let running = now?.running {
                    Text("Running now: \(Cores.name(running))").foregroundStyle(Theme.dim)
                } else if let error = now?.error {
                    Text(error).foregroundStyle(Theme.warn)
                } else {
                    busyRow(connector.activity ?? "Asking the board...")
                }
                NavigationLink(value: BoardPage.amiga(systemID)) {
                    MachineTile(color: Theme.rgb(0, 0x55, 0xAA), logo: Image("logo_amiga"), name: "Amiga", about: "Games, demos, Workbench")
                }
                .buttonStyle(.plain)
                if now?.onlyAmiga != true {
                    NavigationLink(value: BoardPage.acorn(systemID)) {
                        MachineTile(color: Theme.rgb(0x1F, 0x8F, 0x50), logo: Self.acornLogo, name: "Acorn",
                                    about: "BBC Micro, Master, Electron, Atom")
                    }
                    .buttonStyle(.plain)
                    NavigationLink(value: BoardPage.c64(systemID)) {
                        MachineTile(color: Theme.rgb(0x6A, 0x45, 0xC0), logo: Image("logo_c64"), name: "Commodore 64",
                                    about: "Cartridges and disks")
                    }
                    .buttonStyle(.plain)
                }
                if let u = update {
                    Panel(title: "Updates") {
                        Text(u.text).font(.caption).foregroundStyle(Theme.dim)
                        if let n = u.offered {
                            Button("Start update \(n)") { startUpdate(n) }
                                .buttonStyle(.amigaCompact)
                                .disabled(busy)
                        }
                    }
                }
            }
            .padding(16)
        }
        .amigaPage(system?.name ?? "System")
        .navigationBarTitleDisplayMode(.inline)
        // every time the page opens: the board's address may have changed, and another launcher may have changed the machine
        .task(id: systemID) {
            let r = await connector.run(systemID: systemID, commands: ["name", "wifi status", "machine", "update"]).result
            if let m = r.replies.first(where: { $0.command == "machine" }) { board.learn(Cores.parse(m.lines)) }
            else { await board.refresh() }
            if let u = r.replies.first(where: { $0.command == "update" }) { update = UpdateInfo.parse(u.lines) }
        }
    }

    private func busyRow(_ text: String) -> some View {
        HStack(spacing: 10) { ProgressView().tint(Theme.text); Text(text).foregroundStyle(Theme.dim) }
    }

    private func startUpdate(_ n: Int) {
        busy = true
        Task {
            let r = await board.run(["update start \(n)"])
            let said = r.replies.first?.lines.joined(separator: " ")
            if said == nil || said!.contains("OK: installing") {
                update = UpdateInfo(text: "Update \(n) is being installed: the board's own screen shows how far it is. Leave the stick in and the power on.", offered: nil)
            } else {
                update = UpdateInfo(text: said!.replacingOccurrences(of: "ERROR: ", with: ""), offered: nil)
            }
            busy = false
        }
    }

    /// The private Acorn logo if this build has it (a file in the bundle, not in git), else the public one.
    static var acornLogo: Image {
        if let path = Bundle.main.path(forResource: "logo_acorn_own", ofType: "png"), let ui = UIImage(contentsOfFile: path) {
            return Image(uiImage: ui)
        }
        return Image("logo_acorn")
    }
}

/// What `update` says: the installed number, and a newer or other one on the stick.
struct UpdateInfo: Equatable {
    var text: String
    var offered: Int?

    static func parse(_ lines: [String]) -> UpdateInfo? {
        func after(_ word: String) -> String? {
            lines.first { $0.hasPrefix("\(word) ") }.map { String($0.drop { $0 != " " }).trimmingCharacters(in: .whitespaces) }
        }
        guard let installed = after("installed").flatMap({ Int($0) }) else { return nil }
        let release = after("release").flatMap { Int($0) }
        let have = installed > 0 ? "Update \(installed) is installed." : "No update installed yet."
        let stick = lines.first { $0.hasPrefix("ERROR:") && !$0.contains("no stick") && !$0.contains("no update file") }
            .map { String($0.dropFirst("ERROR:".count)).trimmingCharacters(in: .whitespaces) }
        if let release, release != installed {
            return UpdateInfo(text: "\(have) On the stick: update \(release)" + (after("text").map { ", \($0)" } ?? ""), offered: release)
        }
        if let stick { return UpdateInfo(text: "\(have) The stick: \(stick)", offered: nil) }
        return UpdateInfo(text: have, offered: nil)
    }
}

private struct MachineTile: View {
    let color: Color
    let logo: Image
    let name: String
    let about: String

    var body: some View {
        VStack(spacing: 8) {
            logo.resizable().scaledToFit().frame(maxWidth: .infinity).frame(height: 92)
                .accessibilityLabel(name)
            Text(about).font(.system(size: 15, weight: .medium)).foregroundStyle(Theme.text)
        }
        .padding(14)
        .frame(maxWidth: .infinity)
        .background(color, in: RoundedRectangle(cornerRadius: 18))
        .overlay(RoundedRectangle(cornerRadius: 18).stroke(Theme.text, lineWidth: 3))
        .contentShape(RoundedRectangle(cornerRadius: 18))
    }
}
