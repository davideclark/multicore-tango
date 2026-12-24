import SwiftUI

/// One section: an A-Z bar (the titles' folders, as on the web launcher), search, and a grid of covers
/// (a list for Workbench).
struct SectionListView: View {
    @Environment(PicoConnector.self) private var connector
    let section: CatalogIndex.Section
    let session: SystemSession

    private var library: Library { session.library }
    private var favourites: Favourites { session.favourites }

    /// Kept in the session: leaving the list and coming back shows it as it was.
    private var letter: String? {
        get { session.listChoices[section.id]?.letter }
        nonmutating set { session.listChoices[section.id, default: .init()].letter = newValue }
    }
    @State private var query = ""
    /// The star is a filter over the letters: on, only favourites, and only the letters that have some.
    private var favOnly: Bool {
        get { session.listChoices[section.id]?.favOnly ?? false }
        nonmutating set { session.listChoices[section.id, default: .init()].favOnly = newValue }
    }
    /// A title just added from this page: shown once Add is done.
    @State private var added: CatalogTitle?
    /// Add's title, held until its page has gone: pushing the title's page while Add's is still being popped left a
    /// black page.
    @State private var addedPending: CatalogTitle?

    private var titles: [CatalogTitle] {
        let all = library.titles(section.id)
        return favOnly ? all.filter { favourites.isFav($0) } : all
    }

    private var letters: [String] {
        var seen = Set<String>()
        return titles.compactMap(\.folder).filter { !$0.isEmpty && seen.insert($0).inserted }
    }

    private var shown: [CatalogTitle] {
        let q = TitleSearch.key(query)               // the shared search rule (tools/search_cases.json)
        if !q.isEmpty { return titles.filter { TitleSearch.matches($0.title, queryKey: q) } }
        if letters.count > 1, let l = shownLetter { return titles.filter { $0.folder == l } }
        return titles
    }

    private var defaultLetter: String? { letters.contains("A") ? "A" : letters.first }
    /// The chosen letter while it still has titles (the favourites filter can take it away).
    private var shownLetter: String? { letter.flatMap { letters.contains($0) ? $0 : nil } ?? defaultLetter }

    var body: some View {
        VStack(spacing: 0) {
            if letters.count > 1 && query.isEmpty {
                ScrollViewReader { proxy in
                    ScrollView(.horizontal, showsIndicators: false) {
                        HStack(spacing: 4) {
                            ForEach(letters, id: \.self) { l in
                                let on = l == shownLetter
                                Button(l) { letter = l }
                                    .font(.callout.weight(.bold))
                                    .frame(minWidth: 36, minHeight: 36)
                                    .background(on ? Theme.accent : Theme.button, in: RoundedRectangle(cornerRadius: 8))
                                    .overlay(RoundedRectangle(cornerRadius: 8).stroke(on ? Theme.accent : Theme.text, lineWidth: 1.5))
                                    .foregroundStyle(on ? Theme.bg : Theme.text)
                                    .id(l)
                            }
                        }
                        .padding(.horizontal, 12).padding(.vertical, 8)
                    }
                    .background(Theme.head)
                    .onAppear { if let l = shownLetter { proxy.scrollTo(l, anchor: .center) } }
                }
            }
            if section.id == "workbench" {
                List(Array(shown.enumerated()), id: \.element.id) { i, t in
                    NavigationLink(value: t) { TitleRow(title: t, library: library, fav: !favOnly && favourites.isFav(t)) }
                        .amigaRow(i)
                }
                .listStyle(.plain)
            } else {
                ScrollView {
                    // top-aligned, so a row's pictures and titles line up whatever the titles' lengths
                    LazyVGrid(columns: [GridItem(.adaptive(minimum: section.id == "demos" ? 150 : 104), spacing: 12,
                                                 alignment: .top)],
                              spacing: 16) {
                        ForEach(shown) { t in
                            NavigationLink(value: t) {
                                CoverCell(title: t, library: library, aspect: section.id == "demos" ? 4 / 3 : 3 / 4,
                                          fav: !favOnly && favourites.isFav(t))
                            }
                                .buttonStyle(.plain)
                        }
                    }
                    .padding(12)
                    if shown.isEmpty {
                        Text(!query.isEmpty ? "No match."
                             : favOnly ? (favourites.loaded ? "No favourites here yet: open a title and tap ☆."
                                                            : "Reading the favourites...")
                             : "Nothing here yet.").foregroundStyle(Theme.dim).padding()
                    }
                }
            }
        }
        .task { await library.reloadIfChanged() }   // in case this page opened before the home page loaded the list
        .keepListFresh(session)
        .navigationDestination(item: $added) { t in TitleView(session: session, title: t) }
        // the shared list may have changed elsewhere (a screen, the web launcher, another phone)
        .task { await favourites.fetch(on: ConnectorShell(connector: connector, systemID: favourites.systemID)) }
        .amigaPage(section.name)
        .navigationBarTitleDisplayMode(.inline)
        .toolbar {
            ToolbarItem(placement: .topBarTrailing) {
                HStack(spacing: 8) {
                    Text(favOnly ? "\(titles.count) favourites" : "\(titles.count.formatted()) items")
                        .font(.caption).foregroundStyle(Theme.dim)
                    if TitleListWriter.diskDirs[section.id] != nil {
                        NavigationLink {
                            AddView(session: session, sectionID: section.id) { t in addedPending = t }
                                .onDisappear {
                                    guard let t = addedPending else { return }
                                    addedPending = nil
                                    Task {
                                        try? await Task.sleep(for: .milliseconds(300))
                                        added = t
                                    }
                                }
                        } label: {
                            Image(systemName: "plus")
                                .font(.callout.weight(.bold))
                                .foregroundStyle(Theme.accent)
                                .frame(minWidth: 36, minHeight: 30)
                                .background(Theme.button, in: RoundedRectangle(cornerRadius: 8))
                                .overlay(RoundedRectangle(cornerRadius: 8).stroke(Theme.accent, lineWidth: 1.5))
                        }
                        .accessibilityLabel("Add a title")
                    }
                    Button { favOnly.toggle() } label: {
                        Image(systemName: "star.fill")
                            .foregroundStyle(favOnly ? Theme.bg : Theme.star)
                            .frame(minWidth: 36, minHeight: 30)
                            .background(favOnly ? Theme.star : Theme.button, in: RoundedRectangle(cornerRadius: 8))
                            .overlay(RoundedRectangle(cornerRadius: 8).stroke(Theme.star, lineWidth: 1.5))
                    }
                    .accessibilityLabel(favOnly ? "Show all" : "Show favourites only")
                }
            }
        }
        .searchable(text: $query, prompt: "Search \(section.name.lowercased())")
    }
}

/// One cell of the grid. Every cell has the same box (portrait for games, landscape for demos, whose pictures are
/// screenshots) and the picture fills it, so cells with and without a picture are the same size.
struct CoverCell: View {
    let title: CatalogTitle
    let library: Library
    var aspect: CGFloat = 3 / 4
    var fav = false

    var body: some View {
        VStack(alignment: .leading, spacing: 4) {
            Color.clear
                .aspectRatio(aspect, contentMode: .fit)
                .frame(maxWidth: .infinity)
                .overlay {
                    TitlePicture(image: library.image(title.cover ?? title.shot), title: title, fill: true)
                }
                .clipShape(RoundedRectangle(cornerRadius: 6))
                .overlay(RoundedRectangle(cornerRadius: 6).stroke(Theme.button, lineWidth: 1))
                .overlay(alignment: .topTrailing) {
                    if fav {
                        Image(systemName: "star.fill").font(.callout).foregroundStyle(Theme.star)
                            .padding(4)
                            .background(Theme.bg.opacity(0.6), in: UnevenRoundedRectangle(bottomLeadingRadius: 6, topTrailingRadius: 6))
                    }
                }
            Text(title.title).font(.caption.weight(.semibold)).foregroundStyle(title.unsupported == nil ? Theme.text : Theme.dim)
                .lineLimit(2, reservesSpace: true).multilineTextAlignment(.leading)
                .frame(maxWidth: .infinity, alignment: .leading)
            Badges(title: title, compact: true)
        }
        .opacity(title.unsupported == nil ? 1 : 0.5)
        .contentShape(Rectangle())
    }
}
