import SwiftUI

@main
struct RetroNanoApp: App {
    @State private var central: BLECentral
    @State private var store: SystemStore
    @State private var connector: PicoConnector

    init() {
        let central = BLECentral()
        let store = SystemStore()
        _central = State(initialValue: central)
        _store = State(initialValue: store)
        _connector = State(initialValue: PicoConnector(central: central, store: store))
    }

    var body: some Scene {
        WindowGroup {
            ScanView()
                .preferredColorScheme(.dark)   // the screens' look is dark
                .tint(Theme.accent)
                .environment(central)
                .environment(store)
                .environment(connector)
        }
    }
}
