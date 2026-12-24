import Observation
import SwiftUI

/// One system's objects, kept while the app runs so a sync carries on while the user moves between pages (and two
/// copies of the same sync never run side by side), as Android's SystemSession.
@MainActor
@Observable
final class SystemSession {
    let systemID: UUID
    let library: Library
    /// This phone's copy of the system's title list (docs/master-title-list-design-2026-12-07.md).
    let sync: LibrarySync
    let drives = DriveState()
    let favourites: Favourites
    /// What the board runs, and changing it.
    let board: Board
    /// New WHDLoad game / Add WHDLoad version: one install at a time, kept here while its page is closed.
    let whdPack = WhdPackJob()
    /// The Acorn list beside the Amiga's (docs/card-format-acorn.md), and this phone's changes to it.
    let acornLibrary: Library
    let acornSync: LibrarySync
    let acornChanges: AcornChanges
    /// The C64's games and pictures (docs/card-format-c64.md).
    let c64: C64Library
    /// Each section's filters and letter, kept while its list is closed (as Android's saved page state).
    var listChoices: [String: ListChoice] = [:]

    struct ListChoice: Equatable {
        var favOnly = false
        var testedOnly = false
        var letter: String?
    }

    private init(systemID: UUID, connector: PicoConnector) {
        self.systemID = systemID
        let board = Board(connector: connector, systemID: systemID)
        self.board = board
        library = Library(systemID: systemID)
        sync = LibrarySync(systemID: systemID, allowed: { SystemSession.mayRead(board.now) })
        favourites = Favourites(systemID: systemID)
        acornLibrary = Library(systemID: systemID, acorn: true)
        acornSync = LibrarySync(systemID: systemID, folder: TitleList.acornRemote, allowed: { SystemSession.mayRead(board.now) })
        c64 = C64Library(root: systemCacheRoot(systemID: systemID, remoteRoot: "Launcher/c64"))
        acornChanges = AcornChanges(file: systemCacheRoot(systemID: systemID, remoteRoot: "").appendingPathComponent("acorn-changes.json"),
                                    library: acornLibrary, sync: acornSync, board: board,
                                    host: { connector.store.system(systemID)?.telnetHosts.first })
    }

    /// The card may be read now: not while an Acorn runs that a read would restart.
    nonisolated static func mayRead(_ now: Cores.Now?) -> Bool {
        guard let now, let running = now.running else { return true }
        return !Cores.acorn.contains(running) || now.shares
    }
    var wifiHost: String? { Self.connector.store.system(systemID)?.telnetHosts.first }
    var mayRead: Bool { Self.mayRead(board.now) }

    private static var all: [UUID: SystemSession] = [:]
    /// Set once by the app: every session's board talks through it.
    static var connector: PicoConnector!

    static func of(_ id: UUID) -> SystemSession {
        if let s = all[id] { return s }
        let s = SystemSession(systemID: id, connector: connector)
        all[id] = s
        return s
    }

    /// Any copy from the card running for this system (the connector then uses WiFi first).
    static func copying(_ id: UUID) -> Bool { all[id].map { $0.sync.isActive || $0.acornSync.isActive } == true }
}

/// While a page is open: the title list checked every 15 s (a change made on any device shows within seconds), and
/// the page's lists read again when the copy changes or pictures arrive (Android's KeepListFresh).
struct KeepListFresh: ViewModifier {
    @Environment(SystemStore.self) private var store
    let session: SystemSession

    func body(content: Content) -> some View {
        content
            .task(id: session.sync.version) { await session.library.reloadIfChanged() }
            .task(id: session.sync.picturesGeneration) {
                session.library.picturesArrived()
                await session.library.reloadIfChanged()
            }
            .task(id: session.systemID) {
                while !Task.isCancelled {
                    if let host = store.system(session.systemID)?.telnetHosts.first { session.sync.check(host: host) }
                    try? await Task.sleep(for: .seconds(5))
                }
            }
    }
}

extension View {
    func keepListFresh(_ session: SystemSession) -> some View { modifier(KeepListFresh(session: session)) }
}
