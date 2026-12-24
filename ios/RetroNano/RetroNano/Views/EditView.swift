import PhotosUI
import SwiftUI

/// Edit a title (as the web launcher's Edit and Android's EditScreen): name, developer, publisher, year, description,
/// AGA, and its pictures (a game's cover and screenshot; a demo's or utility's one picture), made on the phone in every
/// size the screens use. Saved into the title list through the Pico, for every device; refused if another device
/// changed it first.
struct EditView: View {
    @Environment(PicoConnector.self) private var connector
    @Environment(SystemStore.self) private var store
    @Environment(\.dismiss) private var dismiss
    let session: SystemSession
    /// The details as the list had them when the page opened; saved at the rev read then.
    let start: CatalogTitle

    @State private var title: String
    @State private var developer: String
    @State private var publisher: String
    @State private var year: String
    @State private var description: String
    @State private var aga: Bool
    /// Its own disks' names (a Workbench it boots first, "WB", is not one); blank: its number ("Disk N").
    @State private var diskNames: [String]
    @State private var cover: Data?
    @State private var shot: Data?
    @State private var saving = false
    /// What saving is doing now.
    @State private var step: String?
    @State private var message: String?

    init(session: SystemSession, title t: CatalogTitle) {
        self.session = session
        let s = session.library.current(t) ?? t
        start = s
        _title = State(initialValue: s.title)
        _developer = State(initialValue: s.developer ?? "")
        _publisher = State(initialValue: s.publisher ?? "")
        _year = State(initialValue: s.year ?? "")
        _description = State(initialValue: s.description ?? s.about ?? "")
        _aga = State(initialValue: s.aga == true)
        _diskNames = State(initialValue: (s.disks ?? []).filter { $0.label != "WB" }.enumerated()
            .map { i, d in d.label.trimmingCharacters(in: .whitespaces) == "\(i + 1)" ? "" : d.label })
    }

    private var writer: TitleListWriter {
        let host = store.system(session.systemID)?.telnetHosts.first
        // pictures need WiFi anyway: no Bluetooth tries first
        return TitleListWriter(shell: ConnectorShell(connector: connector, systemID: session.systemID, mode: host == nil ? .auto : .wifi),
                               host: host, sync: session.sync)
    }

    var body: some View {
        let canRevert = writer.canRevert(start)
        ScrollView {
            VStack(alignment: .leading, spacing: 12) {
                FormField(label: "Title", text: $title)
                FormField(label: "Developer", text: $developer)
                FormField(label: "Publisher", text: $publisher)
                FormField(label: "Year", text: $year, number: true)
                FormField(label: "Description", text: $description, lines: 6)
                Toggle("AGA (needs an A1200)", isOn: $aga).tint(Theme.accent).foregroundStyle(Theme.text)
                if !diskNames.isEmpty {
                    Text("Disk names").font(.subheadline.weight(.semibold)).foregroundStyle(Theme.text)
                    ForEach(diskNames.indices, id: \.self) { i in
                        FormField(label: "Disk \(i + 1)", text: Binding(
                            get: { diskNames[i] },
                            set: { diskNames[i] = String($0.prefix(TitleListWriter.diskLabelMax)) }))
                    }
                    Text("Up to \(TitleListWriter.diskLabelMax) characters; blank: Disk 1, Disk 2... (e.g. Workbench, Fonts, Save)")
                        .font(.caption).foregroundStyle(Theme.dim)
                }
                if start.section == "games" {
                    PictureChoice(label: "Cover", current: session.library.image(start.cover), chosen: $cover)
                    PictureChoice(label: "Screenshot", current: session.library.image(start.shot), chosen: $shot)
                } else {
                    PictureChoice(label: "Picture", current: session.library.image(start.shot ?? start.cover), chosen: $shot)
                }
                Text("Saved in the title list on the Tang's card: every screen, phone and the web launcher shows it within seconds. The disks and machine stay as they are; a picture not chosen again stays too.")
                    .font(.caption).foregroundStyle(Theme.dim)
                if canRevert {
                    Button { Task { await revert() } } label: {
                        Label("Revert pictures", systemImage: "arrow.uturn.backward").frame(maxWidth: .infinity)
                    }
                    .buttonStyle(.amiga)
                    .disabled(saving || start.recordText == nil)
                    Text("Puts back the pictures \(start.title) had before this phone first changed them (kept on this phone). The other changes on this page are not saved by it.")
                        .font(.caption).foregroundStyle(Theme.dim)
                }
                if let message { Text(message).font(.callout).foregroundStyle(Theme.warn) }
                if saving {
                    HStack(spacing: 10) {
                        ProgressView().tint(Theme.text)
                        Text(step ?? connector.activity ?? "Saving...").foregroundStyle(Theme.text)
                    }
                }
                HStack(spacing: 10) {
                    Button { Task { await save() } } label: { Text("Save").frame(maxWidth: .infinity) }
                        .buttonStyle(.amigaPrimary)
                        .disabled(saving || start.recordText == nil)
                    Button { dismiss() } label: { Text("Cancel").frame(maxWidth: .infinity) }
                        .buttonStyle(.amiga)
                        .disabled(saving)
                }
            }
            .padding(16)
        }
        .amigaPage("Edit \(start.title)")
        .navigationBarTitleDisplayMode(.inline)
    }

    private func save() async {
        let (d, why) = TitleListWriter.check(.init(title: title, developer: developer, publisher: publisher, year: year,
                                                   description: description, aga: aga,
                                                   diskNames: diskNames.isEmpty ? nil : diskNames))
        guard let d else { message = why ?? "Not saved"; return }
        guard let rec = start.record else { message = "This title has no record in the list."; return }
        saving = true
        message = nil
        defer { saving = false; step = nil }
        do {
            step = "Making the pictures..."
            let section = start.section
            let (c, s) = (cover, shot)
            let files = try await Task.detached(priority: .userInitiated) {
                Pictures.files(section: section, cover: try c.map(Pictures.load), shot: try s.map(Pictures.load))
            }.value
            let withText = TitleListWriter.withDetails(rec, d)
            if files.isEmpty {
                step = "Putting it in the title list..."
                try await writer.put(start, withText)
            } else {
                try await writer.putPictures(start, withText, files) { step = $0 }
            }
            await session.library.reloadIfChanged()
            dismiss()
        } catch is TitleListWriter.Changed {
            message = "Not saved: \(start.title) was changed on another device meanwhile. Go back, open it again and redo the edit."
        } catch {
            message = "Not saved: \(error)"
        }
    }

    /// The pictures as they were before this phone first changed them (kept on the phone), back on the card.
    private func revert() async {
        guard let rec = start.record else { return }
        saving = true
        message = nil
        defer { saving = false }
        do {
            try await writer.revertPictures(start, rec)
            await session.library.reloadIfChanged()
            dismiss()
        } catch is TitleListWriter.Changed {
            message = "Not reverted: \(start.title) was changed on another device meanwhile. Go back, open it again and try again."
        } catch {
            message = "Not reverted: \(error)"
        }
    }
}

/// A labelled text field in the app's colours.
struct FormField: View {
    let label: String
    @Binding var text: String
    var number = false
    var lines = 1

    var body: some View {
        VStack(alignment: .leading, spacing: 4) {
            Text(label).font(.caption).foregroundStyle(Theme.dim)
            Group {
                if lines > 1 {
                    TextField(label, text: $text, axis: .vertical).lineLimit(lines...(lines * 3))
                } else {
                    TextField(label, text: $text)
                }
            }
            .keyboardType(number ? .numberPad : .default)
            .textInputAutocapitalization(lines > 1 ? .sentences : .words)
            .padding(10)
            .foregroundStyle(Theme.text)
            .background(Theme.rowA, in: RoundedRectangle(cornerRadius: 8))
            .overlay(RoundedRectangle(cornerRadius: 8).stroke(Theme.button, lineWidth: 1))
        }
    }
}

/// A picture: the one it has (or the one chosen, not saved yet) and a button to choose another from the phone.
struct PictureChoice: View {
    let label: String
    var current: UIImage?
    @Binding var chosen: Data?
    @State private var item: PhotosPickerItem?
    @State private var problem: String?

    var body: some View {
        HStack(spacing: 12) {
            Group {
                if let d = chosen, let i = UIImage(data: d) {
                    Image(uiImage: i).resizable().scaledToFit()
                } else if let current {
                    Image(uiImage: current).resizable().scaledToFit()
                } else {
                    Text("none").foregroundStyle(Theme.dim)
                }
            }
            .frame(width: 96, height: 96)
            VStack(alignment: .leading, spacing: 6) {
                Text(label + (chosen != nil ? " (new: saved with Save)" : "")).foregroundStyle(Theme.text)
                HStack(spacing: 8) {
                    PhotosPicker("Choose", selection: $item, matching: .images)
                        .buttonStyle(.amigaCompact)
                    if chosen != nil {
                        Button("Undo") { chosen = nil; item = nil }.buttonStyle(.amigaCompact)
                    }
                }
                if let problem { Text(problem).font(.caption).foregroundStyle(Theme.warn) }
            }
            Spacer(minLength: 0)
        }
        .onChange(of: item) {
            guard let item else { return }
            Task {
                problem = nil
                if let d = try? await item.loadTransferable(type: Data.self), (try? Pictures.load(d)) != nil {
                    chosen = d
                } else {
                    problem = "That picture could not be read."
                }
            }
        }
    }
}
