import Foundation

/// Title search, the same on every launcher (rule agreed 2026-12-08; cases in tools/search_cases.json, tested by
/// TitleSearchTests). key(): words = runs of ASCII letters/digits in lower case, "&" is the word "and", anything else
/// separates; a first and a last word "the" dropped while more than one word is left; ii..ix (not i, v, x) become
/// digits; words joined with nothing between. A search matches a title when its key is inside the title's key; an
/// empty key matches every title.
enum TitleSearch {
    private static let roman = ["ii": "2", "iii": "3", "iv": "4", "vi": "6", "vii": "7", "viii": "8", "ix": "9"]

    static func key(_ s: String) -> String {
        var words: [String] = []
        var w = ""
        func flush() { if !w.isEmpty { words.append(w); w = "" } }
        for u in s.unicodeScalars {
            switch u.value {
            case 0x41...0x5A: w.unicodeScalars.append(Unicode.Scalar(u.value + 0x20)!)   // A-Z
            case 0x61...0x7A, 0x30...0x39: w.unicodeScalars.append(u)                   // a-z 0-9
            default: flush(); if u == "&" { words.append("and") }
            }
        }
        flush()
        if words.count > 1 && words.first == "the" { words.removeFirst() }
        if words.count > 1 && words.last == "the" { words.removeLast() }
        return words.map { roman[$0] ?? $0 }.joined()
    }

    /// queryKey: key(the search), worked out once for a whole list.
    static func matches(_ title: String, queryKey: String) -> Bool {
        queryKey.isEmpty || key(title).contains(queryKey)
    }

    static func matches(_ title: String, query: String) -> Bool { matches(title, queryKey: key(query)) }
}
