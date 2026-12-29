// Parsing the Pico's `bt list` reply for the Controllers page. Plain C++ (no Arduino types) so it is tested on the
// PC: tools/esp32_parse_test. The reply, one line per controller (Pico bluetooth.c / mcu_hw.c):
//   pad <id> <bt|usb> <address> <battery %|-> <power 0 battery|1 charging|2 full on cable> <connected|connecting> <name...>
// plus "scanning" while a Bluetooth search runs and "no controllers" if there is nothing.
#pragma once
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

namespace padparse {

struct Pad {
    std::string id;             // "b0" (Bluetooth) or "u3" (USB): what `bt disconnect` takes
    bool bluetooth = false;
    std::string address;        // a Bluetooth address, or vid:pid for USB
    int battery = -1;           // percent, -1 = not known (only PS4 controllers report it)
    int power = 0;              // 0 on battery, 1 charging, 2 full on the cable
    bool connected = false;     // false: still connecting
    std::string name;           // "PS4 Controller", "Keyboard", ...
};

struct List {
    std::vector<Pad> pads;
    bool scanning = false;
    bool answered = false;      // the reply looked like a `bt list` reply at all
};

inline List parseList(const std::vector<std::string> &lines) {
    List out;
    for (const std::string &raw : lines) {
        std::string l = raw;
        while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
        size_t s = l.find_first_not_of(' ');
        if (s == std::string::npos) continue;
        l = l.substr(s);
        if (l == "scanning") { out.scanning = out.answered = true; continue; }
        if (l == "no controllers") { out.answered = true; continue; }
        if (l.rfind("pad ", 0) != 0) continue;
        std::istringstream in(l.substr(4));
        Pad p;
        std::string link, bat, power, state;
        if (!(in >> p.id >> link >> p.address >> bat >> power >> state)) continue;
        std::getline(in, p.name);
        size_t n = p.name.find_first_not_of(' ');
        p.name = n == std::string::npos ? std::string() : p.name.substr(n);
        p.bluetooth = link == "bt";
        p.battery = bat == "-" ? -1 : std::atoi(bat.c_str());
        p.power = std::atoi(power.c_str());
        p.connected = state == "connected";
        out.pads.push_back(p);
        out.answered = true;
    }
    return out;
}

}  // namespace padparse
