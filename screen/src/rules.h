// What the screen knows about a multicore board's machines, Acorn titles and C64 games: the Android app's rules
// (android/.../play/Board.kt, AcornPlay.kt, library/AcornChanges.kt, C64Games.kt), without the network or the display.
// Plain C++, so test/rules_test.cpp runs it on the PC against the app's own test cases.
#pragma once
#include <ArduinoJson.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace rules {
using Str = std::string;
using Lines = std::vector<std::string>;
inline bool starts(const Str &s, const char *p) { return s.compare(0, strlen(p), p) == 0; }
inline bool has(const Str &s, const char *p) { return s.find(p) != Str::npos; }
inline Str trim(const Str &s) {
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == Str::npos ? "" : s.substr(a, b - a + 1);
}
inline Str hex2(int n) { char b[8]; snprintf(b, sizeof b, "%02x", n); return b; }
inline Str joined(const Lines &l, const char *sep = " ") {
    Str o;
    for (size_t i = 0; i < l.size(); i++) { if (i) o += sep; o += l[i]; }
    return o;
}

// ---------------------------------------------------------------- the board's machines
inline const char *coreName(const Str &id) {
    static const char *const n[][2] = {{"amiga", "Amiga"}, {"a500", "Amiga 500"}, {"beeb", "BBC Micro"}, {"master", "BBC Master"},
        {"electron", "Electron"}, {"atom", "Atom"}, {"c64", "Commodore 64"}, {"rescue", "rescue core"}};
    for (auto &x : n) if (id == x[0]) return x[1];
    return id.empty() ? "?" : id.c_str();
}
// Both Amiga cores: disks, settings and resets work on either ("a500": the exact 68000, docs/core-68000.md).
inline bool isAmiga(const Str &id) { return id == "amiga" || id == "a500"; }
// The core for a machine that system.json's "cores" puts on the exact one, with settings `o` (the title's own too): that
// one, unless they need what it hasn't: a 68020, AGA, or Kickstart 3.x (the A1200's, which needs a 68020).
inline const char *coreFor(bool exact, const std::vector<std::pair<char, int>> &o, const std::map<int, Str> &kickstarts) {
    int t = 0, c = 0, k = 0;
    for (auto &x : o) { if (x.first == 'T') t = x.second; if (x.first == 'C') c = x.second; if (x.first == 'K') k = x.second; }
    auto ks = kickstarts.find(k);
    return exact && t == 0 && c != 3 && !(ks != kickstarts.end() && starts(ks->second, "3")) ? "a500" : "amiga";
}
inline bool isAcorn(const Str &id) { return id == "beeb" || id == "master" || id == "electron" || id == "atom"; }

struct Now {
    Str running;                    // "" = none, error says why
    bool shares = false;            // the card can be used while this Acorn runs
    bool onlyAmiga = false;         // an Amiga board with its own firmware: no `machine` command
    Str error;
};

inline Now parseMachine(const Lines &lines) {
    Now n;
    for (const Str &l : lines) if (has(l, "unknown command")) { n.running = "amiga"; n.onlyAmiga = true; return n; }
    for (const Str &l : lines) {
        if (n.running.empty() && starts(l, "running: ")) { n.running = trim(l.substr(9)); n.running = n.running.substr(0, n.running.find(' ')); }
        if (starts(l, "card shared")) n.shares = true;
    }
    if (n.running.empty()) {
        bool stuck = false, none = false;
        for (const Str &l : lines) { stuck |= has(l, "did not hand over"); none |= has(l, "no acorn-tango core is running"); }
        n.error = stuck ? "The board got stuck while changing machine. Switch its power off and on."
                : none ? "No machine is running on the board. If this stays, switch its power off and on."
                : lines.empty() ? "The Pico doesn't say which machine runs" : joined(lines);
    }
    return n;
}

// Why the card can't be written now: "" it can, "atom" / "acorn" it would restart that machine, else what is wrong.
inline Str writeBlock(const Now &n) {
    if (n.running.empty()) return n.error.empty() ? "the board doesn't say which machine runs" : n.error;
    if (!isAcorn(n.running)) return "";
    if (n.running == "atom") return "atom";
    return n.shares ? "" : "acorn";
}
inline bool mayRead(const Now &n) { return !isAcorn(n.running) || n.shares; }

// What a command needs of the board. Everything not named here is for the Amiga's own drives, settings and keyboard.
enum Need { ANY, READS_CARD, WRITES_CARD, AMIGA };
inline Need needOf(const Str &c) {
    auto verb = [&](const char *v) { size_t k = strlen(v); return c.compare(0, k, v) == 0 && (c.size() == k || c[k] == ' '); };
    for (const char *v : {"machine", "name", "version", "wifi", "bt", "update", "usb", "quiet", "help"}) if (verb(v)) return ANY;
    if (c.compare(0, 5, "name ") == 0) return WRITES_CARD;      // kept in the card's config.ini
    if (c == "fav" || c == "fav acorn") return READS_CARD;
    for (const char *v : {"padmap show", "padmap help", "lib version", "lib changes", "lib get", "lib read",
                          "lib acorn version", "lib acorn changes", "lib acorn get", "lib acorn read", "ls C64"})
        if (verb(v)) return READS_CARD;
    if (verb("lib") || verb("fav")) return WRITES_CARD;
    for (const char *v : {"padmap set ", "padmap clear "})          // a title's saved mapping: "padmap set games/12 ..."
        if (starts(c, v) && c.find('/') != Str::npos) return WRITES_CARD;
    return AMIGA;
}
// "" = the command may go out; `want`: the machine the job is for ("amiga" unless it says otherwise).
inline Str refuse(const Str &command, const Now &n, const Str &want) {
    Need need = needOf(command);
    if (need == ANY || n.onlyAmiga) return "";
    if (n.running.empty()) return n.error;
    if (need == READS_CARD) return mayRead(n) ? "" : Str("The ") + coreName(n.running) + " is running, and reading the card would restart it";
    if (need == WRITES_CARD) {
        Str b = writeBlock(n);
        return b.empty() ? "" : Str("The ") + coreName(n.running) + " is running, and saving would restart it: change to another machine first";
    }
    if (n.running == want || (want == "amiga" && isAmiga(n.running))) return "";
    return Str("The ") + coreName(n.running) + " is running, not the " + coreName(want) + (want == "amiga" ? ". Play changes the machine" : "");
}

// `update`: the installed number, and a newer or other one on the stick.
struct Update { bool known = false; Str text; int offered = 0; };
inline Update parseUpdate(const Lines &lines) {
    Update u;
    int installed = -1, release = -1;
    Str text, stick;
    for (const Str &l : lines) {
        if (starts(l, "installed ")) installed = atoi(l.c_str() + 10);
        else if (starts(l, "release ")) release = atoi(l.c_str() + 8);
        else if (starts(l, "text ")) text = trim(l.substr(5));
        else if (starts(l, "ERROR:") && !has(l, "no stick") && !has(l, "no update file")) stick = trim(l.substr(6));
    }
    if (installed < 0) return u;
    u.known = true;
    u.text = installed > 0 ? "Update " + std::to_string(installed) + " is installed." : "No update installed yet.";
    if (release >= 0 && release != installed) {
        u.text += " On the stick: update " + std::to_string(release) + (text.empty() ? "" : ", " + text);
        u.offered = release;
    } else if (!stick.empty()) u.text += " The stick: " + stick;
    return u;
}

// ---------------------------------------------------------------- the shell's prompts
// Several commands in one message, joined with "\r" (keys for an Acorn): each is answered with its own prompt.
inline int groupSize(const Str &command) { return (int)std::count(command.begin(), command.end(), '\r') + 1; }
// Every command of a (grouped) message said OK.
inline bool allOk(const Str &command, const Lines &lines) {
    int oks = 0;
    for (Str l : lines) {
        while (starts(l, "> ")) l = l.substr(2);
        if (starts(l, "ERROR") || starts(l, "usage")) return false;
        if (starts(l, "OK")) oks++;
    }
    return oks >= groupSize(command);
}

// ---------------------------------------------------------------- the Acorn list's system.json
struct Machine {
    Str id;
    long bootMs = 0, lineMs = 0, keyPauseMs = 0;
    bool fullReset = false, coproOff = false, grouped = false;
    std::map<char, std::pair<int, int>> keys;
};
struct System {
    std::map<Str, Machine> machines;
    long fullResetMs = 0, dinMs = 0;
    std::map<Str, Str> padPort{{"1", "2"}, {"2", "1"}};
};
inline long ms(JsonVariantConst v) { return lround((v | 0.0) * 1000); }
inline System parseSystem(JsonObjectConst o) {
    System s;
    s.fullResetMs = ms(o["full_reset_wait"]);
    s.dinMs = ms(o["din_wait"]);
    if (o["pad_port"].is<JsonObjectConst>()) {
        s.padPort.clear();
        for (JsonPairConst p : o["pad_port"].as<JsonObjectConst>()) s.padPort[p.key().c_str()] = p.value() | "";
    }
    for (JsonPairConst p : o["machines"].as<JsonObjectConst>()) {
        JsonObjectConst m = p.value();
        Machine x;
        x.id = p.key().c_str();
        x.bootMs = ms(m["boot"]); x.lineMs = ms(m["line"]); x.keyPauseMs = ms(m["key_pause"]);
        x.fullReset = !strcmp(m["reset"] | "", "full");
        x.coproOff = m["copro_off"] | false;
        x.grouped = m["grouped_keys"] | false;
        for (JsonPairConst k : m["keys"].as<JsonObjectConst>())
            if (strlen(k.key().c_str()) == 1) x.keys[k.key().c_str()[0]] = {k.value()[0] | 0, k.value()[1] | 0};
        s.machines[x.id] = x;
    }
    return s;
}

// ---------------------------------------------------------------- an Acorn title's record
struct Start { Lines lines; bool shift = false; bool ok = false; };
inline Str machineOf(JsonObjectConst rec) { return rec["machine"] | (rec["profile"] | "beeb"); }
inline Start startOf(JsonObjectConst rec, const Str &machine) {
    Start s;
    JsonVariantConst v = rec["start"];
    if (machine == "electron" && !rec["start_electron"].isNull()) v = rec["start_electron"];
    JsonObjectConst o = v;
    if (o.isNull()) return s;
    s.ok = true;
    for (JsonVariantConst l : o["type"].as<JsonArrayConst>()) s.lines.push_back(l | "");
    s.shift = o["shift"] | false;
    return s;
}
inline bool operator==(const Start &a, const Start &b) { return a.lines == b.lines && a.shift == b.shift && a.ok == b.ok; }
// Only lists the disk: it doesn't start by itself.
inline bool onlyLists(const Start &s) {
    static const Str cat = "OS.\"CAT\"";
    return !s.lines.empty() && s.lines.back().size() >= cat.size() && s.lines.back().compare(s.lines.back().size() - cat.size(), cat.size(), cat) == 0;
}
// Shows on the Beeb's or Master's screen what it sees of the joystick.
inline Start joystickTest() {
    Start s;
    s.ok = true;
    s.lines = {"10 CLS:PRINT TAB(0,4)\"FIRE  LEFT/RIGHT  UP/DOWN\"",
               "20 PRINT TAB(0,6);ADVAL(0)AND3;TAB(6,6);ADVAL(1)DIV256;\"   \";TAB(18,6);ADVAL(2)DIV256;\"   \":GOTO 20", "RUN"};
    return s;
}
struct DiskFile {
    Str name, line;
    int load = 0, exec = 0;
    bool basic = false;
    bool runs() const { return basic || (exec >= 0x100 && exec < 0x8000); }
};
inline std::vector<DiskFile> filesOf(JsonObjectConst disk) {
    std::vector<DiskFile> v;
    for (JsonVariantConst a : disk["files"].as<JsonArrayConst>()) {
        DiskFile f;
        f.name = a[0] | ""; f.load = a[2] | 0; f.exec = a[3] | 0; f.basic = (a[4] | 0) != 0; f.line = a[5] | "";
        if (!f.name.empty()) v.push_back(f);
    }
    return v;
}
// The line that starts one file of a disk (launcher/acorn/records.py `file_line`).
inline Str fileLine(JsonObjectConst disk, const DiskFile &f) {
    if (!f.line.empty()) return f.line;
    Str name = ":" + std::to_string(disk["drive"] | 0) + "." + f.name;
    int page = (f.load & 0xFF) == 0 && f.load >= 0xE00 && f.load <= 0x7000 ? f.load : 0x1900;
    char p[24];
    snprintf(p, sizeof p, "PA.=&%X:CH.\"", page);
    return Str(disk["insert"] | "") + ":" + (f.basic ? Str(p) + name + "\"" : "OS.\"RUN " + name + "\"");
}

typedef std::map<Str, std::map<Str, Str>> Controls;         // player -> input -> key code or joystick action
inline Controls controlsOf(JsonObjectConst rec) {
    Controls c;
    for (JsonPairConst p : rec["controls"].as<JsonObjectConst>())
        for (JsonPairConst i : p.value().as<JsonObjectConst>()) c[p.key().c_str()][i.key().c_str()] = i.value() | "";
    return c;
}

// ---------------------------------------------------------------- typing on an Acorn
constexpr int SHIFT = 0xE1, CTRL = 0xE0, CAPS = 0x39, RETURN = 0x28, BREAK = 0x45;
constexpr long BETWEEN_MS = 40;     // between two messages with keys: over WiFi they'd come faster than an Acorn looks

// The `key` commands that type a line with Return after it. False: the machine has no key for a character (err).
inline bool keyCommands(const Str &text, const Machine &m, Lines &out, Str &err) {
    for (char ch : text) {
        auto k = m.keys.find((char)toupper((unsigned char)ch));
        if (k == m.keys.end()) { err = Str("There is no key for \"") + ch + "\" on the " + coreName(m.id); return false; }
        if (k->second.second) out.push_back("key " + hex2(k->second.second) + " down");
        out.push_back("key " + hex2(k->second.first) + " tap");
        if (k->second.second) out.push_back("key " + hex2(k->second.second) + " up");
    }
    out.push_back("key " + hex2(RETURN) + " tap");
    return true;
}
// In one message each (the Pico's input buffer holds 256 bytes). The same key twice starts a new message, so that the
// machine sees it come up in between.
inline Lines grouped(const Lines &commands, size_t size = 180) {
    std::vector<Lines> out;
    Str last;
    for (const Str &c : commands) {
        bool tap = c.size() > 3 && c.compare(c.size() - 3, 3, "tap") == 0;
        size_t used = 0;
        if (!out.empty()) for (const Str &x : out.back()) used += x.size() + 1;
        if (out.empty() || (tap && c == last) || used + c.size() + 1 > size) out.push_back({});
        out.back().push_back(c);
        if (tap) last = c;
    }
    Lines r;
    for (const Lines &l : out) r.push_back(joined(l, "\r"));
    return r;
}
inline void add(Lines &to, const Lines &l) { to.insert(to.end(), l.begin(), l.end()); }
inline Str pause(long msec) { return "pause " + std::to_string(msec); }

// To a fresh BASIC prompt. full: its ROMs again too, which no Break does. The Atom gets a plain Break: with Ctrl it leaves
// its card interface off.
inline Lines resetCommands(const System &sys, const Machine &m, bool full) {
    Lines c = {"key " + hex2(CAPS) + " tap", "key " + hex2(SHIFT) + " tap", "key " + hex2(CTRL) + " tap", "key release"};
    if (full) add(c, {"reset", pause(sys.fullResetMs + m.bootMs)});
    else if (m.id == "atom") add(c, {"key " + hex2(BREAK) + " tap", "key release", pause(m.bootMs)});
    else add(c, {"key " + hex2(CTRL) + " down", "key " + hex2(BREAK) + " tap", "key release", pause(m.bootMs)});
    return c;
}
inline Lines breakKey() { return {"key " + hex2(BREAK) + " tap", "key release"}; }
inline Lines controlCommands(const System &sys, const Controls &c) {
    Lines out;
    for (auto &p : c) {
        auto port = sys.padPort.find(p.first);
        for (auto &i : p.second) out.push_back("padmap set " + (port == sys.padPort.end() ? p.first : port->second) + " " + i.first + " " + i.second);
    }
    return out;
}
// Everything one Play sends once its machine runs. fresh: its core was loaded just now.
inline bool playCommands(const System &sys, const Machine &m, const Start &start, const Controls &controls, bool copro, bool fresh,
                         Lines &out, Str &err) {
    out.push_back("padmap clear");                      // the last game's controls would press keys into this
    if (copro) out.push_back("set C 0");                // the games are for the machine without its co-processor
    add(out, resetCommands(sys, m, m.fullReset && (copro || !fresh)));
    for (size_t i = 0; i < start.lines.size(); i++) {
        Lines keys;
        if (!keyCommands(start.lines[i], m, keys, err)) return false;
        for (const Str &msg : m.grouped ? grouped(keys) : keys) { out.push_back(pause(std::max(m.keyPauseMs, BETWEEN_MS))); out.push_back(msg); }
        out.push_back("key release");
        if (start.shift || i + 1 < start.lines.size()) out.push_back(pause(m.lineMs));
    }
    if (start.shift) {
        // not while it still uses the card; Shift stays down for a while: the disk ROM looks at it late in the restart
        int dins = 0;
        if (!start.lines.empty()) for (size_t at = 0; (at = start.lines.back().find("DIN ", at)) != Str::npos; at += 4) dins++;
        add(out, {pause(sys.dinMs * dins), "key " + hex2(SHIFT) + " down", "key " + hex2(BREAK) + " tap", pause(2000), "key release"});
    }
    add(out, controlCommands(sys, controls));
    return true;
}

// ---------------------------------------------------------------- changes waiting for the card (AcornChanges.kt)
// value, base: JSON text, "" = nothing. base: what the card had when it was first changed here.
struct Change { Str id, field, value, base; };
inline Str norm(JsonVariantConst v) {
    if (v.isNull() || (v.is<bool>() && !v.as<bool>()) || (v.is<const char *>() && !*v.as<const char *>())) return "";
    if (v.is<JsonObjectConst>()) {                      // keys in order: another launcher may write them in its own
        if (!v.size()) return "";
        std::map<Str, Str> parts;
        for (JsonPairConst p : v.as<JsonObjectConst>()) {
            Str x = norm(p.value());
            parts[p.key().c_str()] = x.empty() ? "null" : x;
        }
        Str o = "{";
        for (auto &p : parts) {
            JsonDocument k;
            k.set(p.first);
            Str ks;
            serializeJson(k, ks);
            if (o.size() > 1) o += ",";
            o += ks + ":" + p.second;
        }
        return o + "}";
    }
    Str s;
    serializeJson(v, s);
    return s;
}
inline Str quoted(const Str &s) { if (s.empty()) return ""; JsonDocument d; d.set(s); return norm(d.as<JsonVariantConst>()); }
inline void withField(JsonObject rec, const Str &field, const Str &value) {
    if (value.empty()) { rec.remove(field); return; }
    JsonDocument v;
    if (!deserializeJson(v, value)) rec[field] = v;
}
inline bool mayPut(const Change &c, const Str &onCard) { return onCard == c.base || onCard == c.value; }
// one more change; one that goes back to what the card has falls out
inline void addChange(std::vector<Change> &all, const Str &id, const Str &field, const Str &value, const Str &onCard) {
    Str base = onCard;
    for (size_t i = 0; i < all.size(); i++)
        if (all[i].id == id && all[i].field == field) { base = all[i].base; all.erase(all.begin() + i); break; }
    if (value != base) all.push_back({id, field, value, base});
}

// ---------------------------------------------------------------- the C64 (docs/card-format-c64.md)
struct Game { Str title, picture; Lines files; };
inline Str lower(Str s) { for (char &c : s) c = (char)tolower((unsigned char)c); return s; }
inline Str ext(const Str &name) { size_t p = name.rfind('.'); return p == Str::npos ? "" : lower(name.substr(p + 1)); }
inline Str stem(const Str &name) { return name.substr(0, name.rfind('.')); }
inline int formOf(const Str &file) {                    // the quickest form first; -1 not a game
    Str e = ext(file);
    return e == "crt" ? 0 : e == "d64" ? 1 : e == "g64" ? 2 : e == "prg" ? 3 : -1;
}
inline const char *kindOf(const Str &file) { static const char *const k[] = {"Cartridge", "Disk", "Disk", "Program"}; int f = formOf(file); return f < 0 ? "?" : k[f]; }
inline Str gameKey(const Str &title) {
    Str o;
    for (unsigned char c : lower(title)) {
        if (c < 0x80 && (isalnum(c) || strchr(" !&'(),+-_.~", c)) && c) o += (char)c;
        else { char b[8]; snprintf(b, sizeof b, "%%%02X", c); o += b; }
    }
    return o;
}
// "<key>.<8 hex digits>.webp" -> key; "" when it isn't one
inline Str pictureKey(const Str &n) {
    if (n.size() < 15 || n.compare(n.size() - 5, 5, ".webp") || n[n.size() - 14] != '.') return "";
    for (size_t i = n.size() - 13; i < n.size() - 5; i++) if (!((n[i] >= '0' && n[i] <= '9') || (n[i] >= 'a' && n[i] <= 'f'))) return "";
    return n.substr(0, n.size() - 14);
}
inline std::vector<Game> games(const Lines &names, Lines pictures) {
    std::map<Str, Str> pics;
    std::sort(pictures.begin(), pictures.end());        // of two (two launchers at once) every launcher takes the last
    for (const Str &p : pictures) { Str k = pictureKey(p); if (!k.empty()) pics[k] = p; }
    std::map<Str, Lines> by;
    for (const Str &n : names) if (formOf(n) >= 0 && !stem(n).empty()) by[lower(stem(n))].push_back(n);
    std::vector<Game> out;
    for (auto &g : by) {
        Lines f = g.second;
        std::sort(f.begin(), f.end(), [](const Str &a, const Str &b) { int x = formOf(a), y = formOf(b); return x != y ? x < y : a < b; });
        Game x;
        x.title = stem(f[0]);
        x.files = f;
        auto p = pics.find(gameKey(x.title));
        if (p != pics.end()) x.picture = p->second;
        out.push_back(x);
    }
    return out;
}
constexpr long C64_BOOT_MS = 4000;
// Loads the disk's first program and starts it: R, shift-U and Enter wait in the C64's own keyboard buffer.
inline Lines c64Typing(const Str &line = "POKE631,82:POKE632,213:POKE633,13:POKE198,3:LOAD\"*\",8,1") {
    Lines o;
    for (char c : line + "\n") {
        bool shift = c == '"';
        int u = c >= 'A' && c <= 'Z' ? 0x04 + c - 'A' : c >= '1' && c <= '9' ? 0x1E + c - '1' : c == '0' ? 0x27 : c == '"' ? 0x1F :
                c == ' ' ? 0x2C : c == '\n' ? 0x28 : c == ',' ? 0x36 : c == ':' ? 0x33 : 0x30;
        if (shift) add(o, {"key " + hex2(SHIFT) + " down", pause(30)});
        add(o, {"key " + hex2(u) + " down", pause(60), "key " + hex2(u) + " up"});
        if (shift) o.push_back("key " + hex2(SHIFT) + " up");
        o.push_back(pause(40));
    }
    o.push_back("key release");
    return o;
}
// From a running C64 to the game: a cartridge or a running game would keep the C64 to itself, so out with it first.
inline Lines c64Play(const Str &file) {
    int f = formOf(file);
    if (f == 0) return {"mount 1 C64/" + file};
    if (f == 3) return {"eject 1", pause(C64_BOOT_MS), "mount 2 C64/" + file};
    Lines o = {"mount 0 C64/" + file, "eject 1", pause(C64_BOOT_MS)};
    add(o, c64Typing());
    return o;
}
// The names in an FTP folder listing ("-rw-... 1 a b <size> Mon dd hh:mm <name>").
inline Lines listed(const Str &text) {
    Lines out;
    size_t at = 0;
    while (at < text.size()) {
        size_t e = text.find('\n', at);
        if (e == Str::npos) e = text.size();
        Str l = trim(text.substr(at, e - at));
        at = e + 1;
        if (l.empty() || l[0] != '-') continue;
        size_t p = 0;
        for (int k = 0; k < 8 && p != Str::npos; k++) { p = l.find(' ', p); if (p != Str::npos) p = l.find_first_not_of(' ', p); }
        if (p != Str::npos) out.push_back(l.substr(p));
    }
    return out;
}
}  // namespace rules
