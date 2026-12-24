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

    private static var background: [AnyHashable: UIBackgroundTaskIdentifier] = [:]

    /// As `set`, and iOS is asked to let the app go on (about 30 s) if it is locked or left meanwhile.
    static func finishing(_ who: AnyHashable, _ on: Bool) {
        set(who, on)
        endBackground(who)
        if on {
            background[who] = UIApplication.shared.beginBackgroundTask(withName: "board job") {
                MainActor.assumeIsolated { endBackground(who) }
            }
        }
    }

    private static func endBackground(_ who: AnyHashable) {
        if let id = background.removeValue(forKey: who), id != .invalid { UIApplication.shared.endBackgroundTask(id) }
    }

    /// Runs `body` with the phone kept awake.
    static func during<T>(_ body: () async throws -> T) async rethrows -> T {
        let token = UUID()
        set(token, true)
        defer { set(token, false) }
        return try await body()
    }
}
