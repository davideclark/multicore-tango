import SwiftUI

/// A game's controller mapping (the 10" screen's and the web launcher's Controls page): each PS4 button on each Amiga
/// port can be an Amiga key or a joystick action. Every change is saved on the Pico at once.
struct ControlsView: View {
    @Environment(PicoConnector.self) private var connector
    let systemID: UUID
    let title: CatalogTitle

    @State private var state: PadMap.State?
    @State private var port = "2"
    @State private var picking: PickTarget?
    @State private var busy: String?
    @State private var problem: String?
    @State private var confirmClearAll = false

    struct PickTarget: Identifiable { let input: String; let name: String; var id: String { input } }

    private var shell: ConnectorShell { ConnectorShell(connector: connector, systemID: systemID) }
    private var ref: String? { PadMap.titleRef(title) }

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 14) {
                HStack(spacing: 8) {
                    Button("Port 2 (joystick)") { port = "2" }
                        .buttonStyle(AmigaButtonStyle(on: port == "2", compact: true))
                    Button("Port 1 (mouse port)") { port = "1" }
                        .buttonStyle(AmigaButtonStyle(on: port == "1", compact: true))
                }
                content
            }
            .padding(16)
        }
        .amigaPage("Controls: \(title.title)")
        .navigationBarTitleDisplayMode(.inline)
        .task { await reload() }
        .refreshable { await reload() }
        .sheet(item: $picking) { p in
            KeyPicker(inputName: p.name, port: port, current: state?.map[port]?[p.input],
                      unmapped: PadMap.defaults[p.input] ?? "nothing") { target in
                picking = nil
                Task { await set(p.input, target) }
            }
            .presentationDetents([.large])
        }
        .confirmationDialog("Clear this game's whole mapping (both ports)?", isPresented: $confirmClearAll,
                            titleVisibility: .visible) {
            Button("Clear all", role: .destructive) { Task { await clearAll() } }
        }
    }

    @ViewBuilder
    private var content: some View {
        if ref == nil {
            Text("This title has no card entry number, so it cannot have a mapping.").foregroundStyle(Theme.dim)
        } else if let state {
            if !state.supported {
                Text("This system's Pico has no pad mappings yet: it needs firmware ble2b36 or later.")
                    .foregroundStyle(Theme.dim)
            } else if let e = state.error {
                Text("Cannot read the mapping: \(e)").foregroundStyle(Theme.warn)
            } else {
                Text(state.live ? "This game is the one running: changes work straight away."
                                : "Saved for this game on the Amiga's card: they work the next time you Play it.")
                    .font(.callout).foregroundStyle(Theme.text)
                Text("Options opens the menu and the right stick is the mouse: those two stay as they are."
                     + (state.stick ? " Until a left-stick direction is mapped, the D-pad's mappings work from the stick too." : ""))
                    .font(.caption).foregroundStyle(Theme.dim)
                let map = state.map[port] ?? [:]
                LazyVGrid(columns: [GridItem(.adaptive(minimum: 150), spacing: 10)], spacing: 10) {
                    ForEach(PadMap.inputs(stick: state.stick), id: \.id) { input in
                        let v = map[input.id]
                        Button { picking = PickTarget(input: input.id, name: input.name) } label: {
                            VStack(alignment: .leading, spacing: 4) {
                                Text(input.name).font(.headline)
                                Text(v.map(PadMap.targetName) ?? (PadMap.defaults[input.id] ?? "nothing"))
                                    .font(.caption)
                                    .foregroundStyle(v == nil ? Theme.dim : Theme.accent)
                                    .lineLimit(1)
                            }
                            .frame(maxWidth: .infinity, alignment: .leading)
                            .padding(10)
                            .background(Theme.button, in: RoundedRectangle(cornerRadius: 12))
                            .overlay(RoundedRectangle(cornerRadius: 12)
                                .stroke(v == nil ? Theme.text.opacity(0.5) : Theme.accent, lineWidth: v == nil ? 1 : 2))
                            .foregroundStyle(Theme.text)
                        }
                        .buttonStyle(.plain)
                        .disabled(busy != nil)
                    }
                }
                Text("Tap a button to map it to a key or a joystick action.").font(.caption).foregroundStyle(Theme.dim)
                if let busy {
                    HStack(spacing: 8) { ProgressView().tint(Theme.accent); Text(busy).foregroundStyle(Theme.text) }
                }
                if let problem { Text(problem).foregroundStyle(Theme.warn) }
                Button("Clear all (both ports)") { confirmClearAll = true }
                    .buttonStyle(.amigaCompact)
                    .disabled(busy != nil || state.count == 0)
            }
        } else {
            HStack(spacing: 8) { ProgressView().tint(Theme.accent); Text("Reading the mapping...").foregroundStyle(Theme.text) }
        }
    }

    private func reload() async {
        guard let ref else { return }
        problem = nil
        state = await PadMap.show(ref, on: shell)
    }

    private func set(_ input: String, _ target: String?) async {
        guard let ref else { return }
        busy = "Saving..."
        problem = await PadMap.set(ref, port: port, input: input, target: target, on: shell)
        state = await PadMap.show(ref, on: shell)   // what the Pico now has
        busy = nil
    }

    private func clearAll() async {
        guard let ref else { return }
        busy = "Clearing..."
        problem = await PadMap.clearAll(ref, on: shell)
        state = await PadMap.show(ref, on: shell)
        busy = nil
    }
}

/// Choosing what one button does: a joystick action, an Amiga key (laid out as the keyboard), or nothing.
/// `choose(nil)` clears the mapping; dismissing the sheet changes nothing.
struct KeyPicker: View {
    let inputName: String
    let port: String
    let current: String?
    let unmapped: String
    var actions = PadMap.joyActions
    var keysOf = "Amiga keys"
    var rows = PadMap.keyRows
    /// "on port 2" when nil.
    var place: String?
    let choose: (String?) -> Void
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        NavigationStack {
            ScrollView {
                VStack(alignment: .leading, spacing: 14) {
                    Text("Joystick").font(.caption.weight(.bold)).foregroundStyle(Theme.dim)
                    LazyVGrid(columns: [GridItem(.adaptive(minimum: 90), spacing: 8)], spacing: 8) {
                        ForEach(actions, id: \.id) { a in
                            Button(a.name) { choose(a.id) }
                                .buttonStyle(AmigaButtonStyle(primary: current == a.id, compact: true))
                        }
                    }
                    Button(current == nil ? "Not mapped (\(unmapped))" : "Clear (back to \(unmapped))") { choose(nil) }
                        .buttonStyle(.amigaCompact)
                        .disabled(current == nil)

                    Text(keysOf).font(.caption.weight(.bold)).foregroundStyle(Theme.dim)
                    ForEach(Array(rows.enumerated()), id: \.offset) { _, row in
                        // each row scrolls sideways on a narrow phone, as a keyboard row
                        ScrollView(.horizontal, showsIndicators: false) {
                            HStack(spacing: 6) {
                                ForEach(row, id: \.usage) { k in
                                    Button { choose(k.usage) } label: {
                                        Text(k.name).font(.subheadline.weight(.semibold)).lineLimit(1)
                                            .frame(minWidth: 34 * k.width + 6 * (k.width - 1), minHeight: 40)
                                    }
                                    .buttonStyle(KeyStyle(selected: current == k.usage))
                                }
                            }
                        }
                    }
                }
                .padding(16)
            }
            .amigaPage("\(inputName) \(place ?? "on port \(port)")")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) { Button("Cancel") { dismiss() } }
            }
        }
    }
}

/// An Amiga key: the screens' button look, orange when it is the current choice.
struct KeyStyle: ButtonStyle {
    var selected = false
    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .padding(.horizontal, 6)
            .foregroundStyle(selected ? Theme.bg : Theme.text)
            .background(selected ? Theme.accent : Theme.button, in: RoundedRectangle(cornerRadius: 8))
            .overlay(RoundedRectangle(cornerRadius: 8).stroke(selected ? Theme.accent : Theme.text.opacity(0.7), lineWidth: 1))
            .opacity(configuration.isPressed ? 0.7 : 1)
    }
}
