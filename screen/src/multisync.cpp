#include "multisync.h"

#include <SD.h>
#include <deque>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include "acornlist.h"
#include "catalog.h"
#include "ftpget.h"
#include "listfiles.h"
#include "machines.h"
#include "picofavs.h"
#include "play.h"
#include "touch.h"
#include "webp/decode.h"
#include "wifinet.h"

extern Pico pico;

namespace {
const char *CHANGES = "/launcher/acorn-changes.json";
const char *C64_TXT = "/launcher/c64.txt";
SemaphoreHandle_t mu_;
struct Guard { Guard() { xSemaphoreTake(mu_, portMAX_DELAY); } ~Guard() { xSemaphoreGive(mu_); } };
String progress_, message_, why_;
uint8_t changed_ = 0;
std::vector<uint32_t> titles_;
std::vector<rules::Change> changes_;        // under mu_
uint32_t nextFlush_ = 0, nextPics_ = 0, nextC64_ = 20000;
volatile bool c64Now_ = false, c64Looked_ = false;
std::deque<uint32_t> want_;                 // pictures asked for by an open page

void setProgress(const String &s) { Guard g; progress_ = s; }
void say(const String &s) { Guard g; message_ = s; }
void touched(int si, uint16_t entry) { Guard g; if (titles_.size() < 64) titles_.push_back((uint32_t)si << 16 | entry); }
int sectionOf(const String &sec) { for (int i = 0; i < 4; i++) if (sec == ACORN_DIRS[i]) return i; return -1; }
String local(const String &key) { return String(ACORN_LOC) + "/" + key + ".txt"; }

// ------------------------------------------------------------------ what waits to be saved
void keepChanges() {                        // under mu_
    JsonDocument d;
    JsonArray a = d.to<JsonArray>();
    for (const rules::Change &c : changes_) {
        JsonArray x = a.add<JsonArray>();
        x.add(c.id); x.add(c.field); x.add(c.value); x.add(c.base);
    }
    String o;
    serializeJson(d, o);
    writeFile(CHANGES, o.c_str(), o.length());
}

void addChange(const std::string &id, const std::string &field, const std::string &value, const std::string &onCard) {
    Guard g;
    rules::addChange(changes_, id, field, value, onCard);
    keepChanges();
    nextFlush_ = millis() + 1500;           // several taps go together
}

void dropChange(const rules::Change &c) {   // done, unless it was changed again meanwhile
    Guard g;
    for (size_t i = 0; i < changes_.size(); i++) {
        rules::Change &x = changes_[i];
        if (x.id != c.id || x.field != c.field) continue;
        if (x.value == c.value) changes_.erase(changes_.begin() + i);
        else x.base = c.value;
        break;
    }
    keepChanges();
}

bool readRecord(const char *sec, uint16_t entry, char letter, JsonDocument &out) {      // as last copied
    size_t len;
    char *t = slurp(local(String(sec) + "/" + letter).c_str(), len);
    if (!t) return false;
    std::vector<Line> lines;
    splitLines(t, lines);
    bool ok = false;
    for (const Line &l : lines) if (l.entry == entry) { ok = !deserializeJson(out, l.json, l.len); break; }
    free(t);
    return ok;
}

// ------------------------------------------------------------------ the list
// id TAB title TAB flags TAB disk TAB letter TAB line below the title: main.cpp's sections 4-7 read it (catalog.cpp)
bool rebuildIndex(int si) {
    const char *sec = ACORN_DIRS[si];
    bool disks = si == 3;
    struct Row { String folder, low, line; };
    std::vector<Row> rows;
    for (const char *c = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ_"; *c; c++) {
        vTaskDelay(1);
        size_t len;
        char *t = slurp(local(String(sec) + "/" + *c).c_str(), len);
        if (!t) continue;
        std::vector<Line> lines;
        splitLines(t, lines);
        JsonDocument f;                     // only what the index needs: the records have long texts
        for (const char *k : {"title", "adding", "more", "tested", "folder", "publisher", "disk"}) f[k] = true;
        for (const Line &l : lines) {
            JsonDocument r;
            if (deserializeJson(r, l.json, l.len, DeserializationOption::Filter(f))) continue;
            if ((r["adding"] | false) || (disks && !(r["more"] | false))) continue;
            String title = ascii(r["title"] | ""), low = title;
            low.toLowerCase();
            // a disk's letter file is its number's hundreds: the page sorts and jumps by its title
            String folder = r["folder"] | "0";
            if (disks) { char x = title.length() ? toupper((unsigned char)title[0]) : '0'; folder = String(x >= 'A' && x <= 'Z' ? x : '0'); }
            int disk = disks ? l.entry : (int)(r["disk"] | 0);
            String sub = str(r["publisher"]) ? squeeze(ascii(r["publisher"])) : disks ? "Disk " + String(l.entry) : String("");
            rows.push_back({folder, low, String(l.entry) + "\t" + title + "\t" + (str(r["tested"]) ? "T" : "") + "\t" + disk + "\t" +
                                             folder + "\t" + sub});
        }
        free(t);
    }
    std::sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) { return a.folder != b.folder ? a.folder < b.folder : a.low < b.low; });
    Buf out;
    out.add("", 0);
    for (const Row &r : rows) { out.add(r.line.c_str(), r.line.length()); out.add("\n", 1); }
    String path = String("/launcher/") + sec + ".idx";
    size_t len = 0;
    char *was = slurp(path.c_str(), len);
    bool same = was && len == out.n && !memcmp(was, out.p, out.n);
    free(was);
    if (same) return false;
    if (!writeFile(path, out.p, out.n)) return false;
    Serial.printf("acorn: %s.idx made, %u titles\n", sec, (unsigned)rows.size());
    return true;
}

String shotPath(const char *sec, uint16_t entry) { return entryPath(Section(sec, sec), entry, ART_SHOT); }

// A letter file as the card has it now. A title whose picture changed loses this screen's copy: it is fetched again.
void processLetter(const String &key, Buf &now, uint8_t &mask) {
    int si = sectionOf(key.substring(0, key.indexOf('/')));
    if (si < 0) return;
    struct Had { long rev; String media; };
    std::map<uint16_t, Had> had;
    size_t len;
    auto mediaOf = [](const Line &l) {
        JsonDocument f, d;
        f["media"] = f["title"] = true;                  // another title under the number has other pictures
        deserializeJson(d, l.json, l.len, DeserializationOption::Filter(f));
        String m;
        serializeJson(d, m);
        return m;
    };
    if (char *t = slurp(local(key).c_str(), len)) {
        std::vector<Line> lines;
        splitLines(t, lines);
        for (const Line &l : lines) had[l.entry] = {l.rev, mediaOf(l)};
        free(t);
    }
    Buf copy;
    copy.add(now.p ? now.p : "", now.n);
    std::vector<Line> lines;
    if (now.p) splitLines(now.p, lines);
    int looked = 0;
    for (const Line &l : lines) {
        if (++looked % 16 == 0) vTaskDelay(1);
        auto h = had.find(l.entry);
        if (h == had.end() || h->second.rev == l.rev) continue;
        touched(si, l.entry);
        if (h->second.media == mediaOf(l)) continue;
        String p = shotPath(ACORN_DIRS[si], l.entry);
        TouchBusGuard g;
        if (SD.exists(p)) SD.remove(p);
    }
    writeFile(local(key), copy.p, copy.n);
    mask |= 1 << si;
}

// false: the file is there but can't be read, which is not the same as no copy yet
bool readVersions(const String &path, Versions &v) {
    size_t len;
    if (char *t = slurp(path.c_str(), len)) { parseVersions(t, v); free(t); return true; }
    return !exists(path);
}

bool syncAcorn() {
    ListScope scope(ACORN_LIST);
    if (!machinesMayRead()) return false;
    Buf b;
    if (remoteRead("version.txt", b) != RD_OK) return false;        // a board without the Acorns: no list
    Versions remote, have;
    parseVersions(b.p, remote);
    String text(b.p), vpath = String(ACORN_LOC) + "/version.txt", mpath = String(ACORN_LOC) + "/pending.mask";
    if (!readVersions(vpath, have)) return false;
    if (remote.top == have.top) return true;
    Serial.printf("acorn: the list is at version %ld, this screen's at %ld\n", remote.top, have.top);
    auto at = [](Versions &v, const String &k) { return v.keys.count(k) ? v.keys[k] : -1L; };
    String spath = String(ACORN_LOC) + "/system.json";
    if (!exists(spath) || at(remote, "system") != at(have, "system")) {
        if (remoteRead("system.json", b) != RD_OK) return false;
        writeFile(spath, b.p, b.n);
    }
    uint8_t mask = 0;                       // the indexes to make again; kept, in case this is cut off
    size_t len, logEnd = 0;
    if (char *t = slurp(mpath.c_str(), len)) { mask = atoi(t); free(t); }
    if (!(have.top > 0 && remote.top > have.top &&
          quickSync(ACORN_LOC, remote, have, logEnd, [&](const String &k, Buf &c) { processLetter(k, c, mask); }))) {
        Buf none;
        remoteRead("changes.log", none, (size_t)-2, &logEnd);
        std::vector<String> todo;
        for (auto &kv : remote.keys) if (kv.first != "system" && (kv.second != at(have, kv.first) || remote.top < have.top)) todo.push_back(kv.first);
        int n = 0;
        for (const String &key : todo) {
            setProgress("Acorn titles " + String(++n) + " of " + String((unsigned)todo.size()));
            if (remoteRead(key + ".txt", b) != RD_OK) { setProgress(""); return false; }
            processLetter(key, b, mask);
            have.keys[key] = remote.keys[key];      // kept after each: a restart goes on from here
            writeVersions(vpath, have);
            String m(mask);
            writeFile(mpath, m.c_str(), m.length());
        }
    }
    for (int i = 0; i < 4; i++) if ((mask & 1 << i) && rebuildIndex(i)) { Guard g; changed_ |= 1 << i; }
    writeFile(vpath, text.c_str(), text.length());
    writeFile(mpath, "0", 1);
    if (logEnd) { String o(logEnd); writeFile(String(ACORN_LOC) + "/log.off", o.c_str(), o.length()); }
    nextPics_ = 0;
    setProgress("");
    return true;
}

// ------------------------------------------------------------------ its pictures: over WiFi, a second's worth at a time
bool fetchPicture(int si, uint16_t entry, bool &stop) {
    const char *sec = ACORN_DIRS[si];
    String path = shotPath(sec, entry);
    if (exists(path)) return false;
    char base[48];
    snprintf(base, sizeof base, "media/%s/%02u/%u/", sec, entry / 100, entry);
    Buf b;
    ReadResult r = remoteReadFtp(String(base) + ART_ICON_FILE, b);
    if (r == RD_FAIL) { stop = true; return false; }
    if (r == RD_OK && b.n == ICON_BYTES) { if (!writeIcon(sec, entry, b.p, b.n)) { stop = true; return false; } }
    r = remoteReadFtp(String(base) + ART_SHOT_FILE, b);
    if (r == RD_FAIL) { stop = true; return false; }
    if (r != RD_OK) return false;
    if (!writeFile(path, b.p, b.n)) { stop = true; return false; }  // tried again later, not counted as done
    return true;                                            // last: with it the title counts as done
}

struct { String key; std::vector<uint16_t> todo; size_t at = 0; long version = 0; bool any = false; } job_;

void pictures() {
    bool stop = false;
    for (;;) {                                              // an open page's first
        uint32_t w;
        { Guard g; if (want_.empty()) break; w = want_.front(); want_.pop_front(); }
        ListScope scope(ACORN_LIST);
        if (fetchPicture(w >> 16, w & 0xffff, stop)) touched(w >> 16, w & 0xffff);
        if (stop) break;
    }
    if (stop || (int32_t)(millis() - nextPics_) < 0) { ftpClose(); return; }
    String ppath = String(ACORN_LOC) + "/pictures.txt";     // letter file -> the version its pictures were fetched for
    uint32_t t0 = millis();
    if (!job_.key.length()) {
        Versions have, done;
        if (!readVersions(String(ACORN_LOC) + "/version.txt", have) || !readVersions(ppath, done)) { nextPics_ = millis() + 60000; return; }
        for (auto &kv : have.keys)
            if (kv.first != "system" && !(done.keys.count(kv.first) && done.keys[kv.first] == kv.second)) { job_.key = kv.first; job_.version = kv.second; break; }
        if (!job_.key.length()) { nextPics_ = millis() + 60000; setProgress(""); ftpClose(); return; }
        job_.todo.clear();
        job_.at = 0;
        size_t len;
        if (char *t = slurp(local(job_.key).c_str(), len)) {
            std::vector<Line> lines;
            splitLines(t, lines);
            JsonDocument f;
            f["media"]["screen"] = true;
            for (const Line &l : lines) {
                JsonDocument d;
                if (!deserializeJson(d, l.json, l.len, DeserializationOption::Filter(f)) && d["media"]["screen"].size()) job_.todo.push_back(l.entry);
            }
            free(t);
        }
    }
    int si = sectionOf(job_.key.substring(0, job_.key.indexOf('/')));
    while (si >= 0 && job_.at < job_.todo.size() && millis() - t0 < 1000 && playState() != PLAY_RUNNING) {
        ListScope scope(ACORN_LIST);
        job_.any |= fetchPicture(si, job_.todo[job_.at], stop);
        if (stop) break;
        job_.at++;
    }
    if (stop) { nextPics_ = millis() + 60000; setProgress(""); ftpClose(); return; }
    if (si < 0 || job_.at >= job_.todo.size()) {
        Versions done;
        if (!readVersions(ppath, done)) { nextPics_ = millis() + 60000; ftpClose(); return; }   // noted next time
        done.keys[job_.key] = job_.version;
        if (done.top < 0) done.top = 0;
        writeVersions(ppath, done);
        if (job_.any) { Guard g; changed_ |= 0x20 << si; }      // new icons (bits 5-7; disks have none): once a letter file
        job_.any = false;
        job_.key = "";
    } else setProgress("Acorn pictures: " + job_.key);
}

// ------------------------------------------------------------------ the C64's games: the files in the card's C64/
struct Kept { uint16_t id; String title, picture, files; };
void readC64(std::vector<Kept> &v) {
    size_t len;
    char *t = slurp(C64_TXT, len);
    if (!t) return;
    for (char *p = t; p && *p;) {
        char *e = strchr(p, '\n');
        if (e) *e = 0;
        char *a = strchr(p, '\t'), *b = a ? strchr(a + 1, '\t') : nullptr, *c = b ? strchr(b + 1, '\t') : nullptr;
        if (c) { *a = *b = *c = 0; v.push_back({(uint16_t)atoi(p), a + 1, b + 1, c + 1}); }
        p = e ? e + 1 : nullptr;
    }
    free(t);
}

// A WebP at most maxW x maxH as RGB565 (free() it).
uint16_t *decodeWebp(const Buf &b, int maxW, int maxH, int &w, int &h) {
    WebPDecoderConfig c;
    if (!WebPInitDecoderConfig(&c) || WebPGetFeatures((const uint8_t *)b.p, b.n, &c.input) != VP8_STATUS_OK) return nullptr;
    float k = std::min({1.0f, (float)maxW / c.input.width, (float)maxH / c.input.height});
    w = std::max(1, (int)(c.input.width * k));
    h = std::max(1, (int)(c.input.height * k));
    uint16_t *px = (uint16_t *)ps_malloc((size_t)w * h * 2);
    if (!px) return nullptr;
    c.options.use_scaling = 1;
    c.options.scaled_width = w;
    c.options.scaled_height = h;
    c.output.colorspace = MODE_RGB_565;                     // in the ESP32's byte order: WEBP_SWAP_16BIT_CSP
    c.output.is_external_memory = 1;
    c.output.u.RGBA.rgba = (uint8_t *)px;
    c.output.u.RGBA.stride = w * 2;
    c.output.u.RGBA.size = (size_t)w * h * 2;
    bool ok = WebPDecode((const uint8_t *)b.p, b.n, &c) == VP8_STATUS_OK;
    WebPFreeDecBuffer(&c.output);
    if (ok) return px;
    free(px);
    return nullptr;
}

// The page's picture (<w><h><pixels>, .565) and the list's icon, from the card's WebP.
bool c64Picture(uint16_t id, const String &name) {
    Buf b;
    FtpResult r = ftpRead(pico.address().c_str(), std::string("/Launcher/c64/pictures/") + name.c_str(), 0, false,
                          [&](const void *d, size_t k) { return b.add(d, k); }, nullptr);
    if (r != FTP_OK) return false;
    int w, h;
    if (uint16_t *px = decodeWebp(b, ART_C64_W, ART_C64_H, w, h)) {
        Buf o;
        uint16_t head[2] = {(uint16_t)w, (uint16_t)h};
        o.add(head, 4);
        o.add(px, (size_t)w * h * 2);
        writeFile(entryPath(Section("c64", "c64"), id, ".565"), o.p, o.n);
        free(px);
    } else return true;                                     // not a picture this decoder reads: don't ask again
    if (uint16_t *px = decodeWebp(b, ART_ICON_W, ART_ICON_H, w, h)) {
        static uint16_t icon[ART_ICON_W * ART_ICON_H];
        for (uint16_t &x : icon) x = 0x0843;
        for (int y = 0; y < h; y++) memcpy(icon + ((ART_ICON_H - h) / 2 + y) * ART_ICON_W + (ART_ICON_W - w) / 2, px + y * w, w * 2);
        writeIcon("c64", id, (const char *)icon, sizeof icon);
        free(px);
    }
    return true;
}

bool syncC64() {
    ListScope scope(ACORN_LIST);                            // for the one FTP connection
    if (!machinesMayRead()) return false;
    rules::Lines names, pics;
    std::string text;
    bool ftp = wifiUp() && ftpList(pico.address().c_str(), "/C64", text) == FTP_OK;
    if (ftp) {
        names = rules::listed(text);
        if (ftpList(pico.address().c_str(), "/Launcher/c64/pictures", text) == FTP_OK) pics = rules::listed(text);
    } else {                                                // over Bluetooth: the names, the first 128 of them
        std::vector<String> l;
        String err;
        if (!pico.command("ls C64", l, err)) return false;
        for (const String &x : l) {
            if (x.startsWith("ERROR")) return false;
            names.push_back(x.c_str());
        }
    }
    std::vector<Kept> kept;
    readC64(kept);
    std::map<String, Kept> was;
    uint16_t next = 1;
    for (const Kept &k : kept) { was[k.title] = k; next = std::max<int>(next, k.id + 1); }
    String txt, idx;
    for (const rules::Game &g : rules::games(names, pics)) {
        Kept k{0, g.title.c_str(), "", rules::joined(g.files, "|").c_str()};
        auto w = was.find(k.title);                         // its number stays, for its icon and picture
        k.id = w == was.end() ? next++ : w->second.id;
        String had = w == was.end() ? String("") : w->second.picture;
        k.picture = !ftp ? had : g.picture.c_str();
        if (ftp && k.picture != had) {
            setProgress("C64 pictures: " + k.title);
            if (k.picture.length()) { if (!c64Picture(k.id, k.picture)) k.picture = ""; }
            else { TouchBusGuard bus; SD.remove(entryPath(Section("c64", "c64"), k.id, ".565")); }
            Guard gg;
            changed_ |= 0x10;
        }
        txt += String(k.id) + "\t" + k.title + "\t" + k.picture + "\t" + k.files + "\n";
        String kinds;
        for (const std::string &f : g.files) { String x = rules::kindOf(f); if (kinds.indexOf(x) < 0) kinds += (kinds.length() ? ", " : "") + x; }
        char l = toupper((unsigned char)g.title[0]);
        idx += String(k.id) + "\t" + ascii(k.title.c_str()) + "\t\t0\t" + (l >= 'A' && l <= 'Z' ? l : '0') + "\t" + kinds + "\n";
    }
    setProgress("");
    size_t len = 0;
    char *old = slurp(C64_TXT, len);
    bool same = old && txt == old;
    free(old);
    if (!same) {
        writeFile(C64_TXT, txt.c_str(), txt.length());
        writeFile("/launcher/c64.idx", idx.c_str(), idx.length());
        Guard g;
        changed_ |= 0x10;
    }
    c64Looked_ = true;
    return true;
}
}  // namespace

// ------------------------------------------------------------------ for the UI
bool acornSystem(rules::System &out) {
    size_t len;
    char *t = slurp((String(ACORN_LOC) + "/system.json").c_str(), len);
    if (!t) return false;
    JsonDocument d;
    bool ok = !deserializeJson(d, t, len);
    free(t);
    if (ok) out = rules::parseSystem(d.as<JsonObjectConst>());
    return ok && !out.machines.empty();
}

char acornLetter(const char *sec, uint16_t entry, const char *folder) {
    return !strcmp(sec, "disks") ? '0' + entry / 100 % 10 : folder && *folder ? *folder : '0';
}

bool acornRecord(const char *sec, uint16_t entry, char letter, JsonDocument &out) {
    if (!readRecord(sec, entry, letter, out)) return false;
    std::string id = std::string(sec) + "/" + std::to_string(entry);
    Guard g;
    for (const rules::Change &c : changes_) if (c.id == id && c.field != "fav") rules::withField(out.as<JsonObject>(), c.field, c.value);
    return true;
}

bool acornIsFav(const String &id) {
    {
        Guard g;
        for (const rules::Change &c : changes_) if (c.field == "fav" && c.id == id.c_str()) return !c.value.empty();
    }
    return isFav(id);
}

void acornSetFav(const String &id, bool on) { addChange(id.c_str(), "fav", on ? "true" : "", isFav(id) ? "true" : ""); }

void acornChange(const char *sec, uint16_t entry, char letter, const char *field, const std::string &value) {
    JsonDocument d;
    if (!readRecord(sec, entry, letter, d)) return;
    addChange(std::string(sec) + "/" + std::to_string(entry), field, value, rules::norm(d[field]));
}

int acornPending() { Guard g; return changes_.size(); }
String acornWhy() { Guard g; return why_; }

bool acornFlush(String &why) {
    ListScope scope(ACORN_LIST, 10000);
    if (!scope.mine) { why = "the list is being copied"; return false; }
    std::vector<rules::Change> todo;
    { Guard g; todo = changes_; }
    std::vector<std::string> ids;
    for (const rules::Change &c : todo) if (std::find(ids.begin(), ids.end(), c.id) == ids.end()) ids.push_back(c.id);
    String err;
    std::vector<String> l;
    bool favs = false;
    for (const std::string &id : ids) {
        size_t slash = id.find('/');
        String sec = id.substr(0, slash).c_str();
        uint16_t entry = atoi(id.c_str() + slash + 1);
        bool fields = false;
        for (const rules::Change &c : todo) {
            if (c.id != id) continue;
            if (c.field != "fav") { fields = true; continue; }
            if (!pico.command(String("fav acorn ") + (c.value.empty() ? "remove " : "add ") + id.c_str(), l, err)) { why = err; return false; }
            for (const String &x : l) if (x.startsWith("ERROR")) { why = x; return false; }
            dropChange(c);
            favs = true;
        }
        if (!fields) continue;
        // the record as the card has it now, this screen's changes put into it
        bool saved = false;
        for (int attempt = 0; attempt < 2 && !saved; attempt++) {
            char letter = 0;                                // its letter file: by this screen's copy
            if (sec == "disks") letter = acornLetter("disks", entry, nullptr);
            else for (const char *c = "0ABCDEFGHIJKLMNOPQRSTUVWXYZ"; *c && !letter; c++) { JsonDocument d; if (readRecord(sec.c_str(), entry, *c, d)) letter = *c; }
            if (!letter) { why = "the title isn't in the list any more"; break; }
            if (!pico.command("lib acorn get " + sec + "/" + entry + " " + letter, l, err, 10000)) { why = err; return false; }
            long rev = -1;
            JsonDocument d;
            for (const String &x : l) {
                int a = x.indexOf(String(entry) + "\t"), b = a < 0 ? -1 : x.indexOf('\t', a + String(entry).length() + 1);
                if (b > 0 && !deserializeJson(d, x.c_str() + b + 1)) rev = x.substring(x.indexOf('\t', a) + 1, b).toInt();
            }
            if (rev < 0) { why = "the title couldn't be read from the card"; return false; }
            bool any = false;
            std::vector<rules::Change> put;
            for (const rules::Change &c : todo) {
                if (c.id != id || c.field == "fav") continue;
                std::string on = rules::norm(d[c.field]);
                if (rules::mayPut(c, on)) { if (on != c.value) { rules::withField(d.as<JsonObject>(), c.field, c.value); any = true; } }
                else say("Not saved for " + ascii(d["title"] | "") + ": another launcher changed it (" + c.field.c_str() + ")");
                put.push_back(c);
            }
            String r;
            if (any) {
                String body;
                serializeJson(d, body);
                if (!sendRecord(sec.c_str(), entry, letter, body, rev, r, err)) { why = err.length() ? err : String("the card refused it"); return false; }
                if (r.indexOf("CHANGED") >= 0) continue;        // changed this moment: read it again
                if (r.indexOf("OK ") < 0) { why = r; return false; }
            }
            for (const rules::Change &c : put) dropChange(c);
            saved = true;
        }
        if (!saved) return false;
    }
    if (favs) favsFetch(pico);
    why = "";
    { Guard g; why_ = ""; }
    return true;
}

bool c64Entry(uint16_t id, C64Entry &out) {
    std::vector<Kept> v;
    readC64(v);
    for (const Kept &k : v) {
        if (k.id != id) continue;
        out.id = id;
        out.picture = k.picture;
        out.files.clear();
        for (int a = 0; a <= (int)k.files.length();) {
            int b = k.files.indexOf('|', a);
            if (b < 0) b = k.files.length();
            if (b > a) out.files.push_back(k.files.substring(a, b));
            a = b + 1;
        }
        return true;
    }
    return false;
}

// ------------------------------------------------------------------ the task's side
void multisyncBegin() {
    mu_ = xSemaphoreCreateMutex();
    size_t len;
    if (char *t = slurp(CHANGES, len)) {
        JsonDocument d;
        if (!deserializeJson(d, t, len))
            for (JsonArrayConst x : d.as<JsonArrayConst>()) changes_.push_back({x[0] | "", x[1] | "", x[2] | "", x[3] | ""});
        free(t);
    }
}

void multisyncCheck() { syncAcorn(); }

void multisyncWork() {
    if (playState() == PLAY_RUNNING || !pico.available()) return;
    if (acornPending() && (int32_t)(millis() - nextFlush_) >= 0) {
        nextFlush_ = millis() + 5000;
        rules::Now n;
        String why;
        if (!machinesAsk(n, why)) {}
        else if ((why = rules::writeBlock(n).c_str()).length() == 0 && acornFlush(why)) syncAcorn();
        Guard g;
        why_ = why;
    }
    if (c64Now_ || (int32_t)(millis() - nextC64_) >= 0) {
        c64Now_ = false;
        nextC64_ = millis() + (syncC64() ? 300000 : 60000);
        ftpClose();
        return;
    }
    pictures();
}

void multisyncC64() { c64Now_ = true; }
void multisyncPicture(int section, uint16_t entry) { Guard g; want_.push_back((uint32_t)section << 16 | entry); }
String multisyncProgress() { Guard g; return progress_; }
String multisyncTakeMessage() { Guard g; String m = message_; message_ = ""; return m; }
uint8_t multisyncTakeChanged() { Guard g; uint8_t c = changed_; changed_ = 0; return c; }
std::vector<uint32_t> multisyncTakeTitles() { Guard g; std::vector<uint32_t> t; t.swap(titles_); return t; }
bool multisyncC64Looked() { return c64Looked_; }
