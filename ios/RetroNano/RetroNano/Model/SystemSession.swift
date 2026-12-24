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
    /// New WHDLoad game / Add WHDLoad version: one install at a time, kept here while its page is closed.
    let whdPack = WhdPackJob()

    private init(systemID: UUID) {
        self.systemID = systemID
        library = Library(systemID: systemID)
        sync = LibrarySync(systemID: systemID)
        favourites = Favourites(systemID: systemID)
    }

    private static var all: [UUID: SystemSession] = [:]

    static func of(_ id: UUID) -> SystemSession {
        if let s = all[id] { return s }
        let s = SystemSession(systemID: id)
        all[id] = s
        return s
    }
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
