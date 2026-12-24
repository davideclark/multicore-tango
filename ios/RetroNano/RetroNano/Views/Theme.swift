import SwiftUI

/// The screens' look (esp32p4/main/ui.cpp): Workbench navy and blue, white text, orange accent, buttons with a white
/// outline, the four section tiles.
enum Theme {
    static func rgb(_ r: Double, _ g: Double, _ b: Double) -> Color { Color(red: r / 255, green: g / 255, blue: b / 255) }

    static let bg = rgb(0, 24, 56)          // C_BG
    static let rowA = rgb(0, 36, 80)        // C_ROW_A
    static let rowB = rgb(0, 46, 98)        // C_ROW_B
    static let head = rgb(0, 85, 170)       // C_HEAD: header and bottom bars
    static let text = Color.white           // C_TEXT
    static let dim = rgb(150, 170, 200)     // C_DIM
    static let star = rgb(255, 204, 51)     // favourites (as Android's Theme.star)
    static let accent = rgb(255, 136, 0)    // C_ACCENT: PLAY, the system name, AGA
    static let green = rgb(76, 195, 138)    // tested (as Android's Theme.green)
    static let warn = rgb(255, 90, 90)      // C_WARN
    static let button = rgb(0, 60, 130)     // C_BTN
    static let on = rgb(0, 120, 60)         // C_BTN_DOWN: a button that is on

    /// The home tiles: Workbench, Games, Demos, Utilities (TILE_COLOUR).
    static let tiles = [rgb(0, 85, 170), rgb(255, 136, 0), rgb(136, 68, 204), rgb(34, 153, 85)]

    static func tile(_ i: Int) -> Color { tiles[i % tiles.count] }
    /// Text on a tile: dark on the orange one, white on the others (as the web launcher).
    static func tileText(_ i: Int) -> Color { i % tiles.count == 1 ? bg : text }
}

/// A screen button: blue with a white outline; `primary` (PLAY) is orange with dark text; `on` is green.
struct AmigaButtonStyle: ButtonStyle {
    var primary = false
    var on = false
    var compact = false
    @Environment(\.isEnabled) private var enabled

    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .font(compact ? .subheadline.weight(.semibold) : .headline)
            .foregroundStyle(primary ? Theme.bg : Theme.text)
            .padding(.horizontal, compact ? 12 : 16)
            .frame(minHeight: compact ? 36 : 48)
            .background(primary ? Theme.accent : on ? Theme.on : Theme.button,
                        in: RoundedRectangle(cornerRadius: 12))
            .overlay(RoundedRectangle(cornerRadius: 12).stroke(primary ? Theme.accent : Theme.text, lineWidth: 2))
            .opacity(enabled ? (configuration.isPressed ? 0.7 : 1) : 0.4)
            .contentShape(RoundedRectangle(cornerRadius: 12))
    }
}

extension ButtonStyle where Self == AmigaButtonStyle {
    static var amiga: AmigaButtonStyle { AmigaButtonStyle() }
    static var amigaPrimary: AmigaButtonStyle { AmigaButtonStyle(primary: true) }
    static var amigaCompact: AmigaButtonStyle { AmigaButtonStyle(compact: true) }
}

/// A panel of the screens: a blue block with a thin outline.
struct Panel<Content: View>: View {
    var title: String?
    @ViewBuilder var content: Content

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            if let title {
                Text(title.uppercased()).font(.caption.weight(.bold)).foregroundStyle(Theme.dim).tracking(0.6)
            }
            content
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .padding(14)
        .background(Theme.rowA, in: RoundedRectangle(cornerRadius: 14))
        .overlay(RoundedRectangle(cornerRadius: 14).stroke(Theme.button, lineWidth: 1))
    }
}

extension View {
    /// A page in the screens' colours: navy background, the blue header bar, white title, dark mode.
    func amigaPage(_ title: String) -> some View {
        self
            .scrollContentBackground(.hidden)
            .background(Theme.bg.ignoresSafeArea())
            .navigationTitle(title)
            .toolbarBackground(Theme.head, for: .navigationBar)
            .toolbarBackground(.visible, for: .navigationBar)
            .toolbarColorScheme(.dark, for: .navigationBar)
    }

    /// A list row on the screens' alternating blues.
    func amigaRow(_ index: Int) -> some View {
        listRowBackground(index.isMultiple(of: 2) ? Theme.rowA : Theme.rowB)
            .listRowSeparatorTint(Theme.button)
    }
}

/// Buttons in rows that wrap (Compose's FlowRow): the Disks panel's drive and disk buttons.
struct FlowRow: Layout {
    var spacing: CGFloat = 8

    private func rows(_ subviews: Subviews, width: CGFloat) -> [[(Int, CGSize)]] {
        var rows: [[(Int, CGSize)]] = [[]]
        var x: CGFloat = 0
        for (i, v) in subviews.enumerated() {
            let s = v.sizeThatFits(.unspecified)
            if x > 0, x + s.width > width { rows.append([]); x = 0 }
            rows[rows.count - 1].append((i, s))
            x += s.width + spacing
        }
        return rows
    }

    func sizeThatFits(proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) -> CGSize {
        let width = proposal.width ?? .infinity
        let rs = rows(subviews, width: width)
        let h = rs.map { $0.map(\.1.height).max() ?? 0 }.reduce(0, +) + spacing * CGFloat(max(0, rs.count - 1))
        let w = rs.map { r in r.map(\.1.width).reduce(0, +) + spacing * CGFloat(max(0, r.count - 1)) }.max() ?? 0
        return CGSize(width: proposal.width ?? w, height: h)
    }

    func placeSubviews(in bounds: CGRect, proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) {
        var y = bounds.minY
        for r in rows(subviews, width: bounds.width) {
            var x = bounds.minX
            let h = r.map(\.1.height).max() ?? 0
            for (i, s) in r {
                subviews[i].place(at: CGPoint(x: x, y: y), proposal: ProposedViewSize(s))
                x += s.width + spacing
            }
            y += h + spacing
        }
    }
}
