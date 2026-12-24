import SwiftUI

/// The machines every title plays on (as the web launcher's Machines page and Android's): each one's settings from the
/// core's own choices (the Pico's `menu`), saved into system.json on the card for every launcher; copy one as a new
/// machine, remove one no title uses.
struct MachinesView: View {
    @Environment(PicoConnector.self) private var connector
    @Environment(SystemStore.self) private var store
    let session: SystemSession

    @State private var sys: JSONValue?
    @State private var menu: [String: Machines.Option]?
    @State private var menuError: String?
    /// machine -> settings changed here, not saved yet
    @State private var edits: [String: [String: Int]] = [:]
    @State private var busy: String?
    @State private var message: (String, Bool)?
    @State private var copyFrom: String?
    @State private var newName = ""
    @State private var armed: String?

    private var systemID: UUID { session.systemID }
    private var library: Library { session.library }
    private var host: String? { store.system(systemID)?.telnetHosts.first }
    private var writer: TitleListWriter {
        TitleListWriter(shell: ConnectorShell(connector: connector, systemID: systemID, mode: host == nil ? .auto : .wifi),
                        host: host, sync: session.sync)
    }

    private func readSys() -> JSONValue? {
        (try? String(contentsOf: session.sync.url("system.json"), encoding: .utf8)).flatMap { try? JSONValue.parse($0) }
    }

    /// How many titles play on each machine (server.py profile_of).
    private var used: [String: Int] {
        var n = [String: Int]()
        for s in library.index?.sections ?? [] { for t in library.titles(s.id) { n[t.machineName, default: 0] += 1 } }
        return n
    }

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 14) {
                Text("Each title plays on one of these. A change here reaches every launcher (it is kept on the card) and "
                     + "takes effect the next time a title using it is played.")
                    .font(.caption).foregroundStyle(Theme.dim)
                if let busy { BusyLine(text: busy) }
                if let m = message { Text(m.0).font(.callout).foregroundStyle(m.1 ? Theme.warn : Theme.text) }
                if let e = menuError { Text(e).font(.caption).foregroundStyle(Theme.warn) }
                if let s = sys {
                    if let m = menu { machineList(s, m) }
                } else {
                    Text("This phone has no copy of the title list yet.").font(.caption).foregroundStyle(Theme.warn)
                }
            }
            .padding(16)
        }
        .amigaPage("Machines")
        .navigationBarTitleDisplayMode(.inline)
        .task {
            sys = readSys()
            busy = "Reading the core's options..."
            let r = await ConnectorShell(connector: connector, systemID: systemID).run(["menu"], stopWhen: nil)
            let lines = r.replies.first?.lines
            menu = lines.flatMap(Machines.parseMenu)
            if menu == nil {
                menuError = lines == nil ? "Could not read the core's options: \(r.failure?.description ?? "no answer")"
                    : "The Pico's firmware is too old to list the core's options ('menu'): flash ble2b64 or newer."
            }
            busy = nil
        }
        .alert("New machine (a copy of \(copyFrom ?? ""))",
               isPresented: Binding(get: { copyFrom != nil }, set: { if !$0 { copyFrom = nil } })) {
            TextField("Name (1-20 characters)", text: $newName)
            Button("Make it") {
                if let from = copyFrom { save("add", String(newName.prefix(20)), edits[from] ?? [:], copyOf: from) }
                copyFrom = nil
            }
            Button("Cancel", role: .cancel) { copyFrom = nil }
        }
    }

    @ViewBuilder
    private func machineList(_ s: JSONValue, _ m: [String: Machines.Option]) -> some View {
        let opts = Machines.options(m, kickstarts: Machines.kickstarts(s))
        let defs = Machines.machines(s)
        let used = self.used
        ForEach(Machines.order(s), id: \.self) { name in
            let saved = Dictionary(defs.first { $0.0 == name }?.1 ?? [], uniquingKeysWith: { _, b in b })
            let changed = edits[name] ?? [:]
            let n = used[name] ?? 0
            Panel {
                HStack {
                    Text(name).font(.headline).foregroundStyle(Theme.text)
                    Spacer()
                    Text("\(n) title(s)").font(.caption).foregroundStyle(Theme.dim)
                }
                ForEach(opts) { o in
                    let base = saved[o.id] ?? (o.id == "I" || o.id == "D" ? -1 : nil)
                    let cur = changed[o.id] ?? base
                    HStack {
                        Text(o.label).font(.caption).foregroundStyle(Theme.dim).frame(width: 110, alignment: .leading)
                        Menu {
                            ForEach(Array(o.values.enumerated()), id: \.offset) { _, v in
                                Button {
                                    var c = changed
                                    if v.0 == base { c[o.id] = nil } else { c[o.id] = v.0 }
                                    edits[name] = c
                                } label: {
                                    if v.0 == cur { Label(v.1, systemImage: "checkmark") } else { Text(v.1) }
                                }
                            }
                        } label: {
                            HStack(spacing: 4) {
                                Text(o.values.first { $0.0 == cur }?.1 ?? "(not set)")
                                Image(systemName: "chevron.up.chevron.down").font(.caption2)
                            }
                        }
                        .buttonStyle(AmigaButtonStyle(on: changed[o.id] != nil, compact: true))
                        .disabled(busy != nil)
                        Spacer(minLength: 0)
                    }
                }
                HStack(spacing: 8) {
                    Button("Save") { save("set", name, changed) }
                        .buttonStyle(AmigaButtonStyle(primary: !changed.isEmpty, compact: true))
                        .disabled(busy != nil || changed.isEmpty)
                    Button("Copy as new...") { newName = "\(name) copy"; copyFrom = name }
                        .buttonStyle(.amigaCompact)
                        .disabled(busy != nil)
                    Button(armed == name ? "Sure? Remove" : "Remove") {
                        if armed != name { armed = name } else { save("remove", name, [:]) }
                    }
                    .buttonStyle(.amigaCompact)
                    .disabled(busy != nil || n > 0)
                }
                if !changed.isEmpty {
                    Text("Changed here (green): Save puts it on the card.").font(.caption).foregroundStyle(Theme.dim)
                }
            }
        }
        Text("Floppy drives \"Auto\": one per disk, up to 4 (a hard-disk title gets 2); a title's own choice, on its "
             + "page, overrides its machine's. IDE \"Automatic\": off for floppy titles (it takes chip RAM), on for "
             + "hard-disk ones.")
            .font(.caption).foregroundStyle(Theme.dim)
    }

    private func save(_ action: String, _ name: String, _ values: [String: Int], copyOf: String? = nil) {
        guard let s = sys else { return }
        let new: JSONValue
        do {
            new = try Machines.edit(s, action: action, name: name, values: values, copyOf: copyOf, menu: menu,
                                    used: used[name.trimmingCharacters(in: .whitespaces)] ?? 0)
        } catch {
            message = ("\(error)", true)
            return
        }
        busy = "Saving on the card..."
        message = nil
        armed = nil
        Task {
            defer { busy = nil }
            do {
                try await writer.putSystem(new)
                if let host { _ = await session.sync.sync(host: host) }   // this phone's copy, as the card has it now
                await library.reloadIfChanged()
                sys = readSys() ?? new
                if action == "set" { edits[name] = nil }
                message = ("\(action.prefix(1).uppercased() + action.dropFirst()) \(name.trimmingCharacters(in: .whitespaces)): "
                           + "done (on the card; every launcher takes it from there)", false)
            } catch is TitleListWriter.Changed {
                sys = readSys()
                message = ("Not saved: the machines were changed on another device. Look again and redo it.", true)
            } catch {
                message = ("Not saved: \(error)", true)
            }
        }
    }
}
