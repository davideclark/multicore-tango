// The pages of a multicore board, as the Android app has them: the first page (which machine), the Acorns' home and title
// page, the C64's title page. Included by ui.cpp inside its namespace: it draws with that file's helpers.

extern "C" {
extern const uint8_t logoAmiga[] asm("_binary__pio_logos_amiga_565_start");
extern const uint8_t logoAcorn[] asm("_binary__pio_logos_acorn_565_start");
extern const uint8_t logoC64[] asm("_binary__pio_logos_c64_565_start");
}
constexpr int LOGO_W = 140, LOGO_H = 57;                // make_logos.py

String todayText() {                                    // "" until the screen has the time (WiFi)
    time_t t = time(nullptr);
    if (t < 1700000000) return "";
    char b[12];
    strftime(b, sizeof b, "%Y-%m-%d", localtime(&t));
    return b;
}
bool noLink() { if (pico.available()) return false; showToast("No link to the Pico"); return true; }

// ---------- first page: the machines ----------
uint32_t machNextFetch = 0, updArmedAt = 0;
Rect machTile(int i) { int w = (W - 32) / 3; return {8 + i * (w + 8), 62, w, 142}; }
Rect updBtn() { return {W - 158, 218, 150, 34}; }

void machOpen() { page = MACHINE; machNextFetch = 0; updArmedAt = 0; dirty = true; }

String runningText() {
    rules::Now n = machinesNow();
    if (n.running.size()) return String("Running now: ") + rules::coreName(n.running);
    if (n.error.size()) return n.error.c_str();
    return machinesState() == FETCH_FAILED ? "The board doesn't answer. Is it on?" : "Asking which machine runs...";
}

void drawMachine() {
    cv->fillScreen(C_BG);
    Rect r = systemBtn();
    String t = wifiSystemName();
    cv->drawRoundRect(r.x, r.y, r.w, r.h, 6, C_BTN);
    textFit(r.x + 4, r.y + 6, t.length() ? t : String("RETRO NANO"), 2, C_ACCENT, r.w - 8);
    button(wifiBtn(), "WiFi", 2);
    button(padsBtn(), "Pads", 2);
    rules::Now n = machinesNow();
    textFit(10, 41, runningText(), 1, n.running.empty() && n.error.size() ? C_WARN : C_TEXT, W - 20);
    static const struct { const uint8_t *logo; uint8_t c[3]; const char *name, *l1, *l2; } T[3] = {
        {logoAmiga, {0x00, 0x55, 0xAA}, "Amiga", "Games, demos,", "Workbench"},
        {logoAcorn, {0x1F, 0x8F, 0x50}, "Acorn", "BBC Micro, Master,", "Electron, Atom"},
        {logoC64, {0x6A, 0x45, 0xC0}, "Commodore 64", "Cartridges", "and disks"}};
    for (int i = 0; i < (n.onlyAmiga ? 1 : 3); i++) {
        Rect k = machTile(i);
        cv->fillRoundRect(k.x, k.y, k.w, k.h, 10, cv->color565(T[i].c[0], T[i].c[1], T[i].c[2]));
        bool on = i == 0 ? rules::isAmiga(n.running) : i == 1 ? rules::isAcorn(n.running) : n.running == "c64";
        cv->drawRoundRect(k.x, k.y, k.w, k.h, 10, on ? C_ACCENT : C_TEXT);
        if (on) cv->drawRoundRect(k.x + 1, k.y + 1, k.w - 2, k.h - 2, 9, C_ACCENT);
        cv->draw16bitRGBBitmap(k.x + (k.w - LOGO_W) / 2, k.y + 10, (uint16_t *)T[i].logo, LOGO_W, LOGO_H);
        text(k.x + (k.w - (int)strlen(T[i].name) * 12) / 2, k.y + 78, T[i].name, 2, C_TEXT);
        text(k.x + (k.w - (int)strlen(T[i].l1) * 6) / 2, k.y + 104, T[i].l1, 1, C_TEXT);
        text(k.x + (k.w - (int)strlen(T[i].l2) * 6) / 2, k.y + 118, T[i].l2, 1, C_TEXT);
    }
    if (!n.onlyAmiga) {
        rules::Update u = machinesUpdate();
        String s = u.known ? String(u.text.c_str()) : String("Updates come on a USB stick in the board.");
        wrapText(10, 220, s, 1, C_TEXT, u.offered ? W - 180 : W - 20, 0, H - 16);
        if (u.offered) button(updBtn(), ("Start update " + String(u.offered)).c_str(), 1, true);
    }
    textFit(8, H - 12, footer, 1, C_DIM, W - 16);
}

bool machineTap(int x, int y) {
    dirty = true;
    if (wifiBtn().hit(x, y)) { if (!noLink()) wifiOpen(WIFI); return true; }
    if (padsBtn().hit(x, y)) { if (!noLink()) padsOpen(); return true; }
    if (systemBtn().hit(x, y)) { page = SYSTEM; return true; }
    rules::Now n = machinesNow();
    for (int i = 0; i < (n.onlyAmiga ? 1 : 3); i++) {
        if (!machTile(i).hit(x, y)) continue;
        findClear();
        favOnly = testedOnly = false;
        cur = i == 0 ? 0 : i == 1 ? ACORN0 : C64S;
        scroll = 0; flingV = 0;
        page = i == 0 ? LANDING : i == 1 ? ACORN : LIST;
        if (i == 2) { rebuildVis(); multisyncC64(); }
        else if (pico.available()) { favsFetch(pico); libsyncRequest(); }
        return true;
    }
    rules::Update u = machinesUpdate();
    if (u.offered && updBtn().hit(x, y)) {
        if (noLink()) return true;
        if (!updArmedAt || millis() - updArmedAt > 5000) {
            updArmedAt = millis();
            showToast("Tap again to install update " + String(u.offered) + ". Leave the board on until it is done.");
            return true;
        }
        updArmedAt = 0;
        if (!opStart(pico, {"update start " + String(u.offered)}, "Update " + String(u.offered), "The board installs it by itself",
                     "Starting the update...", "See the board's own picture", "Could not start it"))
            showToast("Busy, try again");
        return true;
    }
    return false;
}

void machineTick(PlayState ps) {
    if ((page != MACHINE && page != ACORN) || firstRun || ps != PLAY_IDLE || (int32_t)(millis() - machNextFetch) < 0) return;
    rules::Now n = machinesNow();
    if (machinesFetch(page == MACHINE)) machNextFetch = millis() + (n.running.empty() || n.running == "rescue" ? 5000 : 30000);
}

// ---------- the Acorns' home ----------
const char *const ACORN_IDS[4] = {"beeb", "master", "electron", "atom"};
Rect acTile(int i) { return {8 + (i % 2) * 236, 38 + (i / 2) * 66, 228, 60}; }
Rect acMach(int i) { int w = (W - 16 - 18) / 4; return {8 + i * (w + 6), 190, w, 32}; }
Rect acRow(int i) { int w = (W - 16 - 18) / 4; return {8 + i * (w + 6), 228, w, 32}; }
Rect acSave() { return {W - 148, 266, 140, 30}; }
Rect findAcornBtn() { return {W - 104, 3, 96, 26}; }

String unsavedText() {
    int n = acornPending();
    if (!n) return "";
    String why = acornWhy(), s = String(n) + (n == 1 ? " change" : " changes") + " not on the card yet: ";
    if (why == "atom" || why == "acorn") return s + "saving restarts the " + rules::coreName(machinesNow().running) + ", so it is done with the next Play.";
    return s + (why.length() ? why + ". It is tried again." : String("being saved."));
}
bool savingHeld() { String w = acornWhy(); return acornPending() && (w == "atom" || w == "acorn"); }

void drawAcorn() {
    cv->fillScreen(C_BG);
    static const uint8_t c[4][3] = {{0x1F, 0x8F, 0x50}, {0x00, 0x6E, 0x8C}, {0xB0, 0x5A, 0x10}, {0x70, 0x40, 0x90}};
    for (int i = 0; i < 4; i++) {
        Rect r = acTile(i);
        cv->fillRoundRect(r.x, r.y, r.w, r.h, 10, cv->color565(c[i][0], c[i][1], c[i][2]));
        cv->drawRoundRect(r.x, r.y, r.w, r.h, 10, C_TEXT);
        const Section &s = secs[ACORN0 + i];
        textFit(r.x + 10, r.y + 12, s.name, strlen(s.name) > 17 ? 1 : 2, C_TEXT, r.w - 16);
        size_t n = s.entries.size();
        text(r.x + 10, r.y + 40, n ? String(n) + " titles" : String("not copied yet"), 1, C_TEXT);
    }
    rules::Now n = machinesNow();
    textFit(10, 175, runningText(), 1, n.running.empty() && n.error.size() ? C_WARN : C_TEXT, W - 20);
    for (int i = 0; i < 4; i++) button(acMach(i), rules::coreName(ACORN_IDS[i]), 1, n.running == ACORN_IDS[i]);
    static const char *const row[4] = {"Break", "Reset", "Test joystick", "Check the list"};
    for (int i = 0; i < 4; i++) button(acRow(i), row[i], 1);
    String u = unsavedText();
    if (u.length()) {
        wrapText(10, 268, u, 1, C_STAR, savingHeld() ? W - 168 : W - 20, 0, H - 14);
        if (savingHeld()) button(acSave(), "Save now (restarts it)", 1);
    }
    textFit(8, H - 12, footer, 1, C_DIM, W - 16);
    header("Acorn", "");
    button(findAcornBtn(), "Search", 2);
}

bool acornBusy() { showToast("Busy, try again"); return true; }

// Keys to the Acorn that runs: Break, or to a fresh BASIC prompt.
void acornKeys(bool full) {
    std::string run = machinesNow().running;
    rules::System sys;
    if (noLink()) return;
    if (!rules::isAcorn(run)) { showToast("No Acorn is running"); return; }
    if (!acornSystem(sys) || !sys.machines.count(run)) { showToast("The Acorn list isn't on this screen yet"); return; }
    rules::Lines l = full ? rules::resetCommands(sys, sys.machines[run], false) : rules::breakKey();
    if (full) l.pop_back();                             // nothing follows: no need to wait for its prompt
    std::vector<String> c;
    for (auto &x : l) c.push_back(x.c_str());
    if (!opStart(pico, c, rules::coreName(run), full ? "Reset" : "Break", full ? "Reset..." : "Break...", full ? "Reset" : "Break sent",
                 "Could not send it", 8000, run.c_str())) acornBusy();
}

void acornPlay(const String &title, const String &id, const std::string &machine, const rules::Start &s, const rules::Controls &c) {
    if (noLink()) return;
    AcornRequest r;
    r.title = title; r.id = id; r.machine = machine.c_str(); r.start = s; r.controls = c;
    if (!acornStart(pico, r)) acornBusy();
}

bool acornTap(int x, int y) {
    dirty = true;
    if (backHit().hit(x, y)) { machOpen(); return true; }
    if (findAcornBtn().hit(x, y)) { cur = ACORN0; findOpen(true, false); return true; }
    for (int i = 0; i < 4; i++) {
        if (acTile(i).hit(x, y)) {
            cur = ACORN0 + i; scroll = 0; flingV = 0; page = LIST;
            favOnly = testedOnly = false;
            findClear();
            rebuildVis();
            if (pico.available()) { favsFetch(pico); libsyncRequest(); }
            return true;
        }
        if (acMach(i).hit(x, y)) {
            if (noLink()) return true;
            if (machinesNow().running == ACORN_IDS[i]) showToast(String("The ") + rules::coreName(ACORN_IDS[i]) + " is running already");
            else if (!machineStart(pico, ACORN_IDS[i])) acornBusy();
            return true;
        }
        if (acRow(i).hit(x, y)) {
            if (i < 2) acornKeys(i == 1);
            else if (i == 2) acornPlay("Joystick test", "", machinesNow().running == "master" ? "master" : "beeb", rules::joystickTest(), {});
            else if (!noLink()) { libsyncRequest(); showToast("Looking for changes"); }
            return true;
        }
    }
    if (savingHeld() && acSave().hit(x, y)) { if (!noLink() && !saveStart(pico)) acornBusy(); return true; }
    return false;
}

// ---------- an Acorn title ----------
enum AcWhat { AC_DISKMENU, AC_FILE, AC_OTHER, AC_TEXT };
struct AcBtn { Rect r; AcWhat what; int arg; };
struct AcornPage {
    int sec = -1;                                       // index into secs
    uint16_t id = 0;
    char letter = 0;
    bool there = false, asked = false, allText = false;
    JsonDocument rec, disk;
    std::string machine;
    rules::Start start, diskStart;
    std::vector<rules::DiskFile> files;
    std::vector<uint32_t> others;                       // titles on the same disk: section << 16 | entry
    std::vector<AcBtn> btns;                            // where the last drawing put them
    uint16_t *shot = nullptr; int sw = 0, sh = 0;
    float scroll = 0;
    int height = 0;
} ac;
String acId() { return String(secs[ac.sec].dir) + "/" + ac.id; }
String acStr(const char *k) { return ascii(ac.rec[k] | ""); }

void acornShot() {
    free(ac.shot);
    ac.shot = nullptr;
    bool has;
    { TouchBusGuard g; has = SD.exists(entryPath(secs[ac.sec], ac.id, ".scr")); }
    if (has) ac.shot = decodeJpeg(entryPath(secs[ac.sec], ac.id, ".scr"), ac.sw, ac.sh);
    else if (!ac.asked && ac.rec["media"]["screen"].size()) { ac.asked = true; multisyncPicture(ac.sec - ACORN0, ac.id); }
}

// The record again: after a change here, or when the list brought a new one.
void acornReload() {
    const char *dir = secs[ac.sec].dir;
    ac.rec.clear(); ac.disk.clear();
    ac.files.clear(); ac.others.clear(); ac.btns.clear();
    ac.diskStart = rules::Start();
    ac.there = acornRecord(dir, ac.id, ac.letter, ac.rec);
    JsonObjectConst r = ac.rec.as<JsonObjectConst>();
    ac.machine = rules::machineOf(r);
    ac.start = rules::startOf(r, ac.machine);
    bool isDisk = !strcmp(dir, "disks");
    int number = isDisk ? ac.id : (int)(r["disk"] | -1);
    if (number >= 0 && acornRecord("disks", number, acornLetter("disks", number, nullptr), ac.disk)) {
        JsonObjectConst d = ac.disk.as<JsonObjectConst>();
        if (!isDisk) ac.diskStart = rules::startOf(d, ac.machine);
        for (const rules::DiskFile &f : rules::filesOf(d)) if (f.runs()) ac.files.push_back(f);
        for (int s = ACORN0; s < ACORN0 + 2; s++)
            for (int i = 0; i < (int)secs[s].entries.size(); i++)
                if (secs[s].entries[i].disks == number && !(s == ac.sec && secs[s].entries[i].id == ac.id)) ac.others.push_back((uint32_t)s << 16 | i);
    }
    dirty = true;
}

void openAcorn(int sec, int i) {
    const Entry &e = secs[sec].entries[i];
    ac.sec = cur = sec; ac.id = e.id;
    ac.letter = acornLetter(secs[sec].dir, e.id, e.folder);
    ac.asked = ac.allText = false;
    ac.scroll = 0;
    acornReload();
    acornShot();
    page = ACT;
}

bool acLists() { return ac.start.ok && rules::onlyLists(ac.start); }
bool acHasDisk() { return !ac.disk.isNull(); }
// the bar: PLAY, then to its left Controls, the machine, Tested, Reset, Break
Rect acBar(int i) {
    static const int w[6] = {112, 74, 96, 62, 50, 50};
    int x = W - 8;
    for (int k = 0; k <= i; k++) x -= w[k] + (k ? 4 : 0);
    return {x, H - BAR + 4, w[i], BAR - 8};
}

void drawAcornTitle() {
    cv->fillScreen(C_BG);
    ac.btns.clear();
    const int top = HEADER, bottom = H - BAR;
    int y0 = HEADER + 6 - (int)ac.scroll, y = y0, x = 10, w = W - 20;
    if (ac.shot) {
        cv->draw16bitRGBBitmap(8, y0, ac.shot, ac.sw, ac.sh);
        x = 8 + ac.sw + 10;
        w = W - x - 6;
    }
    y += wrapText(x, y, acStr("title"), 2, C_TEXT, w, top, bottom) + 4;
    auto line = [&](const char *label, const String &v) {
        if (!v.length()) return;
        if (y + 10 > top && y < bottom) text(x, y, label, 1, C_DIM);
        y += max(12, wrapText(x + 72, y, v, 1, C_TEXT, w - 72, top, bottom) + 2);
    };
    if (!ac.there) y += wrapText(x, y, "This title has been removed from the list (on another launcher).", 1, C_WARN, w, top, bottom) + 4;
    bool isDisk = !strcmp(secs[ac.sec].dir, "disks");
    if (!isDisk) line("Publisher", acStr("publisher"));
    line("Kind", acStr("genre"));
    String coll;
    for (JsonVariantConst c : ac.rec["collections"].as<JsonArrayConst>()) coll += (coll.length() ? ", " : "") + ascii(c | "");
    line("Collection", coll);
    if (acHasDisk()) {
        line("Disk", String((int)(ac.disk["entry"] | 0)) + " (" + ascii(ac.disk["name"] | "") + ")");
        if (!ac.disk["second"].isNull()) line("Second side", "disk " + String(ac.disk["second"] | 0) + ", in drive 2");
        if (!ac.disk["first"].isNull()) line("First side", "disk " + String(ac.disk["first"] | 0) + ", in drive 0");
    }
    line("Machine", rules::coreName(ac.machine));
    String tested = acStr("tested");
    line("Tested", tested);
    if (ac.shot) y = max(y, y0 + ac.sh);
    y += 8;
    // from here over the whole width
    auto para = [&](const char *head, const String &s) {
        if (!s.length()) return;
        if (y + 10 > top && y < bottom) text(10, y, head, 1, C_ACCENT);
        y += 13;
        y += wrapText(10, y, s, 1, C_TEXT, W - 20, top, bottom) + 8;
    };
    int bx = 10;
    auto flow = [&](const String &label, AcWhat what, int arg) {
        int bw = min(W - 20, (int)label.length() * 6 + 20);
        if (bx + bw > W - 8 && bx > 10) { bx = 10; y += 34; }
        Rect r = {bx, y, bw, 28};
        if (y + 28 > top && y < bottom) { button(r, label.c_str(), 1); ac.btns.push_back({r, what, arg}); }
        bx += bw + 6;
    };
    auto endFlow = [&]() { if (bx > 10) { bx = 10; y += 36; } };
    if (acLists()) y += wrapText(10, y, "This disk doesn't start by itself: pick a program below.", 1, C_ACCENT, W - 20, top, bottom) + 6;
    if (ac.diskStart.ok && !(ac.diskStart == ac.start) && !rules::onlyLists(ac.diskStart)) { flow("Disk's own menu", AC_DISKMENU, 0); endFlow(); }
    String unsaved = unsavedText();
    if (unsaved.length()) y += wrapText(10, y, unsaved, 1, C_STAR, W - 20, top, bottom) + 8;
    para("How to start and play", acStr("notes"));
    String about = acStr("about");
    bool wiki = !about.length();
    if (wiki) about = ascii(ac.rec["wiki"]["text"] | "");
    para("About", about + (wiki && about.length() ? "\n(From \"" + ascii(ac.rec["wiki"]["title"] | "") + "\" on Wikipedia, CC BY-SA 4.0)" : String("")));
    if (ac.files.size()) {
        if (y + 10 > top && y < bottom) text(10, y, "Programs on the disk", 1, C_ACCENT);
        y += 13;
        for (size_t i = 0; i < ac.files.size(); i++) {
            const std::string &n = ac.files[i].name;
            flow(ascii(n.compare(0, 2, "$.") ? n.c_str() : n.c_str() + 2), AC_FILE, i);
        }
        endFlow();
    }
    if (ac.others.size()) {
        if (y + 10 > top && y < bottom) text(10, y, "Also on this disk", 1, C_ACCENT);
        y += 13;
        for (size_t i = 0; i < ac.others.size(); i++) flow(secs[ac.others[i] >> 16].entries[ac.others[i] & 0xffff].title, AC_OTHER, i);
        endFlow();
    }
    String ins = acStr("instructions");
    if (ins.length()) {
        bool longer = ins.length() > 400;
        para("Instructions from the disk", longer && !ac.allText ? ins.substring(0, 400) + "..." : ins);
        if (longer) { flow(ac.allText ? "Less" : "Read all", AC_TEXT, 0); endFlow(); }
    }
    ac.height = y - y0;
    header(secs[ac.sec].name, "", favRect().x - 74);
    Rect f = favRect();
    cv->fillRoundRect(f.x, f.y, f.w, f.h, 6, C_BTN);
    drawStar(f.x + f.w / 2, f.y + f.h / 2 + 1, 10, C_STAR, acornIsFav(acId()));
    cv->fillRect(0, H - BAR, W, BAR, C_HEAD);
    if (!ac.there) return;
    bool can = ac.start.ok;
    button(acBar(0), !can ? "Can't play" : acLists() ? "INSERT AND LIST" : "PLAY", can && !acLists() ? 2 : 1, can);
    int mapped = 0;
    for (auto &p : rules::controlsOf(ac.rec.as<JsonObjectConst>())) mapped += p.second.size();
    button(acBar(1), mapped ? ("Pad: " + String(mapped) + " set").c_str() : "Controls", 1);
    if (acHasDisk()) button(acBar(2), rules::coreName(ac.machine), 1);
    button(acBar(3), tested.length() ? "Tested" : "Tested?", 1, tested.length());
    button(acBar(4), "Reset", 1);
    button(acBar(5), "Break", 1);
}

void acornSetField(const char *field, const std::string &value) {
    acornChange(secs[ac.sec].dir, ac.id, ac.letter, field, value);
    acornReload();
}

bool acornTitleTap(int x, int y, bool release) {
    dirty = true;
    if (backHit().hit(x, y)) { free(ac.shot); ac.shot = nullptr; page = LIST; return true; }
    if (favRect().hit(x, y)) {
        bool on = !acornIsFav(acId());
        acornSetFav(acId(), on);
        showToast(on ? "Added to favourites" : "Taken out of favourites");
        return true;
    }
    rules::Controls c = rules::controlsOf(ac.rec.as<JsonObjectConst>());
    String title = acStr("title");
    if (ac.there && y >= H - BAR) {
        if (acBar(0).hit(x, y)) { if (ac.start.ok) acornPlay(title, acId(), ac.machine, ac.start, c); return true; }
        if (acBar(1).hit(x, y)) { ctlOpenAcorn(); return true; }
        if (acHasDisk() && acBar(2).hit(x, y)) {        // its own machine is no choice: nothing is kept for it
            const char *const ids[3] = {"beeb", "master", "electron"};
            int k = 0;
            for (int i = 0; i < 3; i++) if (ac.machine == ids[i]) k = i;
            std::string next = ids[(k + 1) % 3];
            acornSetField("machine", next == (ac.rec["profile"] | "beeb") ? "" : rules::quoted(next));
            return true;
        }
        if (acBar(3).hit(x, y)) {
            if (acStr("tested").length()) { acornSetField("tested", ""); showToast("No longer marked as tested"); }
            else if (!todayText().length()) showToast("This screen doesn't have the date yet: it needs WiFi");
            else { acornSetField("tested", rules::quoted(todayText().c_str())); showToast("Marked as tested"); }
            return true;
        }
        if (acBar(4).hit(x, y)) { acornKeys(true); return true; }
        if (acBar(5).hit(x, y)) { acornKeys(false); return true; }
        return true;
    }
    if (!release) return false;                         // the page's own buttons share the touch with scrolling
    for (const AcBtn &b : ac.btns) {
        if (!b.r.hit(x, y)) continue;
        if (b.what == AC_DISKMENU) acornPlay(title, acId(), ac.machine, ac.diskStart, c);
        else if (b.what == AC_FILE) {
            rules::Start s;
            s.ok = true;
            s.lines = {rules::fileLine(ac.disk.as<JsonObjectConst>(), ac.files[b.arg])};
            acornPlay(title, acId(), ac.machine, s, c);
        } else if (b.what == AC_TEXT) ac.allText = !ac.allText;
        else { uint32_t o = ac.others[b.arg]; openAcorn(o >> 16, o & 0xffff); }
        return true;
    }
    return false;
}

// ---------- its controls (the Controls page is ui.cpp's) ----------
rules::Controls acornControls() { return rules::controlsOf(ac.rec.as<JsonObjectConst>()); }

void ctlOpenAcorn() {
    ctlAcorn = true;
    ctlMachine = ac.machine;
    ctlTitle = acId();
    ctlGame = acStr("title");
    ctlPort = 1;
    ctlSel = -1;
    ctlClearArmedAt = 0;
    page = CONTROLS;
}

void ctlSendAcorn() {
    std::string run = machinesNow().running;
    rules::System sys;
    if (noLink()) return;
    if (!rules::isAcorn(run)) { showToast("No Acorn is running: Play sends them"); return; }
    if (!acornSystem(sys)) return;
    std::vector<String> c = {"padmap clear"};
    for (auto &x : rules::controlCommands(sys, acornControls())) c.push_back(x.c_str());
    if (!opStart(pico, c, ctlGame, "The controller has them", "Sending the controls...", "Sent", "Could not send them", 8000, run.c_str())) acornBusy();
}

void ctlSetAcorn(const char *input, const String &target) {
    rules::Controls c = acornControls();
    std::string player = std::to_string(ctlPort);
    if (!input) c.clear();
    else if (target.length()) c[player][input] = target.c_str();
    else c[player].erase(input);
    JsonDocument d;
    JsonObject o = d.to<JsonObject>();
    for (auto &p : c) for (auto &i : p.second) o[p.first][i.first] = i.second;
    acornSetField("controls", rules::norm(d.as<JsonVariantConst>()));
    if (playLive() == ctlTitle && playState() == PLAY_IDLE) ctlSendAcorn();
}

// ---------- a C64 game ----------
struct C64Page { C64Entry e; String title; uint16_t *shot = nullptr; int sw = 0, sh = 0; bool there = false; } c6;

void c64Load() {
    free(c6.shot);
    c6.shot = nullptr;
    c6.there = c64Entry(c6.e.id, c6.e);
    size_t len;
    if (char *p = slurp(entryPath(secs[C64S], c6.e.id, ".565").c_str(), len)) {
        uint16_t w = ((uint16_t *)p)[0], h = ((uint16_t *)p)[1];
        if (len >= 4 && len == 4 + (size_t)w * h * 2) { memmove(p, p + 4, len - 4); c6.shot = (uint16_t *)p; c6.sw = w; c6.sh = h; }
        else free(p);
    }
    dirty = true;
}
void openC64(int i) {
    cur = C64S;
    c6.e = C64Entry();
    c6.e.id = secs[C64S].entries[i].id;
    c6.title = secs[C64S].entries[i].title;
    c64Load();
    page = C64T;
}
Rect c6Btn(int i) { return {264, 84 + i * 42, W - 272, 36}; }
Rect c6Start() { return {264, H - 44, W - 272, 36}; }
String c64StartText() { return machinesNow().running == "c64" ? "Restart the C64" : "Start the C64"; }

void drawC64Title() {
    cv->fillScreen(C_BG);
    if (c6.shot) cv->draw16bitRGBBitmap(8 + (240 - c6.sw) / 2, HEADER + 10, c6.shot, c6.sw, c6.sh);
    else {
        cv->fillRoundRect(8, HEADER + 10, 240, 150, 8, C_ROW_A);
        cv->draw16bitRGBBitmap(58, HEADER + 56, (uint16_t *)logoC64, LOGO_W, LOGO_H);
    }
    wrapText(264, HEADER + 10, c6.title, 2, C_TEXT, W - 272, HEADER, 82);
    if (!c6.there) wrapText(264, 88, "This game has been removed (on another launcher).", 1, C_WARN, W - 272, 0, H);
    for (int i = 0; i < min(4, (int)c6.e.files.size()) && c6.there; i++) {
        String k = rules::kindOf(c6.e.files[i].c_str());
        k.toLowerCase();
        button(c6Btn(i), i ? ("Play the " + k).c_str() : "PLAY", 2, i == 0);
    }
    int y = H - 74;
    for (const String &f : c6.e.files) { textFit(10, y, ascii(f.c_str()), 1, C_DIM, 246); y += 12; }
    button(c6Start(), c64StartText().c_str(), 2);
    header("Commodore 64", "");
}

bool c64Tap(int x, int y) {
    dirty = true;
    if (backHit().hit(x, y)) { free(c6.shot); c6.shot = nullptr; page = LIST; return true; }
    auto go = [&](const String &title, const String &file) { if (!noLink() && !c64Start(pico, title, file)) acornBusy(); };
    for (int i = 0; i < min(4, (int)c6.e.files.size()) && c6.there; i++)
        if (c6Btn(i).hit(x, y)) { go(c6.title, c6.e.files[i]); return true; }
    if (c6Start().hit(x, y)) { go("Commodore 64", ""); return true; }
    return false;
}

// ---------- what the libsync task brought ----------
void multiTick() {
    uint8_t m = multisyncTakeChanged();
    for (int i = 0; i < 4; i++) {
        if (m & 1 << i) uiReloadSection(ACORN_DIRS[i]);
        else if (i < 3 && m & 0x20 << i) { int msg = -1 - (ACORN0 + i); xQueueSend(iconQueue, &msg, 0); if (page == LIST) dirty = true; }
    }
    if (m & 0x10) { uiReloadSection("c64"); if (page == C64T) c64Load(); }
    for (uint32_t t : multisyncTakeTitles())
        if (page == ACT && (int)(t >> 16) == ac.sec - ACORN0 && (t & 0xffff) == ac.id) { acornReload(); acornShot(); }
    String s = multisyncTakeMessage();
    if (s.length()) showToast(s);
    static int had = 0;                                 // "not saved yet" comes and goes
    static String why;
    if (acornPending() != had || acornWhy() != why) { had = acornPending(); why = acornWhy(); if (page == ACORN || page == ACT) dirty = true; }
    if (machinesChanged() && (page == MACHINE || page == ACORN || page == C64T || page == LIST)) dirty = true;
}
