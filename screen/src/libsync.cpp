#include "libsync.h"

#include <ArduinoJson.h>
#include <SD.h>
#include <algorithm>
#include <set>
#include <esp_heap_caps.h>
#include <map>
#include <vector>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include "catalog.h"
#include "ftpget.h"
#include "listfiles.h"
#include "machines.h"
#include "multisync.h"
#include "wifinet.h"
#include "touch.h"

namespace {
const char *DIRS[4] = {"workbench", "games", "demos", "utils"};     // the screen's sections, in main.cpp's order
const char *LOC = "/launcher/lib";

struct Op {
    uint8_t kind;                    // 0 check the list, 1 a machine choice, 2 a slave update the Amiga finished,
                                     // 3 a title's floppy drives and disk plan
    char section[12];
    uint16_t entry;
    char letter;
    char profile[16];
    int8_t drives;                   // kind 3: 1-4, 0 none of its own
    char plan[160];                  // kind 3: its plan as JSON ([0,"ppDroids",-1]), "" none of its own
};

Pico *pico_;
QueueHandle_t q_;
SemaphoreHandle_t mu_;
volatile uint8_t changed_;
volatile bool active_;
bool refused_;                   // a machine choice was refused: the button follows the list after the next read
String msg_, progress_;
std::vector<uint32_t> titles_;   // titles whose page file was written (section index << 16 | entry), under mu_

void setProgress(const String &s) { xSemaphoreTake(mu_, portMAX_DELAY); progress_ = s; xSemaphoreGive(mu_); }
void setMessage(const String &s) { xSemaphoreTake(mu_, portMAX_DELAY); msg_ = s; xSemaphoreGive(mu_); }

// ------------------------------------------------------------------ the screen's files from a record
// (as tools/build_esp32_card.py makes them)

String idxLine(const char *sec, uint16_t id, JsonObjectConst r) {
    bool wb = !strcmp(sec, "workbench");
    char idb[8];
    snprintf(idb, sizeof idb, "%04u", id);
    String flags, sub;
    if (!wb) {
        if (r["aga"] | false) flags += 'A';
        if (!r["unsupported"].isNull()) flags += 'U';
        if (!r["warn"].isNull()) flags += 'W';
    }
    if (wb) sub = String(r["profile"] | "") + ", Kickstart " + String(r["kickstart"] | "");
    else if (!strcmp(sec, "games")) sub = squeeze(ascii(str(r["developer"]) ? r["developer"] : r["publisher"] | ""));
    else {
        String a = r["developer"] | "", b = r["year"] | "";
        sub = squeeze(ascii((a + (a.length() && b.length() ? ", " : "") + b).c_str()));
    }
    return String(idb) + '\t' + ascii(r["title"] | "") + '\t' + flags + '\t' + String((unsigned)r["disks"].size()) + '\t' +
           (wb ? String("") : String(r["folder"] | "")) + '\t' + sub;
}

void detailJson(const char *sec, JsonObjectConst r, JsonDocument &sys, String &out) {
    JsonDocument d;
    bool wb = !strcmp(sec, "workbench"), games = !strcmp(sec, "games");
    d["title"] = ascii(r["title"] | "");
    if (wb) {
        for (const char *k : {"profile", "kickstart", "about"})
            if (r[k].is<const char *>()) d[k] = ascii(r[k]);
        if (!r["options"].isNull()) d["options"] = r["options"];
    } else {
        d["key"] = r["key"];
        d["folder"] = r["folder"];
        d["lang"] = r["lang"] | "en";
        d["aga"] = r["aga"] | false;
    }
    JsonArray ds = d["disks"].to<JsonArray>();
    for (JsonVariantConst k : r["disks"].as<JsonArrayConst>()) {
        JsonObject o = ds.add<JsonObject>();
        o["l"] = k["label"];
        o["p"] = k["path"];
    }
    if (wb) {
        JsonArray h = d["hdd"].to<JsonArray>();
        if (r["hdd"].is<const char *>()) h.add(r["hdd"]);
        else for (JsonVariantConst x : r["hdd"].as<JsonArrayConst>()) h.add(x);
    } else {
        for (const char *k : {"profile", "options", "unsupported", "warn", "drives", "plan"})   // drives, plan: 2026-12-14
            if (!r[k].isNull()) d[k] = r[k];
        for (const char *k : {"description", "developer", "publisher", "year"})
            if ((games || strcmp(k, "publisher")) && str(r[k])) d[k] = ascii(r[k]);
        if (games && !r["links"].isNull()) d["links"] = r["links"];
        JsonObjectConst w = r["whd"];
        JsonObject sw = sys["whd"];
        if (!w.isNull() && !sw.isNull()) {              // Play WHDLoad: the hard-disk Workbench's machine and disks
            JsonObject o = d["whd"].to<JsonObject>();
            o["profile"] = sw["profile"];
            o["options"] = sw["options"];                       // a demo's own on top: its disk (demos.hdf), its memory
            for (JsonPairConst kv : w["options"].as<JsonObjectConst>()) o["options"][kv.key()] = kv.value();
            JsonArray hh = o["hdd"].to<JsonArray>();
            if (w["hdd"].size()) for (JsonVariantConst x : w["hdd"].as<JsonArrayConst>()) hh.add(x);
            else for (JsonVariant x : sw["hdd"].as<JsonArray>()) hh.add(x);
            o["adf"] = sw["adf"];
            JsonArray l = o["l"].to<JsonArray>();
            for (JsonVariantConst x : w["launch"].as<JsonArrayConst>()) {
                JsonObject e = l.add<JsonObject>();
                e["n"] = ascii(x["label"] | "");
                e["c"] = x["command"];
            }
            JsonObjectConst u = w["update"];
            if (!u.isNull()) {                            // a newer slave: its update floppy on the Tang's card
                String t;
                for (JsonVariantConst s : u["slaves"].as<JsonArrayConst>()) {
                    if (t.length()) t += "; ";
                    t += String(s["slave"] | "") + ": " + String(s["from"] | "") + " -> " + String(s["to"] | "");
                }
                JsonObject uo = o["u"].to<JsonObject>();
                uo["adf"] = u["adf"];
                uo["t"] = ascii(t.c_str());
            }
        }
    }
    if (games && !r["manual"].isNull()) {
        JsonObject m = d["manual"].to<JsonObject>();
        m["label"] = ascii(r["manual"]["label"] | "Manual");
        m["pages"] = r["manual"]["pages"];
    }
    serializeJson(d, out);
}

struct Had { long rev; String media, machine, idx; };

// what this screen had: rev, pictures ("media"), machine, and its line in the section's index
Had hadOf(const char *sec, const Line &l) {
    JsonDocument d;
    deserializeJson(d, l.json, l.len);
    JsonObjectConst r = d.as<JsonObjectConst>();
    Had h{l.rev, "", String(r["machine"] | ""), idxLine(sec, l.entry, r)};
    serializeJson(r["media"], h.media);
    return h;
}

struct Push { String section; uint16_t entry; String folder, machine; };
std::vector<Push> pushes;                     // machines chosen only on this screen: into the list after the copy

// the first copy (this screen's list at version 1 or none): every machine chosen on this screen before the list
// existed goes into it, when the list has none for that title
void collectLocalChoices(JsonDocument &ov) {
    if (ov.as<JsonObject>().size() == 0) return;
    const char *letters = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ_";
    for (int si = 1; si < 4; si++)
        for (const char *c = letters; *c; c++) {
            vTaskDelay(1);                  // a letter file read: CPU 0's idle task runs (task watchdog)
            String p = String(LOC) + "/" + DIRS[si] + "/" + *c + ".txt";
            if (!exists(p)) continue;
            size_t len;
            char *t = slurp(p.c_str(), len);
            if (!t) continue;
            std::vector<Line> lines;
            splitLines(t, lines);
            for (const Line &l : lines) {
                JsonDocument f, d;
                f["key"] = true;
                f["machine"] = true;
                f["folder"] = true;
                deserializeJson(d, l.json, l.len, DeserializationOption::Filter(f));
                const char *key = d["key"] | "";
                const char *mine = ov[key] | (const char *)nullptr;
                if (mine && d["machine"].isNull()) pushes.push_back({DIRS[si], l.entry, String(d["folder"] | ""), mine});
            }
            free(t);
        }
}

void fetchPictures(const char *sec, uint16_t id, JsonObjectConst media) {
    char base[40];
    snprintf(base, sizeof base, "media/%s/%02u/%u/", sec, id / 100, id);
    Section s(sec, sec);
    Buf b;
    for (JsonVariantConst n : media["screen"].as<JsonArrayConst>()) {
        const char *name = n | "";
        const char *ext = !strcmp(name, "cover-s.jpg") ? ".cvr" : !strcmp(name, "shot-s.jpg") ? ".scr" : nullptr;
        bool icon = !strcmp(name, "icon-s.565");
        if (!ext && !icon) continue;
        if (remoteRead(String(base) + name, b) != RD_OK) continue;
        if (icon) { if (b.n == ICON_BYTES) writeIcon(sec, id, b.p, b.n); }
        else writeFile(entryPath(s, id, ext), b.p, b.n);
    }
}

// ------------------------------------------------------------------ a check of the list
const int FORMAT = 2;            // this screen's copy: 2 = demos in catalogue order, manuals in games' files

// the games changed since version 1 (their files made by this screen): made again, now with their manual
void rewriteChangedGames(JsonDocument &sys) {
    const char *letters = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ_";
    Section s("games", "games");
    for (const char *c = letters; *c; c++) {
        vTaskDelay(1);                  // a letter file read: CPU 0's idle task runs (task watchdog)
        String p = String(LOC) + "/games/" + *c + ".txt";
        if (!exists(p)) continue;
        size_t len;
        char *t = slurp(p.c_str(), len);
        if (!t) continue;
        std::vector<Line> lines;
        splitLines(t, lines);
        for (const Line &l : lines) {
            if (l.rev <= 1) continue;
            JsonDocument d;
            if (deserializeJson(d, l.json, l.len)) continue;
            String j;
            detailJson("games", d.as<JsonObjectConst>(), sys, j);
            writeFile(entryPath(s, l.entry, ".json"), j.c_str(), j.length());
        }
        free(t);
    }
}
bool rebuildIndex(int si) {             // true if the index changed (the section needs reloading)
    const char *sec = DIRS[si];
    struct Row { String folder, low, line; uint16_t id; };
    std::vector<Row> rows;
    const char *letters = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ_";
    for (const char *c = letters; *c; c++) {
        vTaskDelay(1);                  // a letter file read: CPU 0's idle task runs (task watchdog)
        String p = String(LOC) + "/" + sec + "/" + *c + ".txt";
        if (!exists(p)) continue;
        size_t len;
        char *t = slurp(p.c_str(), len);
        if (!t) continue;
        std::vector<Line> lines;
        splitLines(t, lines);
        for (const Line &l : lines) {
            JsonDocument d;
            if (deserializeJson(d, l.json, l.len)) continue;
            JsonObjectConst r = d.as<JsonObjectConst>();
            String title = ascii(r["title"] | "");
            String low = title;
            low.toLowerCase();
            rows.push_back({String(r["folder"] | ""), low, idxLine(sec, l.entry, r), l.entry});
        }
        free(t);
    }
    bool wb = !strcmp(sec, "workbench"), demos = !strcmp(sec, "demos");
    std::sort(rows.begin(), rows.end(), [wb, demos](const Row &a, const Row &b) {
        if (wb) return a.id < b.id;                          // the Workbench set-ups in their own order
        if (a.folder != b.folder) return a.folder < b.folder;
        if (demos) return a.id < b.id;                       // the demos catalogue's order (numbers are its positions)
        return a.low < b.low;
    });
    Buf out;
    for (const Row &r : rows) { out.add(r.line.c_str(), r.line.length()); out.add("\n", 1); }
    // the same as it was (a machine choice, a description: nothing the list page shows): left alone, not reloaded
    String ipath = String("/launcher/") + sec + ".idx";
    size_t len = 0;
    char *was = slurp(ipath.c_str(), len);
    bool same = was && len == out.n && (out.n == 0 || !memcmp(was, out.p, out.n));
    free(was);
    if (same) return false;
    writeFile(ipath, out.p ? out.p : "", out.n);
    Serial.printf("libsync: %s.idx made again, %u titles\n", sec, (unsigned)rows.size());
    return true;
}

// what one sync changes, gathered over its letter files
struct Ctx {
    JsonDocument &sys;
    JsonDocument &ov;
    bool ovChanged;
    int written;
    uint8_t mask;
};

// a letter file as the list has it now (content: its new text): each title whose rev changed gets its detail file, its
// machine and (if its media changed) its pictures; the section's index is marked when a title came, went or its line
// changed. The copy of the letter file is written last.
void processLetter(const String &key, Buf &content, Ctx &c) {
    int slash = key.indexOf('/');
    String sec = key.substring(0, slash);
    int si = -1;
    for (int i = 0; i < 4; i++) if (sec == DIRS[i]) si = i;
    if (si < 0) return;
    String path = String(LOC) + "/" + key + ".txt";
    std::map<uint16_t, Had> old;                            // what this screen had
    bool hadFile = false;
    size_t len;
    if (char *t = slurp(path.c_str(), len)) {
        hadFile = true;
        std::vector<Line> lines;
        splitLines(t, lines);
        for (const Line &l : lines) old[l.entry] = hadOf(sec.c_str(), l);
        free(t);
    }
    Buf copy;
    copy.add(content.p, content.n);
    std::vector<Line> lines;
    splitLines(content.p, lines);
    Section s(sec.c_str(), sec.c_str());
    bool idxChanged = !hadFile || lines.size() != old.size();
    unsigned looked = 0;
    for (const Line &l : lines) {
        if (++looked % 16 == 0) vTaskDelay(1);              // CPU 0's idle task runs (task watchdog), see writeFile
        auto o = old.find(l.entry);
        if (o == old.end()) idxChanged = true;
        String jpath = entryPath(s, l.entry, ".json");
        if (o != old.end() && o->second.rev == l.rev && exists(jpath)) continue;      // unchanged
        if (!hadFile && l.rev == 1 && exists(jpath)) continue;  // as made with this screen's card (version 1)
        JsonDocument d;
        if (deserializeJson(d, l.json, l.len)) continue;
        JsonObjectConst r = d.as<JsonObjectConst>();
        if (o != old.end() && idxLine(sec.c_str(), l.entry, r) != o->second.idx) idxChanged = true;
        String j;
        detailJson(sec.c_str(), r, c.sys, j);
        writeFile(jpath, j.c_str(), j.length());
        if (si != 0) {
            const char *key2 = r["key"] | "";
            const char *m = r["machine"] | (const char *)nullptr;
            const char *was = c.ov[key2] | (const char *)nullptr;
            // copies: ArduinoJson keeps a const char* as a pointer, and these point into the record (freed next)
            if (m && (!was || strcmp(m, was))) { c.ov[String(key2)] = String(m); c.ovChanged = true; }
            else if (!m && was) {
                if (o != old.end() && o->second.machine.length()) { c.ov.remove(key2); c.ovChanged = true; }  // cleared elsewhere
                else pushes.push_back({sec, l.entry, String(r["folder"] | ""), was});        // chosen only here
            }
        }
        String media;
        serializeJson(r["media"], media);
        if (o == old.end() || o->second.media != media || !hadFile) fetchPictures(sec.c_str(), l.entry, r["media"]);
        c.written++;
        xSemaphoreTake(mu_, portMAX_DELAY);               // an open page of it is shown again (libsyncTakeTitles)
        if (titles_.size() < 64) titles_.push_back(((uint32_t)si << 16) | l.entry);
        xSemaphoreGive(mu_);
    }
    if (c.ovChanged) {              // the machine choices before the copy: a sync cut off after the copy (version.txt
        String o;                   // not yet written) skips this letter file next time, and its choices were lost
        serializeJson(c.ov, o);     // (the 10", 2026-12-08: Alien Inspiration stayed A500)
        writeFile("/launcher/overrides.json", o.c_str(), o.length());
    }
    writeFile(path, copy.p, copy.n);
    if (idxChanged) c.mask |= 1 << si;
}

void syncOnce() {
    ListScope amiga(AMIGA_LIST);
    if (!machinesMayRead()) return;             // an Acorn that doesn't share the card: reading it would restart it
    Buf b;
    ReadResult rr = remoteRead("version.txt", b);
    if (rr == RD_NOLIST || rr == RD_NOFILE) { active_ = false; return; }
    if (rr != RD_OK) return;
    active_ = true;
    Versions remote, local;
    parseVersions(b.p, remote);
    String vpath = String(LOC) + "/version.txt";
    String remoteText(b.p);
    size_t len;
    if (char *t = slurp(vpath.c_str(), len)) { parseVersions(t, local); free(t); }
    else if (exists(vpath)) return;             // there but not readable: not the same as no copy yet
    // this screen's copy as an older libsync made it: upgraded once (see the end)
    String fpath = String(LOC) + "/format.txt";
    bool upgrade = true;
    if (char *t = slurp(fpath.c_str(), len)) { upgrade = atoi(t) < FORMAT; free(t); }
    else if (exists(fpath)) return;
    if (remote.top == local.top && remote.top >= 0 && !upgrade) return;
    Serial.printf("libsync: the list is at version %ld, this screen's copy at %ld%s\n", remote.top, local.top,
                  upgrade ? " (the copy is upgraded too)" : "");

    JsonDocument sys;                                    // the system's machine set-up (machines, Play WHDLoad)
    String spath = String(LOC) + "/system.json";
    // its version: version.txt's "system" line, since 'lib system' (2026-12-08); a change: read again, machines too
    long sysNow = remote.keys.count("system") ? remote.keys["system"] : 0;
    long sysHad = local.keys.count("system") ? local.keys["system"] : 0;
    bool sysChanged = false;
    if (!exists(spath) || remote.top < local.top || sysNow != sysHad) {
        if (remoteRead("system.json", b) == RD_OK) { writeFile(spath, b.p, b.n); sysChanged = true; }
        else if (sysNow != sysHad) return;               // not read: next time (version.txt is not written)
    }
    if (char *t = slurp(spath.c_str(), len)) { deserializeJson(sys, t, len); free(t); }

    JsonDocument ov;                                     // the machine chosen per game, as the list has it
    if (char *t = slurp("/launcher/overrides.json", len)) { deserializeJson(ov, t, len); free(t); }
    Ctx c{sys, ov, false, 0, 0};
    // the sections whose index a cut-off sync still owes (pending.mask, written by the slow way below)
    String mpath = String(LOC) + "/pending.mask";
    if (char *t = slurp(mpath.c_str(), len)) { c.mask |= (uint8_t)atoi(t); free(t); }
    size_t logEnd = 0;
    int letters = 0;
    bool quick = !upgrade && local.top > 0 && remote.top > local.top && quickSync(LOC, remote, local, logEnd, [&](const String &k, Buf &b2) { processLetter(k, b2, c); });
    if (!quick) {
        // the slow way: every letter file whose version changed, whole (the log's end first, so the quick way can
        // start from there next time; a change made meanwhile makes it fall back once more, never miss anything)
        Buf none;
        remoteRead("changes.log", none, (size_t)-2, &logEnd);
        std::vector<String> todo;
        for (auto &kv : remote.keys)
            if (kv.first != "system" &&
                (local.keys.count(kv.first) == 0 || local.keys[kv.first] != kv.second || remote.top < local.top))
                todo.push_back(kv.first);
        for (const String &key : todo) {
            setProgress("Updating titles " + String(++letters) + " of " + String((unsigned)todo.size()));
            if (remoteRead(key + ".txt", b) != RD_OK) { Serial.printf("libsync: %s not read\n", key.c_str()); return; }
            processLetter(key, b, c);
            // progress kept after each letter file (2026-12-13): a screen far behind takes an hour over Bluetooth,
            // and a restart used to start again from the first letter. The copy's top stays the old one, so the
            // next sync takes the slow way again, for the letter files not done yet; their indexes are owed.
            local.keys[key] = remote.keys[key];
            writeVersions(vpath, local);
            String m(c.mask);
            writeFile(mpath, m.c_str(), m.length());
            Serial.printf("libsync: %s done (%d of %u), internal heap %u free, largest %u\n", key.c_str(), letters,
                          (unsigned)todo.size(), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                          (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
        }
    }
    uint8_t mask = c.mask;
    if (upgrade) {                  // format 2: demos in the catalogue's order, a game's manual in its file
        rewriteChangedGames(sys);
        mask = 0x0f;
    }
    uint8_t reload = 0;
    for (int i = 0; i < 4; i++)
        if ((mask & (1 << i)) && rebuildIndex(i)) reload |= 1 << i;
    if (c.ovChanged) reload |= 0x80;        // machine choices only: no page is left
    if (sysChanged) reload |= 0x40;         // the machines (system.json): the UI reads them again
    mask = reload;
    if (upgrade) collectLocalChoices(ov);   // machines chosen here before the list existed: into it
    if (c.ovChanged) {
        String o;
        serializeJson(ov, o);
        writeFile("/launcher/overrides.json", o.c_str(), o.length());
    }
    writeFile(vpath, remoteText.c_str(), remoteText.length());       // last: a cut-off copy is done again
    writeFile(mpath, "0", 1);                                         // the indexes are rebuilt: none owed
    if (logEnd) { String o(logEnd); writeFile(String(LOC) + "/log.off", o.c_str(), o.length()); }
    if (upgrade) { String f(FORMAT); writeFile(fpath, f.c_str(), f.length()); }
    Serial.printf("libsync: version %ld, %s, %d title(s) written\n", remote.top,
                  quick ? "quick" : (String(letters) + " letter file(s)").c_str(), c.written);
    setProgress("");
    if (mask) changed_ |= mask;
    // machines chosen only on this screen: into the list, one by one (each its own lib put)
    std::vector<Push> todoPush;
    todoPush.swap(pushes);
    std::vector<String> seenP;
    for (const Push &p : todoPush) {
        String id = p.section + "/" + p.entry;
        if (std::find(seenP.begin(), seenP.end(), id) != seenP.end()) continue;    // found twice: put once
        seenP.push_back(id);
        Serial.printf("libsync: machine %s for %s/%u (chosen on this screen) into the list\n", p.machine.c_str(),
                      p.section.c_str(), p.entry);
        libsyncSetMachine(p.section.c_str(), p.entry, p.folder.c_str(), p.machine);
    }
}

// ------------------------------------------------------------------ a machine chosen here, into the list
void setMachine(const Op &op) {
    ListScope amiga(AMIGA_LIST);
    String path = String(LOC) + "/" + op.section + "/" + op.letter + ".txt";
    size_t len;
    char *t = slurp(path.c_str(), len);
    if (!t) { setMessage("Machine kept on this screen only"); return; }
    std::vector<Line> lines;
    splitLines(t, lines);
    String body, key, before, title;               // before: the machine the list has for it (to go back to if refused)
    long rev = -1;
    for (const Line &l : lines) {
        if (l.entry != op.entry) continue;
        JsonDocument d;
        if (deserializeJson(d, l.json, l.len)) break;
        key = d["key"] | "";
        before = d["machine"] | "";
        title = ascii(d["title"] | "");
        if (op.profile[0]) d["machine"] = op.profile;
        else d.remove("machine");
        serializeJson(d, body);
        rev = l.rev;
        break;
    }
    free(t);
    if (rev < 0) { setMessage("Machine kept on this screen only"); return; }
    std::vector<String> lines2;
    String r, err;
    if (!sendRecord(op.section, op.entry, op.letter, body, rev, r, err)) { setMessage("Machine not saved" + (err.length() ? ": " + err : String())); return; }
    Serial.printf("libsync: machine '%s' for %s/%u: %s\n", op.profile, op.section, op.entry, r.c_str());
    if (r.indexOf("OK ") >= 0) return;
    // refused (changed on another device first) or not saved: this screen's own copy of the choice goes back to what
    // the list had, at once (the button too), so the read of the list that follows shows the other device's machine
    // and never takes this refused one for a choice made only here
    // Changed on another device: that title alone (lib get, one command), so the button shows the other device's
    // machine at once, with the message; the whole letter file follows in the read after
    String now = before;
    bool known = false;
    if (r.indexOf("CHANGED") >= 0) {
        lines2.clear();
        String want = String(op.entry) + "\t";
        if (pico_->command(String("lib get ") + op.section + "/" + op.entry + " " + op.letter, lines2, err, 10000))
            for (const String &l : lines2) {
                int at = l.indexOf(want);
                int js = at >= 0 ? l.indexOf('\t', at + want.length()) : -1;
                if (js < 0) continue;
                JsonDocument d;
                if (deserializeJson(d, l.c_str() + js + 1)) continue;   // a console message in it: the read after fixes it
                now = d["machine"] | "";
                known = true;
            }
    }
    JsonDocument ov;
    if (char *t2 = slurp("/launcher/overrides.json", len)) { deserializeJson(ov, t2, len); free(t2); }
    if (now.length()) ov[key] = now;
    else ov.remove(key);
    String o;
    serializeJson(ov, o);
    writeFile("/launcher/overrides.json", o.c_str(), o.length());
    Serial.printf("libsync: refused; the list has '%s'%s\n", now.c_str(), known ? "" : " (as this screen last read it)");
    if (known) changed_ |= 0x80;    // the button: the other device's machine, now
    else refused_ = true;           // not known yet: the read that follows shows the list's machine in one go
    setMessage(r.indexOf("CHANGED") >= 0 ? "Machine change for " + title + " failed: it was changed on another device"
                                         : "Machine change for " + title + " failed: not saved");
}                                                       // (the caller then reads the list as it is now)

// ------------------------------------------------------------------ a slave update the Amiga finished, into the list
// (2026-12-08) The update floppy's done marker said so (the title page reads it, picodisks.cpp): the record's waiting
// "whd.update" becomes "whd.updated" (slave, from, to), as the web launcher's whd_update_state does, so no device
// offers it again. Nothing to do when the record has no waiting update (recorded already, by any device).
void recordWhdDone(const Op &op) {
    ListScope amiga(AMIGA_LIST);
    String path = String(LOC) + "/" + op.section + "/" + op.letter + ".txt";
    size_t len;
    char *t = slurp(path.c_str(), len);
    if (!t) return;
    std::vector<Line> lines;
    splitLines(t, lines);
    String body, title;
    long rev = -1;
    for (const Line &l : lines) {
        if (l.entry != op.entry) continue;
        JsonDocument d;
        if (deserializeJson(d, l.json, l.len)) break;
        JsonObject w = d["whd"];
        if (w.isNull() || w["update"].isNull()) break;      // nothing waiting
        title = ascii(d["title"] | "");
        JsonDocument done;                                   // copies: the update is removed from d next
        JsonArray ups = done.to<JsonArray>();
        for (JsonObject s : w["update"]["slaves"].as<JsonArray>()) {
            JsonObject u = ups.add<JsonObject>();
            for (const char *k : {"slave", "from", "to"})
                if (!s[k].isNull()) u[k] = String(s[k] | "");
        }
        w.remove("update");
        w["updated"] = done.as<JsonArray>();
        serializeJson(d, body);
        rev = l.rev;
        break;
    }
    free(t);
    if (rev < 0) return;
    String r, err;
    if (!sendRecord(op.section, op.entry, op.letter, body, rev, r, err)) { Serial.printf("libsync: slave update of %s not recorded: %s\n", title.c_str(), err.c_str()); return; }
    Serial.printf("libsync: slave update of %s/%u recorded: %s\n", op.section, op.entry, r.c_str());
    if (r.indexOf("OK ") >= 0) setMessage("Slave update of " + title + " recorded");
    // refused (changed elsewhere first): the read that follows brings the list's record; the page asks again later
}

// ------------------------------------------------------------------ a title's drives and disk plan, into the list
// (2026-12-14, as web/server.py set_title_drives / set_title_plan): the record's "drives" (1-4) and "plan" (per drive
// a disk index, -1 empty, or the name of one of My disks); none = the default (its machine's, one drive per disk).
void setDrives(const Op &op) {
    ListScope amiga(AMIGA_LIST);
    String path = String(LOC) + "/" + op.section + "/" + op.letter + ".txt";
    size_t len;
    char *t = slurp(path.c_str(), len);
    if (!t) { setMessage("Drives not saved: the title is not in this screen's list"); return; }
    std::vector<Line> lines;
    splitLines(t, lines);
    String body, title;
    long rev = -1;
    for (const Line &l : lines) {
        if (l.entry != op.entry) continue;
        JsonDocument d;
        if (deserializeJson(d, l.json, l.len)) break;
        title = ascii(d["title"] | "");
        if (op.drives >= 1 && op.drives <= 4) d["drives"] = op.drives;
        else d.remove("drives");
        JsonDocument p;
        if (op.plan[0] && !deserializeJson(p, op.plan) && p.is<JsonArray>()) d["plan"] = p.as<JsonArray>();
        else d.remove("plan");
        serializeJson(d, body);
        rev = l.rev;
        break;
    }
    free(t);
    if (rev < 0) { setMessage("Drives not saved: the title is not in this screen's list"); return; }
    String r, err;
    if (!sendRecord(op.section, op.entry, op.letter, body, rev, r, err)) { setMessage("Drives not saved" + (err.length() ? ": " + err : String())); return; }
    Serial.printf("libsync: drives %d plan '%s' for %s/%u: %s\n", op.drives, op.plan, op.section, op.entry, r.c_str());
    if (r.indexOf("OK ") < 0)
        setMessage(r.indexOf("CHANGED") >= 0 ? "Drives for " + title + " not saved: it was changed on another device"
                                             : "Drives for " + title + " not saved");
}                                                       // (the caller then reads the list as it is now)

// machine choices waiting to go: only the last one per title, once the taps have stopped for a moment
struct Pending { Op op; uint32_t at; };
std::vector<Pending> pend_;                             // under mu_
const uint32_t SETTLE_MS = 2500;

void task(void *) {
    Op op;
    for (;;) {
        bool got = xQueueReceive(q_, &op, pdMS_TO_TICKS(500)) == pdTRUE;
        // the machine choices that have settled: put one after the other, then one read of the list
        std::vector<Op> ready;
        xSemaphoreTake(mu_, portMAX_DELAY);
        for (size_t i = 0; i < pend_.size();)
            if (millis() - pend_[i].at >= SETTLE_MS) { ready.push_back(pend_[i].op); pend_.erase(pend_.begin() + i); }
            else i++;
        xSemaphoreGive(mu_);
        for (const Op &m : ready) setMachine(m);
        if (got && op.kind == 2) recordWhdDone(op);
        if (got && op.kind == 3) setDrives(op);
        if (!ready.empty() || (got && (op.kind == 0 || op.kind == 2 || op.kind == 3))) {
            syncOnce();
            multisyncCheck();   // the Acorns' list
            ftpClose();  // the Pico serves 3 FTP clients: none kept between syncs
            if (refused_) { refused_ = false; changed_ |= 0x80; }   // the button: the list's machine, at once
        }
        setProgress("");
        multisyncWork();        // the Acorns' changes and pictures, the C64's games
    }
}
}  // namespace

void libsyncBegin(Pico &pico) {
    pico_ = &pico;
    listFilesBegin(pico);
    mu_ = xSemaphoreCreateMutex();
    q_ = xQueueCreate(8, sizeof(Op));
    // priority 0, the idle task's: FreeRTOS shares CPU 0 between them each tick, so a slow card's busy-wait inside one
    // write (the SD driver spins; seen for over 5 s on the resistive's 512 MB card, 2026-12-10) no longer starves the
    // idle task into a task-watchdog reset. Everything else outranks it; the SD/touch bus lock is a mutex (inheritance).
    xTaskCreatePinnedToCore(task, "libsync", 16384, nullptr, tskIDLE_PRIORITY, nullptr, 0);
}

void libsyncRequest() {
    if (!q_ || uxQueueMessagesWaiting(q_)) return;      // one check waiting is enough
    Op op = {};
    op.kind = 0;
    xQueueSend(q_, &op, 0);
}

std::vector<uint32_t> libsyncTakeTitles() {
    std::vector<uint32_t> t;
    if (!mu_) return t;
    xSemaphoreTake(mu_, portMAX_DELAY);
    t.swap(titles_);
    xSemaphoreGive(mu_);
    return t;
}

uint8_t libsyncTakeChanged() {
    uint8_t m = changed_;
    changed_ = 0;
    return m;
}

String libsyncTakeMessage() {
    xSemaphoreTake(mu_, portMAX_DELAY);
    String m = msg_;
    msg_ = "";
    xSemaphoreGive(mu_);
    return m;
}

String libsyncProgress() {
    if (!mu_) return "";
    xSemaphoreTake(mu_, portMAX_DELAY);
    String p = progress_;
    xSemaphoreGive(mu_);
    return p.length() ? p : multisyncProgress();
}

bool libsyncActive() { return active_; }

void libsyncWhdDone(const char *section, uint16_t entry, const char *folder) {
    if (!q_ || !active_) return;
    Op op = {};
    op.kind = 2;
    snprintf(op.section, sizeof op.section, "%s", section);
    op.entry = entry;
    op.letter = folder && folder[0] ? (char)toupper((unsigned char)folder[0]) : '_';
    xQueueSend(q_, &op, 0);
}

void libsyncSetMachine(const char *section, uint16_t entry, const char *folder, const String &profile) {
    if (!q_) return;
    Op op = {};
    op.kind = 1;
    snprintf(op.section, sizeof op.section, "%s", section);
    op.entry = entry;
    op.letter = folder && folder[0] ? (char)toupper((unsigned char)folder[0]) : '_';
    snprintf(op.profile, sizeof op.profile, "%s", profile.c_str());
    xSemaphoreTake(mu_, portMAX_DELAY);
    bool found = false;
    for (Pending &p : pend_)
        if (p.op.entry == entry && !strcmp(p.op.section, op.section)) { p.op = op; p.at = millis(); found = true; }
    if (!found) pend_.push_back({op, millis()});
    xSemaphoreGive(mu_);
}

void libsyncSetDrives(const char *section, uint16_t entry, const char *folder, int drives, const String &planJson) {
    if (!q_) return;
    Op op = {};
    op.kind = 3;
    snprintf(op.section, sizeof op.section, "%s", section);
    op.entry = entry;
    op.letter = folder && folder[0] ? (char)toupper((unsigned char)folder[0]) : '_';
    op.drives = (int8_t)drives;
    snprintf(op.plan, sizeof op.plan, "%s", planJson.c_str());
    xQueueSend(q_, &op, 0);
}
