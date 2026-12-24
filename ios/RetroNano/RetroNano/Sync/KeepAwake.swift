import UIKit

/// While anything is copying (a sync, an Add, new pictures), the phone does not lock itself: iOS stops an app when it
/// locks, and FTP has no background transfer (as Android keeps its screen on). A lock by hand still stops it.
@MainActor
enum KeepAwake {
    private static var holders = Set<AnyHashable>()

    static func set(_ who: AnyHashable, _ on: Bool) {
        if on { holders.insert(who) } else { holders.remove(who) }
        UIApplication.shared.isIdleTimerDisabled = !holders.isEmpty
    }

    /// Runs `body` with the phone kept awake.
    static func during<T>(_ body: () async throws -> T) async rethrows -> T {
        let token = UUID()
        set(token, true)
        defer { set(token, false) }
        return try await body()
    }
}
