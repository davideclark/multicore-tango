// Title search, the same on every launcher (rule agreed 2026-12-08; cases in tools/search_cases.json, tested by
// tools/esp32_parse_test). Plain C++, used by the small screens and the 10" screen.
// key(): words = runs of ASCII letters/digits in lower case, '&' is the word "and", anything else separates; a first and
// a last word "the" dropped while more than one word is left; ii..ix (not i, v, x) become digits; words joined with
// nothing between. A search matches a title when its key is inside the title's key; an empty key matches every title.
#pragma once
#include <string>
#include <vector>

namespace titlesearch {

inline std::string key(const std::string& s) {
    std::vector<std::string> words;
    std::string w;
    auto flush = [&]() { if (!w.empty()) { words.push_back(w); w.clear(); } };
    for (char c : s) {
        if (c >= 'A' && c <= 'Z') w += char(c - 'A' + 'a');
        else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) w += c;
        else { flush(); if (c == '&') words.push_back("and"); }
    }
    flush();
    if (words.size() > 1 && words.front() == "the") words.erase(words.begin());
    if (words.size() > 1 && words.back() == "the") words.pop_back();
    static const char* const roman[][2] = {{"ii", "2"}, {"iii", "3"}, {"iv", "4"}, {"vi", "6"},
                                           {"vii", "7"}, {"viii", "8"}, {"ix", "9"}};
    std::string out;
    for (auto& x : words) {
        const char* r = nullptr;
        for (auto& p : roman) if (x == p[0]) { r = p[1]; break; }
        out += r ? std::string(r) : x;
    }
    return out;
}

// queryKey: key(the search), worked out once for a whole list.
inline bool matchesKey(const std::string& title, const std::string& queryKey) {
    return queryKey.empty() || key(title).find(queryKey) != std::string::npos;
}

inline bool matches(const std::string& title, const std::string& query) { return matchesKey(title, key(query)); }

}  // namespace titlesearch
