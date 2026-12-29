#include "listfiles.h"

#include <SD.h>
#include <esp_rom_crc.h>
#include <mbedtls/base64.h>
#include <set>
#include <freertos/semphr.h>

#include "catalog.h"
#include "ftpget.h"
#include "machines.h"
#include "touch.h"
#include "wifinet.h"

const ListPlace AMIGA_LIST = {"/Launcher/library/", "lib"}, ACORN_LIST = {"/Launcher/acorn/", "lib acorn"};
static const ListPlace *place_ = &AMIGA_LIST;
static Pico *pico_;
static const size_t PIECE = 3072;           // lib read's largest piece (Pico ble2b55+; an older one sends 768)
static const size_t WPIECE = 150;           // lib write: base64 of it fits a 256-character command line
static SemaphoreHandle_t mu_;
ListScope::ListScope(const ListPlace &p, uint32_t waitMs) {
    mine = xSemaphoreTakeRecursive(mu_, waitMs == UINT32_MAX ? portMAX_DELAY : pdMS_TO_TICKS(waitMs)) == pdTRUE;
    was = place_;
    if (mine) place_ = &p;
}
ListScope::~ListScope() { if (mine) { place_ = was; xSemaphoreGiveRecursive(mu_); } }
void listFilesBegin(Pico &pico) { pico_ = &pico; if (!mu_) mu_ = xSemaphoreCreateRecursiveMutex(); }

ReadResult remoteReadFtp(const String &rel, Buf &out) {
    out.clear();
    if (!wifiUp() || !machinesMayRead()) return RD_FAIL;
    FtpResult r = ftpRead(pico_->address().c_str(), std::string(place_->folder) + rel.c_str(), 0, false,
                          [&](const void *d, size_t k) { return out.add(d, k); }, nullptr);
    return r == FTP_OK ? RD_OK : r == FTP_NOFILE ? RD_NOFILE : RD_FAIL;
}

// ------------------------------------------------------------------ the Pico's files, by "lib read"

// from `start` (the pieces' offsets are the file's); total: the file's size
ReadResult remoteRead(const String &rel, Buf &out, size_t start, size_t *total) {
    out.clear();
    if (wifiUp() && machinesMayRead()) {  // whole files by FTP over WiFi (Bluetooth took hours for a big change, 2026-12-13); on any failure
                     // (or a missing file: `lib read` tells a missing list apart) the way below
        bool sizeOnly = start == (size_t)-2;
        size_t size = 0;
        FtpResult r = ftpRead(pico_->address().c_str(), std::string(place_->folder) + rel.c_str(),
                              sizeOnly ? 0 : start, sizeOnly, [&](const void *d, size_t k) { return out.add(d, k); },
                              &size);
        if (r == FTP_OK) {
            if (total) *total = size;
            return RD_OK;
        }
        out.clear();
    }
    size_t off = start, size = (size_t)-1;
    int tries = 0;
    static uint8_t data[PIECE + 8];
    static char b64[4200];
    while (off < size) {
        std::vector<String> lines;
        String err;
        if (!pico_->command(String(place_->command) + " read " + rel + " " + String((unsigned long)off) + " " + String((unsigned)PIECE), lines,
                            err, 10000)) {
            if (++tries > 3) return RD_FAIL;
            continue;
        }
        bool any = false, sized = false;
        for (const String &l : lines) {
            int d = l.indexOf("DATA ");
            if (d >= 0) {               // a piece; a console message landing in it spoils its CRC: asked again
                unsigned long o, n, crc;
                if (sscanf(l.c_str() + d, "DATA %lu %lu %lx %4199s", &o, &n, &crc, b64) == 4 && o == off && n <= PIECE) {
                    size_t got = 0;
                    if (mbedtls_base64_decode(data, sizeof data, &got, (const unsigned char *)b64, strlen(b64)) == 0 &&
                        got == n && esp_rom_crc32_le(0, data, n) == crc) {
                        if (!out.add(data, n)) return RD_FAIL;
                        off += n;
                        any = true;
                    }
                }
                continue;
            }
            if (l.indexOf("ERROR: no such file") >= 0) return RD_NOFILE;
            if (l.indexOf("unknown command") >= 0 || l.indexOf("usage: lib") >= 0 || l.indexOf("no title list") >= 0)
                return RD_NOLIST;
            int k = l.indexOf("OK ");
            if (k >= 0 && isdigit((unsigned char)l[k + 3])) {
                size = strtoul(l.c_str() + k + 3, nullptr, 10);
                sized = true;
                if (total) *total = size;
            }
        }
        if (!sized || (!any && off < size)) {
            if (++tries > 3) return RD_FAIL;
        } else
            tries = 0;
    }
    return RD_OK;
}

// ------------------------------------------------------------------ this screen's card
void makeDirs(const String &full) {
    for (int at = 1; (at = full.indexOf('/', at)) >= 0; at++) SD.mkdir(full.substring(0, at));
}

bool writeFile(const String &path, const char *d, size_t n) {
    String tmp = path + ".tmp";
    File f;
    {
        TouchBusGuard g;
        makeDirs(path);
        if (SD.exists(tmp)) SD.remove(tmp);
        f = SD.open(tmp, FILE_WRITE);
    }
    if (!f) return false;
    size_t done = 0;
    while (done < n) {              // in pieces, so the touch task gets the bus between them
        TouchBusGuard g;
        size_t k = f.write((const uint8_t *)d + done, std::min((size_t)4096, n - done));
        if (!k) break;
        done += k;
    }
    TouchBusGuard g;
    f.close();
    if (done != n) { SD.remove(tmp); return false; }
    if (SD.exists(path)) SD.remove(path);
    bool ok = SD.rename(tmp, path);
    // a slow card: the SD driver busy-waits while it writes, and this task (priority 1, CPU 0) never blocks between
    // files, so CPU 0's idle task starved and the task watchdog reset the screen (resistive, 512 MB card, 2026-12-10)
    vTaskDelay(1);
    return ok;
}

bool exists(const String &path) { TouchBusGuard g; return SD.exists(path); }

// an icon into its slot in /launcher/<section>.icp (a file of RGB565 icons, entry id * ICON_BYTES; artsize.h)
bool writeIcon(const char *sec, uint16_t id, const char *d, size_t n) {
    String p = String("/launcher/") + sec + ART_ICONS;
    TouchBusGuard g;
    File f = SD.open(p, "r+");
    if (!f && !SD.exists(p)) f = SD.open(p, FILE_WRITE);    // only a new one: this mode empties a file
    if (!f) return false;
    size_t at = (size_t)id * ICON_BYTES, sz = f.size();
    if (sz < at) {                      // a new number past the end: blank slots up to it
        static const uint8_t zero[512] = {0};
        f.seek(sz);
        while (sz < at) { size_t k = std::min((size_t)512, at - sz); f.write(zero, k); sz += k; }
    }
    f.seek(at);
    bool ok = f.write((const uint8_t *)d, n) == n;
    f.close();
    vTaskDelay(1);                      // CPU 0's idle task runs (task watchdog), see writeFile
    return ok;
}

// UTF-8 to the board font's ASCII, as build_esp32_card.py's ascii_text(): quotes, dashes and Latin-1 letters folded,
// anything else dropped
String ascii(const char *s) {
    String o;
    if (!s) return o;
    o.reserve(strlen(s));
    static const char *latin = "AAAAAA?CEEEEIIII?NOOOOO??UUUUY??aaaaaa?ceeeeiiii?nooooo??uuuuy?y";
    for (const unsigned char *p = (const unsigned char *)s; *p;) {
        uint32_t c;
        if (*p < 0x80) { c = *p++; }
        else if ((*p & 0xE0) == 0xC0 && p[1]) { c = ((*p & 0x1F) << 6) | (p[1] & 0x3F); p += 2; }
        else if ((*p & 0xF0) == 0xE0 && p[1] && p[2]) { c = ((*p & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F); p += 3; }
        else if ((*p & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) { p += 4; continue; }
        else { p++; continue; }
        if (c == '\t') { o += ' '; continue; }
        if (c == '\r') continue;
        if (c < 0x80) { o += (char)c; continue; }
        switch (c) {
        case 0x2018: case 0x2019: o += '\''; continue;
        case 0x201C: case 0x201D: o += '"'; continue;
        case 0x2013: case 0x2014: o += '-'; continue;
        case 0x2026: o += "..."; continue;
        case 0xDF: o += "ss"; continue;
        case 0xE6: o += "ae"; continue;
        case 0xC6: o += "AE"; continue;
        case 0xF8: o += 'o'; continue;
        case 0xD8: o += 'O'; continue;
        case 0x153: o += "oe"; continue;
        case 0xA0: o += ' '; continue;
        }
        if (c >= 0xC0 && c <= 0xFF && latin[c - 0xC0] != '?') o += latin[c - 0xC0];
    }
    return o;
}

String squeeze(const String &s) {          // " ".join(s.split())
    String o;
    bool sp = false;
    for (size_t i = 0; i < s.length(); i++) {
        char c = s[i];
        if (c == ' ' || c == '\n' || c == '\t') { sp = o.length() > 0; continue; }
        if (sp) { o += ' '; sp = false; }
        o += c;
    }
    return o;
}

bool str(JsonVariantConst v) { return v.is<const char *>() && strlen(v.as<const char *>()) > 0; }

// ------------------------------------------------------------------ versions
void parseVersions(const char *t, Versions &v) {
    v.top = -1;
    v.keys.clear();
    bool first = true;
    for (const char *p = t; p && *p;) {
        const char *e = strchr(p, '\n');
        String l = e ? String(p).substring(0, e - p) : String(p);
        l.trim();
        if (first) { v.top = l.toInt(); first = false; }
        else {
            int sp = l.indexOf(' ');
            if (sp > 0) v.keys[l.substring(0, sp)] = l.substring(sp + 1).toInt();
        }
        p = e ? e + 1 : nullptr;
    }
}


// "<entry> TAB <rev> TAB <record>" lines of a letter file (pointing into t, which is changed: line ends become 0)
void splitLines(char *t, std::vector<Line> &out) {
    for (char *p = t; p && *p;) {
        char *e = strchr(p, '\n');
        if (e) *e = 0;
        char *t1 = strchr(p, '\t'), *t2 = t1 ? strchr(t1 + 1, '\t') : nullptr;
        if (t2) out.push_back({(uint16_t)atoi(p), atol(t1 + 1), t2 + 1, strlen(t2 + 1)});
        p = e ? e + 1 : nullptr;
    }
}

// The copy's versions as version.txt has them ("<top>" then "<key> <version>" lines).
void writeVersions(const String &path, const Versions &v) {
    String o = String(v.top) + "\n";
    for (auto &kv : v.keys) o += kv.first + " " + String(kv.second) + "\n";
    writeFile(path, o.c_str(), o.length());
}

// ------------------------------------------------------------------ a record changed here, into the list
// The record in pieces (lib write: a command line holds ~150 bytes of it), then lib put at the rev it was read at.
// r: the Pico's OK / ERROR line; false when it could not be sent (err says why).
bool sendRecord(const char *section, uint16_t entry, char letter, const String &body, long rev, String &r, String &err) {
    char name[24];
    snprintf(name, sizeof name, "s%08lx.json", (unsigned long)esp_random());
    std::vector<String> lines2;
    for (size_t off = 0; off < body.length(); off += WPIECE) {
        size_t n = std::min(WPIECE, body.length() - off);
        unsigned char b64[256];
        size_t olen = 0;
        mbedtls_base64_encode(b64, sizeof b64, &olen, (const unsigned char *)body.c_str() + off, n);
        b64[olen] = 0;
        lines2.clear();
        if (!pico_->command(String(place_->command) + " write " + name + " " + String((unsigned)off) + " " + (const char *)b64, lines2, err))
            return false;
        bool ok = false;
        for (const String &l : lines2) if (l.indexOf("OK ") >= 0) ok = true;
        if (!ok) { err = ""; return false; }
    }
    lines2.clear();
    String cmd = String(place_->command) + " put " + section + "/" + entry + " " + letter + " " + rev + " " + name;
    if (!pico_->command(cmd, lines2, err, 15000)) return false;
    for (const String &l : lines2) if (l.indexOf("OK ") >= 0 || l.indexOf("ERROR") >= 0) r = l;
    return true;
}

// The quick way, when only a few titles changed since this screen's copy: the new lines of the Pico's changes.log
// (from where this screen got to, kept in log.off) name them, and each comes alone with "lib get", patched into the
// screen's copy of its letter file. False (nothing changed here) when the log does not account for every version in
// between, there are many changes, or a read fails: the caller then copies the whole letter files.
static const size_t QUICK_MAX = 24;

bool quickSync(const char *LOC, const Versions &remote, const Versions &local, size_t &logEnd,
               const std::function<void(const String &, Buf &)> &process) {
    String opath = String(LOC) + "/log.off";
    size_t len;
    char *t = slurp(opath.c_str(), len);
    if (!t) return false;
    size_t from = strtoul(t, nullptr, 10);
    free(t);
    Buf log;
    size_t total = 0;
    if (remoteRead("changes.log", log, from, &total) != RD_OK) return false;
    logEnd = total;
    std::vector<String> keys;                 // the letter files changed, in order
    std::vector<std::pair<String, uint16_t>> titles;
    std::set<long> seen;                      // a set: a screen far behind has thousands (a vector + find took
                                              // ~30 s and the task watchdog restarted the screen, 2026-12-13)
    for (char *p = log.p; p && *p;) {
        char *e = strchr(p, '\n');
        if (e) *e = 0;
        long v;
        char op[8], key[16];
        unsigned e2;
        if (sscanf(p, "%ld %7s %15s %u", &v, op, key, &e2) == 4 && v > local.top && v <= remote.top) {
            seen.insert(v);
            if (!strcmp(key, "system")) { p = e ? e + 1 : nullptr; continue; }   // system.json: syncOnce reads it
            if (std::find(keys.begin(), keys.end(), String(key)) == keys.end()) keys.push_back(key);
            std::pair<String, uint16_t> tk(key, (uint16_t)e2);
            if (std::find(titles.begin(), titles.end(), tk) == titles.end()) titles.push_back(tk);
        if (titles.size() > QUICK_MAX) return false;   // many changes: the slow way, no need to count them all
        }
        p = e ? e + 1 : nullptr;
    }
    if ((long)seen.size() != remote.top - local.top || titles.size() > QUICK_MAX) return false;
    for (const String &key : keys)            // only letter files this screen has a copy of
        if (!exists(String(LOC) + "/" + key + ".txt")) return false;
    // each title as the list has it now, or gone from that letter file
    std::map<String, std::map<uint16_t, String>> now;     // key -> entry -> its line ("" = not there)
    for (const auto &tk : titles) {
        String sec = tk.first.substring(0, tk.first.indexOf('/'));
        char letter = tk.first[tk.first.length() - 1];
        std::vector<String> lines;
        String err;
        if (!pico_->command(String(place_->command) + " get " + sec + "/" + tk.second + " " + letter, lines, err, 10000)) return false;
        String want = String(tk.second) + "\t", got;
        bool answered = false;
        for (const String &l : lines) {
            int at = l.indexOf(want);
            if (at == 0) {
                int js = l.indexOf('\t', want.length());
                JsonDocument d;
                if (js < 0 || deserializeJson(d, l.c_str() + js + 1)) return false;   // spoilt: the slow way
                got = l;
                answered = true;
            } else if (l.indexOf("ERROR: not found") >= 0) answered = true;
        }
        if (!answered) return false;
        now[tk.first][tk.second] = got;
    }
    // the screen's copies patched: a changed title's line replaced (or added), a gone one left out
    for (const String &key : keys) {
        String path = String(LOC) + "/" + key + ".txt";
        char *old = slurp(path.c_str(), len);
        if (!old) return false;
        std::map<uint16_t, String> &mine = now[key];
        Buf content;
        for (char *p = old; p && *p;) {
            char *e = strchr(p, '\n');
            size_t n = e ? (size_t)(e - p) : strlen(p);
            uint16_t entry = (uint16_t)atoi(p);
            auto m = mine.find(entry);
            if (m == mine.end()) { content.add(p, n); content.add("\n", 1); }
            else if (m->second.length()) { content.add(m->second.c_str(), m->second.length()); content.add("\n", 1); m->second = ""; }
            p = e ? e + 1 : nullptr;
        }
        free(old);
        for (auto &m : mine)                   // new in this letter file: at its end, as the Pico puts them
            if (m.second.length()) { content.add(m.second.c_str(), m.second.length()); content.add("\n", 1); }
        process(key, content);
    }
    Serial.printf("libsync: quick: %u title(s) in %u letter file(s)\n", (unsigned)titles.size(), (unsigned)keys.size());
    return true;
}

