// Parsers for the replies of the Pico's `wifi` shell commands, and the quoting for their arguments.
// Plain C++ (std::string, no Arduino) so the host test in tools/esp32_parse_test can run them on the PC
// against real captured replies. Pico::command() already trims every reply line.
#pragma once
#include <cstdlib>
#include <string>
#include <vector>

namespace wifiparse {

inline std::string trim(const std::string &s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) b--;
    return s.substr(a, b - a);
}

inline bool endsWith(const std::string &s, const std::string &suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// ---- `wifi status`: "connected: <ssid>  <ip>  -46 dBm"  or  "not connected (link status -3)" ----
struct Status {
    bool known = false;          // a status line was found at all
    bool connected = false;
    std::string ssid, ip, text;  // text: the line as the Pico said it
    int rssi = 0;
    bool hasRssi = false;
};

inline Status parseStatus(const std::vector<std::string> &lines) {
    Status st;
    for (const std::string &raw : lines) {
        std::string l = trim(raw);
        if (l.rfind("connected:", 0) == 0) {
            st.known = st.connected = true;
            st.text = l;
            std::string rest = trim(l.substr(10));
            if (endsWith(rest, " dBm")) {                 // "... -46 dBm": the number is the last word before "dBm"
                rest = trim(rest.substr(0, rest.size() - 4));
                size_t sp = rest.rfind(' ');
                if (sp != std::string::npos) {
                    st.rssi = std::atoi(rest.substr(sp + 1).c_str());
                    st.hasRssi = true;
                    rest = trim(rest.substr(0, sp));
                }
            }
            size_t sp = rest.rfind(' ');                  // the address is the last word; the rest is the name
            if (sp != std::string::npos) {
                st.ip = rest.substr(sp + 1);
                st.ssid = trim(rest.substr(0, sp));
            } else {
                st.ssid = rest;
            }
            return st;
        }
        if (l.rfind("not connected", 0) == 0) {
            st.known = true;
            st.text = l;
            return st;
        }
    }
    return st;
}

// ---- `wifi list`: " 1* davesoffice", " 2  other net   (no password)", "(* = connected)", "no saved networks" ----
struct Saved {
    std::string ssid;
    bool connected = false;
    bool noPassword = false;
};

inline std::vector<Saved> parseList(const std::vector<std::string> &lines) {
    std::vector<Saved> out;
    for (const std::string &raw : lines) {
        std::string l = trim(raw);
        size_t i = 0;
        while (i < l.size() && l[i] >= '0' && l[i] <= '9') i++;
        if (i == 0 || i >= l.size()) continue;                    // not a numbered row
        Saved s;
        s.connected = l[i] == '*';
        std::string name = trim(l.substr(i + 1));
        const std::string np = "(no password)";
        if (endsWith(name, np)) {
            s.noPassword = true;
            name = trim(name.substr(0, name.size() - np.size()));
        }
        if (name.empty()) continue;
        s.ssid = name;
        out.push_back(s);
    }
    return out;
}

// ---- `wifi scan`: "<ssid padded to 32> <rssi> dBm  ch <n>  <security padded to 14>[  [saved]]" ----
struct Found {
    std::string ssid, security;
    int rssi = 0, channel = 0;
    bool saved = false;
};

inline std::vector<Found> parseScan(const std::vector<std::string> &lines) {
    std::vector<Found> out;
    for (const std::string &raw : lines) {
        std::string l = trim(raw);
        size_t dbm = l.find(" dBm");
        if (l.size() <= 32 || dbm == std::string::npos || dbm < 32) continue;    // "scanning...", "no networks found", ...
        Found f;
        f.ssid = trim(l.substr(0, 32));
        f.rssi = std::atoi(trim(l.substr(32, dbm - 32)).c_str());
        size_t ch = l.find("ch", dbm);
        if (ch == std::string::npos) continue;
        f.channel = std::atoi(trim(l.substr(ch + 2)).c_str());
        std::string rest = trim(l.substr(ch + 2));
        size_t sp = rest.find(' ');                               // after the channel number
        rest = sp == std::string::npos ? std::string() : trim(rest.substr(sp));
        const std::string tag = "[saved]";
        if (endsWith(rest, tag)) {
            f.saved = true;
            rest = trim(rest.substr(0, rest.size() - tag.size()));
        }
        f.security = rest;
        if (!f.ssid.empty()) out.push_back(f);
    }
    return out;
}

// A string as one quoted argument of a shell command: "..." with \" and \\ escaped.
inline std::string quote(const std::string &s) {
    std::string q = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') q += '\\';
        q += c;
    }
    return q + "\"";
}

// Anything that is clearly not joinable with a WPA2 password. The Pico's security text is unreliable (it
// reads a bit field as a number and calls WPA2 "ENTERPRISE"), so only OPEN and WEP are ruled out here.
inline bool clearlyNotWpa2(const std::string &security) {
    return security == "OPEN" || security == "WEP";
}

}  // namespace wifiparse
