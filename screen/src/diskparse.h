// Parsers for the replies of the Pico's My disks commands (src/FPGA-Companion/src/disks.c): `ls Saved` and `drives`.
// Plain C++ like wifiparse.h, so both the S3 screens and the 10" screen use it. Reply lines are already trimmed and
// without the command's echo.
#pragma once
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <string>
#include <vector>

namespace diskparse {

constexpr const char *SAVED_DIR = "Saved";  // the Pico's folder of saved disks
constexpr size_t DISK_NAME_MAX = 30;       // newdisk refuses longer names (an AmigaDOS volume name)

inline bool iendsWith(const std::string &s, const char *suf) {
    size_t n = std::char_traits<char>::length(suf);
    if (s.size() < n) return false;
    for (size_t i = 0; i < n; i++)
        if (std::tolower((unsigned char)s[s.size() - n + i]) != std::tolower((unsigned char)suf[i])) return false;
    return true;
}

// The card path of a saved disk, for `mount <drive> <path>`.
inline std::string path(const std::string &name) { return std::string(SAVED_DIR) + "/" + name + ".adf"; }

// The disk's name if path is one of the saved disks ("Saved/Notes.adf" -> "Notes"), else "".
inline std::string savedName(const std::string &p) {
    std::string pre = std::string(SAVED_DIR) + "/";
    if (p.size() <= pre.size() + 4 || p.compare(0, pre.size(), pre) != 0 || !iendsWith(p, ".adf")) return "";
    std::string n = p.substr(pre.size(), p.size() - pre.size() - 4);
    return n.find('/') == std::string::npos ? n : "";
}

// What newdisk accepts (disks.c name_ok): 1-30 printable ASCII characters, none of \ / : * ? " < > | ;, no space or
// dot at either end. "" if fine, else why not.
inline std::string nameProblem(const std::string &n) {
    if (n.empty() || n.size() > DISK_NAME_MAX) return "1 to 30 characters";
    if (n.front() == ' ' || n.back() == ' ' || n.front() == '.' || n.back() == '.') return "No space or dot at either end";
    for (char c : n)
        if ((unsigned char)c < 0x20 || (unsigned char)c > 0x7e || std::string("\\/:*?\"<>|;").find(c) != std::string::npos)
            return "Not allowed: \\ / : * ? \" < > | ;";
    return "";
}

// ---- `ls Saved`: one file per line ("name" or "name/" for a folder), then "OK <n>" or "OK <n> more" ----
struct Listing {
    bool answered = false;          // the "OK" line came (an old Pico firmware says "ERROR: unknown command")
    bool more = false;              // the Pico stopped at its limit
    std::vector<std::string> names; // disk names without ".adf", sorted, case-insensitive
};

inline Listing parseLs(const std::vector<std::string> &lines) {
    Listing l;
    for (const std::string &s : lines) {
        if (s == "OK" || s.rfind("OK ", 0) == 0) {
            l.answered = true;
            l.more = s.find(" more") != std::string::npos;
            continue;
        }
        // a debug line mirrored into the telnet session never looks like "<name>.adf" without a '/' or ':'
        if (!iendsWith(s, ".adf") || s.size() <= 4 || s.find_first_of("/:") != std::string::npos) continue;
        l.names.push_back(s.substr(0, s.size() - 4));
    }
    std::sort(l.names.begin(), l.names.end(), [](const std::string &a, const std::string &b) {
        for (size_t i = 0; i < a.size() && i < b.size(); i++) {
            int x = std::tolower((unsigned char)a[i]), y = std::tolower((unsigned char)b[i]);
            if (x != y) return x < y;
        }
        return a.size() < b.size();
    });
    return l;
}

// ---- `drives`: "<n>: <path on the card>" or "<n>: -" per drive, then "OK" ----
struct Drives {
    bool answered = false;
    std::vector<std::string> paths;  // by drive number, "" = empty
};

inline Drives parseDrives(const std::vector<std::string> &lines) {
    Drives d;
    for (const std::string &s : lines) {
        if (s == "OK") {
            d.answered = true;
            continue;
        }
        size_t colon = s.find(": ");
        if (colon == 0 || colon == std::string::npos || colon > 2) continue;
        bool digits = true;
        for (size_t i = 0; i < colon; i++) digits = digits && std::isdigit((unsigned char)s[i]);
        if (!digits) continue;
        size_t n = (size_t)std::atoi(s.c_str());
        if (d.paths.size() <= n) d.paths.resize(n + 1);
        std::string p = s.substr(colon + 2);
        d.paths[n] = p == "-" ? "" : p;
    }
    return d;
}

}  // namespace diskparse
