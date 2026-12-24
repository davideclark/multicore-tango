import SwiftUI

extension PicoConnector {
    /// Runs `commands` on the system (Bluetooth first: a WiFi change would cut a WiFi link); the reply lines, or why not.
    func shellLines(_ systemID: UUID, _ commands: [String], timeout: TimeInterval = 10) async -> ([[String]]?, String?) {
        let r = await run(systemID: systemID, commands: commands, mode: .auto, timeout: timeout).result
        if r.failure != nil, r.replies.count < commands.count { return (nil, r.failure?.description ?? "no answer") }
        if let bad = r.replies.first(where: Steps.failed) { return (nil, bad.lines.joined(separator: " ")) }
        return (r.replies.map(\.lines), nil)
    }
}

/// A line of progress with a spinner.
struct BusyLine: View {
    let text: String
    var body: some View {
        HStack(spacing: 10) {
            ProgressView().tint(Theme.text)
            Text(text).foregroundStyle(Theme.text)
        }
    }
}

/// The Pico's own WiFi (as the web launcher's WiFi page): what it is on, its saved networks (connect, forget), and a
/// scan to join a new one. Changes go Bluetooth first, as they may cut the Pico off the WiFi for a moment.
struct PicoWifiView: View {
    @Environment(PicoConnector.self) private var connector
    let systemID: UUID

    @State private var status: PicoSetup.WifiStatus?
    @State private var saved: [PicoSetup.Saved] = []
    @State private var found: [PicoSetup.Found]?
    @State private var selected: String?
    @State private var busy: String?
    @State private var message: (String, Bool)?          // text, is a problem
    @State private var joining = false
    @State private var joinSSID = ""
    @State private var password = ""
    @State private var armed: String?                    // Forget pressed once

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 14) {
                Panel(title: "Now") {
                    Text(nowText).font(.body.weight(.semibold)).foregroundStyle(Theme.text)
                }
                if let busy { BusyLine(text: busy) }
                if let m = message { Text(m.0).font(.callout).foregroundStyle(m.1 ? Theme.warn : Theme.text) }
                Panel(title: "Saved networks") {
                    if saved.isEmpty { Text("None.").font(.caption).foregroundStyle(Theme.dim) }
                    ForEach(saved, id: \.self) { n in
                        Button {
                            selected = selected == n.ssid ? nil : n.ssid
                            armed = nil
                        } label: {
                            HStack {
                                Image(systemName: "checkmark").opacity(n.connected ? 1 : 0)
                                Text(n.ssid + (n.noPassword ? "  (no password)" : ""))
                                Spacer()
                            }
                            .foregroundStyle(selected == n.ssid ? Theme.accent : Theme.text)
                            .padding(.vertical, 6)
                            .contentShape(Rectangle())
                        }
                        .buttonStyle(.plain)
                    }
                    HStack(spacing: 8) {
                        Button(selected.map { "Connect \($0)" } ?? "Connect the strongest") {
                            act(selected.map { "Connect \($0)" } ?? "Connect",
                                "wifi connect" + (selected.map { " " + PicoSetup.quote($0) } ?? ""))
                        }
                        if let sel = selected {
                            Button(armed == sel ? "Sure? Forget" : "Forget") {
                                if armed != sel { armed = sel } else { act("Forget \(sel)", "wifi forget \(PicoSetup.quote(sel))") }
                            }
                        }
                    }
                    .buttonStyle(.amigaCompact)
                    .disabled(busy != nil)
                    Text("Tap a network to choose it. The Pico moves to it; the phone may lose it for a moment.")
                        .font(.caption).foregroundStyle(Theme.dim)
                }
                Panel(title: "Other networks") {
                    Button(found == nil ? "Scan" : "Scan again") { Task { await scan() } }
                        .buttonStyle(.amigaCompact)
                        .disabled(busy != nil)
                    if let list = found {
                        if list.isEmpty { Text("Nothing found.").font(.caption).foregroundStyle(Theme.dim) }
                        ForEach(list, id: \.self) { f in
                            Button {
                                if f.saved { act("Connect \(f.ssid)", "wifi connect \(PicoSetup.quote(f.ssid))") }
                                else { joinSSID = f.ssid; password = ""; joining = true }
                            } label: {
                                Text("\(f.ssid)   \(f.rssi) dBm  ·  \(f.security)" + (f.saved ? "  ·  saved" : ""))
                                    .foregroundStyle(Theme.text)
                                    .frame(maxWidth: .infinity, alignment: .leading)
                                    .padding(.vertical, 6)
                                    .contentShape(Rectangle())
                            }
                            .buttonStyle(.plain)
                            .disabled(busy != nil)
                        }
                    }
                    Button("Other network...") { joinSSID = ""; password = ""; joining = true }
                        .buttonStyle(.amigaCompact)
                        .disabled(busy != nil)
                    if joining { joinForm }
                }
            }
            .padding(16)
        }
        .amigaPage("Pico WiFi")
        .navigationBarTitleDisplayMode(.inline)
        .task {
            busy = "Reading the Pico's WiFi..."
            await read()
            busy = nil
        }
    }

    private var nowText: String {
        guard let s = status else { return "..." }
        if !s.connected { return s.text.isEmpty ? "Not connected" : s.text }
        return "On \(s.ssid)" + (s.ip.isEmpty ? "" : "  ·  \(s.ip)") + (s.rssi.map { "  ·  \($0) dBm" } ?? "")
    }

    @ViewBuilder
    private var joinForm: some View {
        FormField(label: "Network name", text: $joinSSID)
        VStack(alignment: .leading, spacing: 4) {
            Text("Password (8-63 characters)").font(.caption).foregroundStyle(Theme.dim)
            SecureField("Password", text: $password)
                .padding(10)
                .foregroundStyle(Theme.text)
                .background(Theme.rowA, in: RoundedRectangle(cornerRadius: 8))
        }
        HStack(spacing: 8) {
            Button("Join") {
                let n = joinSSID.trimmingCharacters(in: .whitespaces)
                if n.isEmpty { message = ("The network's name", true); return }
                guard PicoSetup.goodPassword(password) else { message = ("Password: 8 to 63 characters", true); return }
                let cmd = "wifi join \(PicoSetup.quote(n)) \(PicoSetup.quote(password))"
                joining = false
                act("Join \(n)", cmd, shown: "wifi join \(PicoSetup.quote(n)) \"********\"")   // never show it
                password = ""
            }
            .buttonStyle(AmigaButtonStyle(primary: true, compact: true))
            Button("Cancel") { joining = false; password = "" }
                .buttonStyle(.amigaCompact)
        }
        .disabled(busy != nil)
        Text("The Pico tries it (up to about a minute); if it does not answer, it goes back to the one before.")
            .font(.caption).foregroundStyle(Theme.dim)
    }

    private func read() async {
        let (r, why) = await connector.shellLines(systemID, ["wifi status", "wifi list"])
        guard let r else { message = ("Could not read the Pico's WiFi: \(why ?? "")", true); return }
        status = PicoSetup.status(r[0])
        saved = PicoSetup.saved(r[1])
    }

    private func scan() async {
        busy = "Scanning (up to 25 s)..."
        message = nil
        let (r, why) = await connector.shellLines(systemID, ["wifi scan"], timeout: 30)
        if let r { found = PicoSetup.scan(r[0]) } else { message = ("Scan failed: \(why ?? "")", true) }
        busy = nil
    }

    private func act(_ what: String, _ cmd: String, shown: String? = nil) {
        let shown = shown ?? cmd
        busy = what
        message = nil
        armed = nil
        Task {
            // a join tries a network that does not answer three times, 25 s each, then goes back to the old one
            let (r, why) = await connector.shellLines(systemID, [cmd], timeout: 130)
            if let r {
                let text = r[0].joined(separator: " ").replacingOccurrences(of: cmd, with: shown)
                message = ("\(what): \(text.isEmpty ? "done" : text)", false)
            } else {
                message = ("\(what): \((why ?? "").replacingOccurrences(of: cmd, with: shown))", true)
            }
            try? await Task.sleep(for: .milliseconds(1500))
            await read()
            busy = nil
        }
    }
}

/// The controllers on the Pico (as the web launcher's Controllers page): USB and Bluetooth pads, Scan to pair a new
/// Bluetooth one (put it in pairing mode first), Disconnect. The button mapping per game is on each title's Controls.
struct ControllersView: View {
    @Environment(PicoConnector.self) private var connector
    let systemID: UUID

    @State private var pads: [PicoSetup.Pad]?
    @State private var scanning = false
    @State private var busy: String?
    @State private var message: (String, Bool)?
    @State private var armed: String?

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 14) {
                if let busy { BusyLine(text: busy) }
                if let m = message { Text(m.0).font(.callout).foregroundStyle(m.1 ? Theme.warn : Theme.text) }
                Panel(title: "On the Pico") {
                    if let pads, pads.isEmpty { Text("None.").font(.caption).foregroundStyle(Theme.dim) }
                    ForEach(pads ?? []) { p in
                        HStack(spacing: 8) {
                            VStack(alignment: .leading, spacing: 2) {
                                Text(p.name.isEmpty ? p.id : p.name).font(.body.weight(.semibold)).foregroundStyle(Theme.text)
                                Text([p.bluetooth ? "Bluetooth" : "USB", p.address, p.battery.map { "battery \($0)%" },
                                      p.connected ? "connected" : "not connected"].compactMap { $0 }.joined(separator: "  ·  "))
                                    .font(.caption).foregroundStyle(Theme.dim)
                            }
                            Spacer()
                            if p.bluetooth {
                                Button(armed == p.id ? "Sure?" : "Disconnect") { disconnect(p) }
                                    .buttonStyle(.amigaCompact)
                                    .disabled(busy != nil)
                            }
                        }
                    }
                }
                if scanning { BusyLine(text: "Looking for a Bluetooth controller in pairing mode...") }
                Button {
                    busy = "Starting the scan..."
                    message = nil
                    Task {
                        let (r, why) = await connector.shellLines(systemID, ["bt scan"])
                        if r == nil { message = ("Scan failed: \(why ?? "")", true) }
                        await read()
                        busy = nil
                    }
                } label: { Text("Scan for a Bluetooth controller").frame(maxWidth: .infinity) }
                    .buttonStyle(.amigaCompact)
                    .disabled(busy != nil || scanning)
                Text("Put the controller in pairing mode first (a PS4 pad: hold Share and PS until the light flashes). "
                     + "USB controllers and the mouse are plugged into the Pico and need nothing here.")
                    .font(.caption).foregroundStyle(Theme.dim)
            }
            .padding(16)
        }
        .amigaPage("Controllers")
        .navigationBarTitleDisplayMode(.inline)
        .task {
            busy = "Reading the controllers..."
            await read()
            busy = nil
        }
        .task(id: scanning) {                          // watch a scan until it ends
            while scanning, !Task.isCancelled {
                try? await Task.sleep(for: .seconds(3))
                await read()
            }
        }
    }

    private func read() async {
        let (r, why) = await connector.shellLines(systemID, ["bt list"])
        guard let r else { message = ("Could not read the controllers: \(why ?? "")", true); return }
        let x = PicoSetup.pads(r[0])
        pads = x.pads
        scanning = x.scanning
    }

    private func disconnect(_ p: PicoSetup.Pad) {
        guard armed == p.id else { armed = p.id; return }
        armed = nil
        busy = "Disconnecting \(p.name)..."
        Task {
            let (r, why) = await connector.shellLines(systemID, ["bt disconnect \(p.id)"])
            message = r == nil ? ("Disconnect failed: \(why ?? "")", true) : ("Disconnected \(p.name)", false)
            await read()
            busy = nil
        }
    }
}
