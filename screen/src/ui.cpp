#include "ui.h"

#include <ArduinoJson.h>
#include <SD.h>
#include <TJpg_Decoder.h>
#include <functional>
#include <string>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

#include <WiFi.h>

#include "acornlist.h"
#include "blelink.h"
#include "board.h"
#include "pico.h"
#include "picodisks.h"
#include "picofavs.h"
#include "libsync.h"
#include "listfiles.h"
#include "machines.h"
#include "multisync.h"
#include "picopadmap.h"
#include "picopads.h"
#include "picowifi.h"
#include "play.h"
#include "touch.h"
#include "wifinet.h"
#include "wifiparse.h"
#include "titlesearch.h"

extern Pico pico;      // the Pico telnet session, owned by main.cpp

namespace {
constexpr int W = BOARD_W, H = BOARD_H;
constexpr int HEADER = 32, ROW = 48, STRIP = 40, ICON_W = 36, ICON_H = 48;
constexpr uint32_t RELEASE_GRACE_MS = 80;   // a resistive screen drops contact mid-drag; wait before calling it a release
constexpr int BAR = 40;                         // detail page bottom bar

Arduino_Canvas *cv;
Section *secs;
int nsecs;
String footer;

// Colours are Workbench 1.x flavoured. Set in uiBegin (needs the canvas for color565).
uint16_t C_BG, C_ROW_A, C_ROW_B, C_HEAD, C_TEXT, C_DIM, C_ACCENT, C_WARN, C_BTN, C_BTN_DOWN;
const uint16_t TILE_COLOUR[4][3] = {{0, 85, 170}, {255, 136, 0}, {136, 68, 204}, {34, 153, 85}};

// FIRST, FSCAN, FEXIST, FDONE: first-run setup (no wifi.json on the card), see "first-run setup" below
// SYSTEM: this screen's system (name, Pico, Rename)
enum Page { LANDING, LIST, LETTERS, DETAIL, SHOT, DISKS, WIFI, WSCAN, WKEY, PADS, MYDISKS, FIRST, FSCAN, FEXIST, FDONE,
            SYSTEM, CONTROLS, CPICK,        // CONTROLS, CPICK: a title's pad mapping and its key / action picker
            MACHINE, ACORN, ACT, C64T };    // the first page, the Acorns' home and title page, a C64 game (ui_multi.inl)
Page page = MACHINE;                                    // LANDING: the Amiga's home
int cur = 0;                                    // current section
constexpr int AMIGA_SECS = 4, ACORN0 = 4, C64S = 8, SECS = 9;   // main.cpp's sections: the Amiga's, the Acorns' from 4, the C64
int groupFrom() { return cur < ACORN0 ? 0 : cur < C64S ? ACORN0 : C64S; }      // the current machine's sections
int groupTo() { return cur < ACORN0 ? AMIGA_SECS - 1 : cur < C64S ? C64S - 1 : C64S; }
Page homePage() { return cur < ACORN0 ? LANDING : cur < C64S ? ACORN : MACHINE; }
float scroll = 0, vel = 0;
bool dirty = true;
String toast;
uint32_t toastUntil;

// ---------- icon cache ----------
// Icons live in one pack file per section (<dir>.icp, entry id * ICON_BYTES) and are
// loaded by a background task, so drawing never waits for the SD card. A miss returns
// nullptr and queues the load; the row shows a placeholder until the icon arrives.
constexpr int ICON_SLOTS = 128;
struct IconSlot {
    volatile int sec = -1, id = -1;
    uint16_t *px = nullptr;
    volatile uint8_t state = 0;         // 0 empty, 1 loading, 2 ready
    uint32_t used = 0;
};
IconSlot icons[ICON_SLOTS];
uint32_t useCounter;
QueueHandle_t iconQueue;
volatile bool iconArrived;

void iconTask(void *) {
    File packs[SECS];                      // one open pack per section; only this task touches them
    for (;;) {
        int i;
        if (xQueueReceive(iconQueue, &i, portMAX_DELAY) != pdTRUE) continue;
        if (i < 0) {                    // -1 - sec: that section's files were replaced (uiReloadSection)
            int s = -1 - i;
            if (s >= 0 && s < SECS) {
                TouchBusGuard g;
                if (packs[s]) packs[s].close();
                for (IconSlot &o : icons)
                    if (o.sec == s && o.state != 1) { o.sec = -1; o.id = -1; o.state = 0; }
            }
            continue;
        }
        IconSlot &sl = icons[i];
        int sec = sl.sec, id = sl.id;
        if (!sl.px) sl.px = (uint16_t *)ps_malloc(ICON_BYTES);
        bool ok = false;
        if (sl.px && sec >= 0 && sec < SECS) {
            TouchBusGuard g;
            if (!packs[sec]) packs[sec] = SD.open(String("/launcher/") + secs[sec].dir + ".icp");
            if (packs[sec] && packs[sec].seek((size_t)id * ICON_BYTES))
                ok = packs[sec].read((uint8_t *)sl.px, ICON_BYTES) == ICON_BYTES;
        }
        if (ok) { sl.state = 2; iconArrived = true; }
        else { sl.sec = sl.id = -1; sl.state = 0; }
    }
}

const uint16_t *iconFor(int sec, uint16_t id) {
    IconSlot *victim = nullptr;
    for (IconSlot &s : icons) {
        if (s.sec == sec && s.id == id) { s.used = ++useCounter; return s.state == 2 ? s.px : nullptr; }
        if (s.state != 1 && (!victim || s.used < victim->used)) victim = &s;
    }
    if (!victim) return nullptr;
    victim->sec = sec; victim->id = id; victim->state = 1; victim->used = ++useCounter;
    int idx = victim - icons;
    if (xQueueSend(iconQueue, &idx, 0) != pdTRUE) { victim->sec = victim->id = -1; victim->state = 0; }
    return nullptr;
}

// ---------- JPEG into a PSRAM RGB565 buffer ----------
uint16_t *jpgDst;
int jpgW, jpgH;

bool jpgBlock(int16_t x, int16_t y, uint16_t w, uint16_t h, uint16_t *bm) {
    for (int r = 0; r < h && y + r < jpgH; r++)
        for (int c = 0; c < w && x + c < jpgW; c++) jpgDst[(y + r) * jpgW + x + c] = bm[r * w + c];
    return true;
}

// Returns a new buffer (free() it) or nullptr.
uint16_t *decodeJpeg(const String &path, int &w, int &h) {
    size_t len;
    char *data = slurp(path.c_str(), len);
    if (!data) return nullptr;
    uint16_t jw = 0, jh = 0;
    uint16_t *out = nullptr;
    if (TJpgDec.getJpgSize(&jw, &jh, (const uint8_t *)data, len) == JDR_OK) {
        out = (uint16_t *)ps_malloc((size_t)jw * jh * 2);
        if (out) {
            jpgDst = out; jpgW = jw; jpgH = jh;
            TJpgDec.setJpgScale(1);
            TJpgDec.setCallback(jpgBlock);
            TJpgDec.drawJpg(0, 0, (const uint8_t *)data, len);
            w = jw; h = jh;
        }
    }
    free(data);
    return out;
}

// ---------- drawing helpers ----------
void text(int x, int y, const String &s, int size, uint16_t colour) {
    cv->setTextSize(size);
    cv->setTextColor(colour);
    cv->setCursor(x, y);
    cv->print(s);
}

void textFit(int x, int y, const String &s, int size, uint16_t colour, int maxW) {
    int maxChars = maxW / (6 * size);
    text(x, y, s.length() > (unsigned)maxChars ? s.substring(0, maxChars - 1) + "~" : s, size, colour);
}

// Word-wrapped text; only lines inside [clipTop, clipBottom) are drawn. Returns the height.
int wrapText(int x, int y, const String &s, int size, uint16_t colour, int width, int clipTop, int clipBottom) {
    int perLine = max(1, width / (6 * size)), lineH = 8 * size + 2, cy = y;
    int i = 0, n = s.length();
    while (i < n) {
        int end = min(i + perLine, n), brk = s.indexOf('\n', i);
        if (brk >= 0 && brk < end) end = brk;
        else if (end < n) {
            int sp = s.lastIndexOf(' ', end);
            if (sp > i) end = sp;
        }
        if (cy + lineH > clipTop && cy < clipBottom) text(x, cy, s.substring(i, end), size, colour);
        cy += lineH;
        i = end;
        while (i < n && (s[i] == ' ' || s[i] == '\n')) i++;
    }
    return cy - y;
}

struct Rect { int x, y, w, h; bool hit(int px, int py) const { return px >= x && px < x + w && py >= y && py < y + h; } };

void button(const Rect &r, const char *label, int size, bool primary = false) {
    cv->fillRoundRect(r.x, r.y, r.w, r.h, 6, primary ? C_ACCENT : C_BTN);
    cv->drawRoundRect(r.x, r.y, r.w, r.h, 6, C_TEXT);
    int tw = strlen(label) * 6 * size;
    text(r.x + (r.w - tw) / 2, r.y + (r.h - 8 * size) / 2, label, size, primary ? C_BG : C_TEXT);
}

void header(const String &title, const String &right, int width = 300) {
    cv->fillRect(0, 0, W, HEADER, C_HEAD);
    button({4, 3, 56, 26}, "<", 2);
    textFit(70, 9, title, 2, C_TEXT, width);
    text(W - 6 * right.length() - 8, 12, right, 1, C_DIM);
}

// ---------- landing ----------
Rect tileRect(int i) {
    int th = (H - 34 - 26 - 8) / 2;                     // two rows of tiles between the title and the footer
    return {8 + (i % 2) * 236, 34 + (i / 2) * (th + 8), 228, th};
}

Rect wifiBtn() { return {W - 92, 3, 84, 28}; }      // the Pico's WiFi settings
Rect findAllBtn() { return {W - 104, H - 25, 96, 23}; }  // the landing page's Search (all sections), right of the footer
Rect padsBtn() { return {W - 182, 3, 84, 28}; }     // the controllers (Bluetooth and USB)
Rect myDisksBtn() { return {W - 92, 3, 84, 26}; }   // My disks: saved floppies
Rect systemBtn() { return {4, 3, W - 182 - 12, 28}; }  // the title: this screen's system (name, Rename)

void drawLanding() {
    cv->fillScreen(C_BG);
    header("Amiga", "");
    for (int i = 0; i < AMIGA_SECS; i++) {
        Rect r = tileRect(i);
        const uint16_t *c = TILE_COLOUR[i % 4];
        cv->fillRoundRect(r.x, r.y, r.w, r.h, 10, cv->color565(c[0], c[1], c[2]));
        cv->drawRoundRect(r.x, r.y, r.w, r.h, 10, C_TEXT);
        text(r.x + 14, r.y + 28, secs[i].name, 3, C_TEXT);
        size_t n = secs[i].entries.size();
        text(r.x + 14, r.y + 70, n ? String(n) + (n == 1 ? " entry" : " entries") : String("nothing here yet"), 1, C_TEXT);
    }
    text(8, H - 12, footer, 1, C_DIM);
    button(myDisksBtn(), "Disks", 2);
    button(findAllBtn(), "Search", 2);
}

// ---------- list ----------
// Favourites (picofavs.h): the star in the list's header shows only them; A-Z then jumps within them.
// Search (titlesearch.h, the rule every launcher shares): Find on the list searches that section, Search on the landing
// page every section (findAll: the list page then shows titles of all sections, in their order). With the star on, only
// favourites are searched.
bool favOnly = false;
bool testedOnly = false;                                // the Acorn lists' tick: only titles marked as tested
String findText;                                        // the search as typed ("" = none)
std::string findKey;                                    // titlesearch::key(findText)
bool findAll = false;                                   // the list shows a search over every section
std::vector<uint32_t> vis;                              // the entries shown, in order: section << 16 | entry
inline int visSec(int i) { return vis[i] >> 16; }
inline int visIdx(int i) { return vis[i] & 0xffff; }
String favKey(int sec, int i) { return String(secs[sec].dir) + "/" + secs[sec].entries[i].id; }   // e.g. games/1583
String favKey(int i) { return favKey(cur, i); }
bool favOf(int sec, int i) { return sec < ACORN0 ? isFav(favKey(sec, i)) : sec < C64S && acornIsFav(favKey(sec, i)); }
void rebuildVis() {
    vis.clear();
    for (int sc = findAll ? groupFrom() : cur; sc <= (findAll ? groupTo() : cur); sc++)
        for (int i = 0; i < (int)secs[sc].entries.size(); i++)
            if ((!favOnly || favOf(sc, i)) && (!testedOnly || strchr(secs[sc].entries[i].flags, 'T')) &&
                (findKey.empty() || titlesearch::matchesKey(secs[sc].entries[i].title, findKey)))
                vis.push_back((uint32_t)sc << 16 | i);
}
void findClear() { findText = ""; findKey.clear(); findAll = false; }

// a five-pointed star, filled or as an outline (the font has no star)
void drawStar(int cx, int cy, int r, uint16_t c, bool filled) {
    float px[10], py[10];
    for (int k = 0; k < 10; k++) {
        float a = -PI / 2 + k * PI / 5, rr = k & 1 ? r * 0.42f : r;
        px[k] = cx + rr * cosf(a);
        py[k] = cy + rr * sinf(a);
    }
    for (int k = 0; k < 10; k++) {
        int j = (k + 1) % 10;
        if (filled) cv->fillTriangle(cx, cy, (int)px[k], (int)py[k], (int)px[j], (int)py[j], c);
        else cv->drawLine((int)px[k], (int)py[k], (int)px[j], (int)py[j], c);
    }
}
const uint16_t C_STAR = 0xFE60;                         // gold
Rect favRect() { return {W - 154, 3, 48, 26}; }          // the list header's star, left of the count ("2517 favourites")
Rect findRect() { return {W - 214, 3, 54, 26}; }         // the list header's Find, left of the star
Rect testedRect() { return {W - 252, 3, 34, 26}; }       // an Acorn list's tick, left of Find
Rect controlsDetailBtn() { return {W - 244, 3, 84, 26}; }  // a title's pad mapping (Controls page), left of its star

float maxScroll() { return max(0.0f, (float)vis.size() * ROW - (H - HEADER)); }

int stripH() { return (H - HEADER - 12) / 3; }
Rect upRect()   { return {W - STRIP + 2, HEADER + 4, STRIP - 4, stripH()}; }
Rect azRect()   { return {W - STRIP + 2, HEADER + 4 + (stripH() + 2), STRIP - 4, stripH()}; }
Rect downRect() { return {W - STRIP + 2, HEADER + 4 + 2 * (stripH() + 2), STRIP - 4, stripH()}; }

void drawList() {
    Section &s = secs[cur];
    cv->fillScreen(C_BG);
    int n = vis.size();
    if (!n && !findKey.empty()) {
        text(20, 120, "Nothing matches.", 2, C_DIM);
        text(20, 150, favOnly ? "Only favourites are searched: tap the star for all." : "Tap Find to change the search.", 1, C_DIM);
    } else if (!n && favOnly) {
        text(20, 120, "No favourites here yet.", 2, C_DIM);
        text(20, 150, favsLoaded() ? "Open a title and tap its star." : "Reading the list from the Pico...", 1, C_DIM);
    } else if (!n && testedOnly) {
        text(20, 120, "Nothing marked as tested yet.", 2, C_DIM);
    } else if (!n && cur >= ACORN0) {
        text(20, 120, cur == C64S && multisyncC64Looked() ? "No games yet." : "Not copied yet.", 2, C_DIM);
        wrapText(20, 150, cur == C64S && multisyncC64Looked() ? "Add them with the phone app or the web launcher."
                                                             : "The list comes from the board's card by itself (WiFi is quickest).", 1, C_DIM, W - 80, 0, H);
    } else if (!n) {
        text(20, 120, "Nothing here yet.", 2, C_DIM);
        text(20, 150, "The list comes from the board's card by itself.", 1, C_DIM);
    }
    int first = max(0, (int)(scroll / ROW)), last = min(n - 1, (int)((scroll + H - HEADER) / ROW));
    for (int i = max(0, first - 6); i <= min(n - 1, last + 10); i++)      // prefetch around the view first,
        if (i < first || i > last) iconFor(visSec(i), secs[visSec(i)].entries[visIdx(i)].id);   // so the visible rows stay newest
    for (int i = first; i <= last; i++) {
        const Entry &e = secs[visSec(i)].entries[visIdx(i)];
        int y = HEADER + i * ROW - (int)scroll;
        cv->fillRect(0, y, W - STRIP, ROW, i & 1 ? C_ROW_B : C_ROW_A);
        if (const uint16_t *px = iconFor(visSec(i), e.id)) cv->draw16bitRGBBitmap(4, y, (uint16_t *)px, ICON_W, ICON_H);
        else cv->fillRect(4, y + 2, ICON_W, ICON_H - 4, C_BTN);
        bool bad = strchr(e.flags, 'U');
        String tags;                                    // right-aligned on the second line
        if (strchr(e.flags, 'A')) tags = "AGA";
        if (bad) tags += tags.length() ? "  UNSUPPORTED" : "UNSUPPORTED";
        bool second = e.sub[0] || tags.length();
        textFit(48, second ? y + 8 : y + 16, e.title, 2, bad ? C_DIM : C_TEXT, W - STRIP - 54);
        if (e.sub[0]) textFit(48, y + 32, e.sub, 1, C_DIM, W - STRIP - 54 - (int)tags.length() * 6 - 8);
        if (tags.length()) text(W - STRIP - 6 - (int)tags.length() * 6, y + 32, tags, 1, bad ? C_WARN : C_ACCENT);
        if (visSec(i) >= ACORN0 && strchr(e.flags, 'T')) text(W - STRIP - 44, y + 34, "tested", 1, C_BTN_DOWN);
        if (!favOnly && favOf(visSec(i), visIdx(i))) drawStar(W - STRIP - 12, y + 14, 6, C_STAR, true);
    }
    int room = (cur >= ACORN0 && cur < C64S ? testedRect().x : findRect().x) - 74;
    if (findKey.empty()) header(cur == ACORN0 + 1 ? "Electron" : cur == ACORN0 + 3 ? "Demos & more" : s.name, String(n) + (favOnly ? " favourites" : " items"), room);
    else header(String(findAll ? "All" : s.name) + ": " + findText, String(n) + " found", room);
    button(findRect(), "Find", 2, !findKey.empty());
    if (cur >= ACORN0 && cur < C64S) {                  // a tick (the font has none)
        Rect r = testedRect();
        cv->fillRoundRect(r.x, r.y, r.w, r.h, 6, testedOnly ? C_STAR : C_BTN);
        for (int k = 0; k < 3; k++) {
            cv->drawLine(r.x + 9, r.y + 13 + k, r.x + 14, r.y + 18 + k, testedOnly ? C_BG : C_TEXT);
            cv->drawLine(r.x + 14, r.y + 18 + k, r.x + 25, r.y + 7 + k, testedOnly ? C_BG : C_TEXT);
        }
    }
    if (cur != C64S) {
        Rect r = favRect();
        cv->fillRoundRect(r.x, r.y, r.w, r.h, 6, favOnly ? C_STAR : C_BTN);
        drawStar(r.x + r.w / 2, r.y + r.h / 2 + 1, 10, favOnly ? C_BG : C_STAR, true);
    }
    cv->fillRect(W - STRIP, HEADER, STRIP, H - HEADER, C_BG);
    button(upRect(), "^", 3);
    button(azRect(), "A-Z", 1);
    button(downRect(), "v", 3);
    // scroll position marker
    if (maxScroll() > 0) {
        int th = 24, ty = HEADER + 2 + (int)((H - HEADER - th - 4) * scroll / maxScroll());
        cv->fillRect(W - 3, ty, 3, th, C_ACCENT);
    }
}

// ---------- A-Z jump ----------
Rect letterRect(int i) {
    int ch = (H - HEADER - 12) / 4;
    return {6 + (i % 7) * 67, HEADER + 6 + (i / 7) * (ch + 2), 63, ch};
}
char letterOf(int i) { return i == 0 ? '#' : 'A' + i - 1; }

void drawLetters() {
    cv->fillScreen(C_BG);
    for (int i = 0; i < 27; i++) {
        char l[2] = {letterOf(i), 0};
        button(letterRect(i), l, 3);
    }
    header("Jump to", "");
}

// by the folder letter the list is grouped by (libsync rebuildIndex sorts by folder, then title): a title may start
// with another letter than its folder ("The Ancient Art of War" in A), and going by the title stopped there for B-T.
// The Workbench set-ups have no folder: their title.
void jumpTo(char letter) {
    int n = vis.size(), idx = n;
    for (int i = 0; i < n; i++) {
        const Entry &e = secs[visSec(i)].entries[visIdx(i)];
        char c = toupper((unsigned char)(e.folder[0] ? e.folder[0] : e.title[0]));
        bool isLetter = c >= 'A' && c <= 'Z';
        if ((letter == '#' && !isLetter) || (isLetter && c >= letter && letter != '#')) { idx = i; break; }
    }
    if (idx >= n) idx = n - 1;
    scroll = constrain((float)idx * ROW, 0.0f, maxScroll());
}

// ---------- slave updates done from this screen ----------
// /launcher/whdupdated.txt: one game key per line. The card's "u" block stays until the PC learns of the update, so
// it only changes the button to "Update again" (running it twice just copies the same slave again).
constexpr const char *WHD_UPDATED = "/launcher/whdupdated.txt";
bool whdUpdated(const String &key) {
    TouchBusGuard g;
    File f = SD.open(WHD_UPDATED, FILE_READ);
    if (!f) return false;
    bool found = false;
    while (!found && f.available()) found = f.readStringUntil('\n') == key;
    f.close();
    return found;
}
void markWhdUpdated(const String &key) {
    TouchBusGuard g;
    File f = SD.open(WHD_UPDATED, FILE_APPEND);
    if (!f) return;
    f.print(key + "\n");
    f.close();
}

// ---------- detail ----------
struct Detail {
    String title, developer, publisher, year, description, profile, unsupported, warn;
    String key, defProfile;             // override key (folder/title) and the profile without an override
    bool machineEditable = false;       // games pick their machine; a Workbench defines its own
    std::vector<String> diskPaths, diskLabels, hdd;
    std::vector<std::pair<char, int>> options;
    // its WHDLoad version on games.hdf (the card's "whd" block, tools/build_esp32_card.py): the hard-disk
    // Workbench's machine and disks, the launch floppy, and per WHDLoad icon its name and the Pico's whd command
    String whdProfile, whdAdf;
    std::vector<String> whdHdd, whdNames, whdCmds;
    std::vector<std::pair<char, int>> whdOptions;
    int whdSel = 0;
    // a newer slave: its update floppy on the Tang's card (tools/build_whdupdate_disks.py) and "old -> new"
    String whdUpdAdf, whdUpdText;
    bool whdUpdDone = false;            // already sent from this screen once: the button says "Update again"
    // the floppy's done marker, read from the Pico (whddone): 1 done, 0 not done, -1 unknown (older floppy or Pico)
    int whdUpdState = -1;
    bool whdUpdJust = false;            // sent just now: the Amiga is (probably) doing it
    uint32_t whdCheckAt = 0;            // next marker read (millis), 0 = none due
    uint32_t whdWatchUntil = 0;         // after sending: read every 5 s until then (3 minutes)
    int disks = 0, entry = -1;
    bool aga = false;
    // its own floppy drive count (1-4, 0 none: its machine's, else one per disk) and disk plan (per drive: a disk index,
    // -1 empty, -2 one of My disks named in planMy), from the list's "drives" / "plan" (2026-12-14, as the web launcher)
    int drivesOwn = 0;
    std::vector<int> planOwn;
    std::vector<String> planMy;
    uint16_t *cover = nullptr; int cw = 0, ch = 0;
    uint16_t *shot = nullptr; int sw = 0, sh = 0;
    float scroll = 0;
    int textH = 0;
} det;
int dfSel = 0;                          // the drive the disk picker acts on (0 = DF0 ... 3 = DF3)
bool mdPlan = false;                    // My disks opened from a title's Disks page before Play: a tap plans the disk
bool mdPlanMode() { return mdPlan; }
// What is in each drive, as last set from this screen. It belongs to the drives, not to the
// entry being viewed, so it survives leaving and reopening an entry. The screen never reads the
// drives back from the Pico, so it is "unknown" until something is inserted from here.
struct DriveState {
    int sec = -1, entry = -1;           // which entry the disk belongs to (-1 none)
    int disk = -1;                      // index within that entry, -1 empty, -2 blank disk, -3 another (one of My disks)
    String path;                        // on the Pico's card, as `drives` reports it ("" empty or not known)
    String desc = "unknown";
} drives[4];
bool writeEnabled = false;              // floppy writing (one setting for all drives); Play restores protection, Blank enables writing
JsonDocument overrides;

void freeDetail() {
    free(det.cover); free(det.shot);
    det.cover = det.shot = nullptr;
}

// ---------- floppy drives and the disk plan (2026-12-14, as web/server.py drives_why / plan_of) ----------
// A title's drives: its own count, else its machine's ("D"), else one per disk up to 4 (a Workbench or hard-disk title 2).
// Its plan: which disk Play puts in each drive (disk index, -1 empty, -2 one of My disks), its own where it has one,
// else disk k in DF(k), a disk never twice.
void showToast(const String &s);
struct Slot { int disk = -1; String my; bool operator==(const Slot &o) const { return disk == o.disk && my == o.my; } };

int drivesNow(bool own = true) {
    if (own && det.drivesOwn >= 1 && det.drivesOwn <= 4) return det.drivesOwn;
    if (int m = machineDrives(det.profile)) return m;
    if (!det.machineEditable || !det.hdd.empty()) return 2;
    return max(1, min(4, (int)det.diskPaths.size()));
}

std::vector<Slot> planNow(bool own = true) {
    int n = drivesNow(), disks = det.diskPaths.size();
    std::vector<Slot> p(n);
    std::vector<bool> set(n, false);
    if (own)
        for (int d = 0; d < n && d < (int)det.planOwn.size(); d++) {
            p[d].disk = det.planOwn[d];
            p[d].my = det.planMy[d];
            set[d] = true;
        }
    for (int d = 0; d < n; d++) {
        if (set[d]) continue;
        bool used = false;
        for (int e = 0; e < n; e++) if (set[e] && p[e].disk == d) used = true;
        p[d].disk = d < disks && !used ? d : -1;
    }
    return p;
}

// One drive of the plan as words ("Disk 2", "my disk ppDroids", "empty").
String slotDesc(const Slot &sl) {
    if (sl.disk == -2) return "my disk \"" + sl.my + "\"";
    if (sl.disk >= 0 && sl.disk < (int)det.diskLabels.size()) { String t = det.diskLabels[sl.disk]; t.trim(); return t.length() <= 2 ? "Disk " + t : t; }
    return "empty";
}

// Before Play the Disks page shows and changes the plan; while the title runs (one of its disks in a drive) the drives.
bool disksLive() {
    for (int d = 0; d < 4; d++)
        for (const String &p : det.diskPaths)
            if (drives[d].path.length() && drives[d].path == p) return true;
    return false;
}

// The title's own drives and plan: on this screen now, and into the list in the background (every device sees it).
// A plan that is the default again, or a count that is, is not kept.
void saveDrives(int own, const std::vector<Slot> &plan) {
    if (!libsyncActive()) { showToast("No title list on the Pico: not saved"); return; }
    det.drivesOwn = own;
    if (drivesNow(false) == own) det.drivesOwn = 0;
    det.planOwn.clear(); det.planMy.clear();
    std::vector<Slot> def = planNow(false);
    bool isDef = plan.size() == def.size();
    for (size_t i = 0; isDef && i < plan.size(); i++) if (!(plan[i] == def[i])) isDef = false;
    String json;
    if (!plan.empty() && !isDef) {
        JsonDocument d;
        JsonArray a = d.to<JsonArray>();
        for (const Slot &sl : plan) {
            det.planOwn.push_back(sl.disk);
            det.planMy.push_back(sl.my);
            if (sl.disk == -2) a.add(sl.my); else a.add(sl.disk);
        }
        serializeJson(d, json);
    }
    const Entry &e = secs[cur].entries[det.entry];
    libsyncSetDrives(secs[cur].dir, e.id, e.folder, det.drivesOwn, json);
    dirty = true;
}

void openDetail(int i) {
    freeDetail();
    Section &s = secs[cur];
    const Entry &e = s.entries[i];
    det = Detail();
    det.entry = i;
    det.title = e.title;
    det.disks = e.disks;
    det.aga = strchr(e.flags, 'A');
    size_t len;
    if (char *j = slurp(entryPath(s, e.id, ".json").c_str(), len)) {
        JsonDocument d;
        if (!deserializeJson(d, j, len)) {
            det.title = d["title"] | e.title;
            det.developer = d["developer"] | "";
            det.publisher = d["publisher"] | "";
            det.year = d["year"] | "";
            det.description = d["description"] | "";
            det.unsupported = d["unsupported"] | "";
            det.warn = d["warn"] | "";
            const char *key = d["key"] | "";
            const char *ov = overrides[key] | (const char *)nullptr;
            const char *pr = d["profile"] | (const char *)nullptr;
            det.key = key;
            det.defProfile = pr ? pr : (det.aga ? "A1200" : "A500");
            det.profile = ov ? ov : det.defProfile.c_str();
            det.machineEditable = strcmp(s.dir, "workbench") != 0;
            if (!det.machineEditable) { det.profile = pr ? pr : "A1200"; det.description = d["about"] | ""; }
            for (JsonVariant k : d["disks"].as<JsonArray>()) {
                det.diskPaths.push_back(String(k["p"] | ""));
                det.diskLabels.push_back(String(k["l"] | ""));
            }
            for (JsonVariant h : d["hdd"].as<JsonArray>()) det.hdd.push_back(h.as<String>());
            det.drivesOwn = d["drives"] | 0;
            if (det.drivesOwn < 1 || det.drivesOwn > 4) det.drivesOwn = 0;
            for (JsonVariant v : d["plan"].as<JsonArray>()) {
                if (v.is<const char *>()) { det.planOwn.push_back(-2); det.planMy.push_back(String(v.as<const char *>())); }
                else { int k = v | -1; det.planOwn.push_back(k >= -1 && k < (int)det.diskPaths.size() ? k : -1); det.planMy.push_back(""); }
            }
            for (JsonPair kv : d["options"].as<JsonObject>()) det.options.push_back({kv.key().c_str()[0], kv.value().as<int>()});
            JsonObject w = d["whd"];
            if (!w.isNull()) {
                det.whdProfile = w["profile"] | "A1200";
                det.whdAdf = w["adf"] | "Launcher/whdlaunch.adf";
                for (JsonVariant h : w["hdd"].as<JsonArray>()) det.whdHdd.push_back(h.as<String>());
                for (JsonPair kv : w["options"].as<JsonObject>()) det.whdOptions.push_back({kv.key().c_str()[0], kv.value().as<int>()});
                for (JsonVariant l : w["l"].as<JsonArray>()) {
                    det.whdNames.push_back(String(l["n"] | ""));
                    det.whdCmds.push_back(String(l["c"] | ""));
                }
                if (!w["u"].isNull()) {
                    det.whdUpdAdf = w["u"]["adf"] | "";
                    det.whdUpdText = w["u"]["t"] | "";
                    det.whdUpdDone = whdUpdated(det.key);
                    det.whdCheckAt = 1;     // read the marker as soon as the Pico is free (whdUpdTick)
                }
            }
        }
        free(j);
    }
    det.cover = decodeJpeg(entryPath(s, e.id, ".cvr"), det.cw, det.ch);
    page = DETAIL;
}

Rect backRect() { return {4, 3, 56, 26}; }
Rect backHit() { return {0, 0, 80, 48}; }      // finger-sized; the drawn button is smaller
Rect playRect() { return {W - 120, H - BAR + 4, 112, BAR - 8}; }
// PLAY only for something it can boot: floppy disks, a hard disk of its own, or a Workbench (as the web launcher).
// A WHDLoad-only title ("disks": []) has Play WHDLoad only: PLAY booted an empty A500 to the Kickstart screen
// (Steve's "Dizzy: Spellbound", 2026-12-18).
bool canPlay() { return !det.diskPaths.empty() || !det.hdd.empty() || !det.machineEditable; }
bool hasShot() {
    if (det.entry < 0) return false;
    TouchBusGuard g;
    return SD.exists(entryPath(secs[cur], secs[cur].entries[det.entry].id, ".scr"));
}

// The buttons left of Play, nearest first: only those that apply to this entry.
enum BarBtn { B_SHOT, B_DISKS, B_MACH };
struct BarItem { BarBtn id; Rect r; };
std::vector<BarItem> barButtons() {
    std::vector<BarBtn> ids;
    if (hasShot()) ids.push_back(B_SHOT);
    ids.push_back(B_DISKS);
    if (det.machineEditable) ids.push_back(B_MACH);
    std::vector<BarItem> out;
    int x = canPlay() ? playRect().x - 6 : W - 8;       // no PLAY: the others move up to the corner
    for (BarBtn id : ids) {
        int w = id == B_MACH ? 124 : 104;               // "Machine: A1200 4MB" needs the extra width
        x -= w;
        out.push_back({id, {x, H - BAR + 4, w, BAR - 8}});
        x -= 6;
    }
    return out;
}

// Play WHDLoad: a strip above the bottom bar, only for a game with a WHDLoad version. Several WHDLoad icons
// (a game and its data disks): the left button steps through them.
int whdStrip() { return det.whdCmds.empty() ? 0 : 38; }
Rect whdPlayRect() { return {W - 180, H - BAR - 34, 174, 30}; }
Rect whdPickRect() { return {W - 180 - 6 - 170, H - BAR - 34, 170, 30}; }
Rect whdUpdRect() { return {6, H - BAR - 34, 112, 30}; }   // Update slave: over the label (left of the pick button)

void drawDetail() {
    cv->fillScreen(C_BG);
    // scrolling text first; the header and bottom bar are drawn over its edges
    int x = 140, y = HEADER + 6 - (int)det.scroll, w = W - x - 8;
    int top = HEADER, bottom = H - BAR - whdStrip();
    int h = wrapText(x, y, det.title, 2, C_TEXT, w, top, bottom);
    y += h + 4;
    auto line = [&](const String &label, const String &v) {
        if (!v.length()) return;
        if (y + 10 > top && y < bottom) { text(x, y, label, 1, C_DIM); text(x + 78, y, v, 1, C_TEXT); }
        y += 12;
    };
    line("Developer", det.developer);
    line("Publisher", det.publisher);
    line("Year", det.year);
    line("Machine", det.profile);
    line("Disks", String(det.disks) + (det.aga ? "  (AGA)" : ""));
    if (det.unsupported.length()) y += wrapText(x, y + 2, "UNSUPPORTED: " + det.unsupported, 1, C_WARN, w, top, bottom) + 4;
    if (det.warn.length()) y += wrapText(x, y + 2, det.warn, 1, C_WARN, w, top, bottom) + 4;
    if (det.whdUpdAdf.length() && det.whdUpdText.length()) {
        const char *head = det.whdUpdState == 1 ? "Up to date: the Amiga has this update. "
                           : det.whdUpdJust     ? "Update in progress: see the Amiga for the patch progress. "
                           : det.whdUpdState == 0 ? (det.whdUpdDone ? "Sent earlier but not finished on the Amiga: "
                                                                    : "Newer WHDLoad slave: ")
                           : det.whdUpdDone     ? "Update sent from this screen earlier: "
                                                : "Newer WHDLoad slave: ";
        bool dim = det.whdUpdState == 1 || (det.whdUpdDone && !det.whdUpdJust && det.whdUpdState == -1);
        y += wrapText(x, y + 2, String(head) + det.whdUpdText, 1, dim ? C_DIM : C_ACCENT, w, top, bottom) + 4;
    }
    y += 6;
    y += wrapText(x, y, det.description, 1, C_TEXT, w, top, bottom);
    det.textH = y + (int)det.scroll - (HEADER + 6);

    // cover (or the icon at 3x when there is no art)
    if (det.cover) {
        cv->draw16bitRGBBitmap(10, HEADER + 6, det.cover, det.cw, det.ch);
    } else if (const uint16_t *px = iconFor(cur, secs[cur].entries[det.entry].id)) {
        for (int r = 0; r < ICON_H; r++)
            for (int c = 0; c < ICON_W; c++)
                cv->fillRect(14 + c * 3, HEADER + 10 + r * 3, 3, 3, px[r * ICON_W + c]);
    }
    header(secs[cur].name, String(det.entry + 1) + "/" + String(secs[cur].entries.size()));
    {   // the favourite star, where the list has its own: gold and filled when it is one
        Rect r = favRect();
        bool f = isFav(favKey(det.entry));
        cv->fillRoundRect(r.x, r.y, r.w, r.h, 6, C_BTN);
        drawStar(r.x + r.w / 2, r.y + r.h / 2 + 1, 10, C_STAR, f);
    }
    button(controlsDetailBtn(), "Controls", 1);
    cv->fillRect(0, H - BAR, W, BAR, C_HEAD);
    for (const BarItem &b : barButtons()) {
        if (b.id == B_SHOT) button(b.r, "Screenshot", 1);
        else if (b.id == B_DISKS) button(b.r, det.diskPaths.size() > 1 ? (String("Disks: ") + det.diskPaths.size()).c_str() : "Drives", 1);
        else {
            // a machine name that is none of the machines (seen 2026-12-07: "La=?..."): logged, and the right one shown
            int n;
            const char *const *names = profileNames(n);
            bool known = false;
            for (int i = 0; i < n; i++) if (det.profile == names[i]) known = true;
            if (!known && n) {                          // (none defined at all: the name is shown, Play says why)
                Serial.printf("detail: bad machine name, %u bytes:", (unsigned)det.profile.length());
                for (size_t i = 0; i < det.profile.length() && i < 24; i++) Serial.printf(" %02x", (uint8_t)det.profile[i]);
                const char *ov = overrides[det.key.c_str()] | (const char *)nullptr;
                Serial.printf(" (key '%s', override '%s', default '%s')\n", det.key.c_str(), ov ? ov : "", det.defProfile.c_str());
                det.profile = ov ? String(ov) : det.defProfile;
            }
            button(b.r, (String("Machine: ") + det.profile).c_str(), 1);
        }
    }
    bool bad = det.unsupported.length();
    if (canPlay()) button(playRect(), bad ? "Can't play" : "PLAY", bad ? 1 : 2, !bad);
    if (whdStrip()) {
        cv->fillRect(0, H - BAR - whdStrip(), W, whdStrip(), C_BG);
        if (det.whdUpdAdf.length())
            button(whdUpdRect(), det.whdUpdState == 1 || (det.whdUpdDone && det.whdUpdState == -1) ? "Update again" : "Update slave", 1);
        else text(8, H - BAR - 23, "From the hard disk:", 1, C_DIM);
        if (det.whdCmds.size() > 1) {
            String n = det.whdNames[det.whdSel];
            if (n.length() > 24) n = n.substring(0, 24);
            button(whdPickRect(), (n + " >").c_str(), 1);
        }
        button(whdPlayRect(), "Play WHDLoad", 1, true);
    }
}

void drawPlayOverlay() {
    PlayState st = playState();
    if (st == PLAY_IDLE) return;
    int oy = (H - 192) / 2;                             // centred on any screen height
    cv->fillRoundRect(24, oy, W - 48, 192, 10, C_BG);
    cv->drawRoundRect(24, oy, W - 48, 192, 10, st == PLAY_FAILED ? C_WARN : C_ACCENT);
    cv->drawRoundRect(25, oy + 1, W - 50, 190, 9, st == PLAY_FAILED ? C_WARN : C_ACCENT);
    textFit(36, oy + 12, playHeading(), 2, st == PLAY_FAILED ? C_WARN : C_ACCENT, W - 72);
    textFit(36, oy + 36, playSubject().length() ? playSubject() : det.title, 1, C_TEXT, W - 72);
    std::vector<String> log = playLog();
    int first = log.size() > 8 ? log.size() - 8 : 0, y = oy + 56;
    for (size_t i = first; i < log.size(); i++, y += 12)
        textFit(36, y, log[i], 1, log[i].startsWith("ERROR") || log[i].startsWith("usage") ? C_WARN : C_DIM, W - 72);
    if (st == PLAY_RUNNING) text(36, oy + 172, playStatus(), 1, C_ACCENT);
    else if (st == PLAY_FAILED) text(36, oy + 172, "Tap to close", 1, C_TEXT);
}

// Disk picker: choose a drive at the top (DF0 ... as many as the title gets), then tap a disk. Before Play (none of
// the title's disks in a drive) that changes the plan, which disk Play puts in each drive (saved in the list); while
// the title runs it puts the disk in now (the web launcher's "Disk N"), Eject leaves the drive empty. "Drives" sets the
// title's own number of floppy drives (Play gives the Amiga that many).
int dfCount() {                                         // the DF buttons: the title's drives; My disks from the
    if (page == MYDISKS && !mdPlanMode()) {             // landing: the drives the Amiga has now
        int n = picoDisksSnapshot().driveCount;
        return n >= 1 && n <= 4 ? n : 2;
    }
    return drivesNow();
}
// The Disks page as the web launcher's (2026-12-14): labelled rows "Floppy Drives" 1-4, "Configure Drive" DF0..,
// "Game Disks" (Disk 1, Disk 2...; Empty in the plan), "My Disks" (as many as fit, then More...). My disks keeps its
// DF buttons in the header.
constexpr int LBL_W = 104;                              // the row labels' column
Rect dfHit(int d) {
    if (page == DISKS) return {LBL_W + d * 64, HEADER + 38, 58, 30};
    int n = dfCount();
    return {W - n * 58 - 4 + d * 58, 0, 58, HEADER + 8};
}
Rect dfDraw(int d) {
    if (page == DISKS) return {LBL_W + d * 64, HEADER + 38, 58, 28};
    int n = dfCount();
    return {W - n * 58 + d * 58, 3, 54, 26};
}
Rect ejectRect() { return {6, H - BAR + 4, (W - 18) / 2, BAR - 8}; }
Rect writeRect() { return {W - 180, H - BAR - 34, 174, 30}; }
Rect blankRect() { return {12 + (W - 18) / 2, H - BAR + 4, (W - 18) / 2, BAR - 8}; }
bool countRow() { return det.machineEditable && !det.diskPaths.empty(); }
Rect countRect(int i) { return {LBL_W + i * 52, HEADER + 4, 46, 28}; }     // Floppy Drives 1 2 3 4
int disksTop() { return HEADER + 72; }
int myRowY();

// n cells: the title's disks, plus Empty before Play
Rect diskCell(int i, int n) {
    int cols = 5, rows = (n + cols - 1) / cols;
    int avail = myRowY() - 4 - disksTop();
    int ch = min(32, (avail - (rows - 1) * 4) / max(1, rows)), cw = (W - LBL_W - 6) / cols;
    return {LBL_W + (i % cols) * cw, disksTop() + (i / cols) * (ch + 4), cw - 4, ch};
}
int myRowY() { return H - BAR - 30 - 34; }              // above the caption line and the bottom bar

// "1" or "A" reads "Disk 1" / "Disk A"; a named disk (Workbench's Extras) keeps its name
String diskName(const String &l) { String t = l; t.trim(); return t.length() <= 2 ? "Disk " + t : l; }

// The My Disks row: name buttons as many as fit, the last "More..." when they do not all fit (name "" = More...).
std::vector<std::pair<Rect, String>> myButtons() {
    std::vector<std::pair<Rect, String>> out;
    const std::vector<std::string> &names = picoDisksSnapshot().list.names;
    int x = LBL_W, y = myRowY(), right = W - 6, moreW = 70;
    for (size_t i = 0; i < names.size(); i++) {
        int w = min(150, (int)names[i].size() * 6 + 16);
        bool last = i + 1 == names.size();
        if (x + w > right - (last ? 0 : moreW + 6)) { out.push_back({{x, y, moreW, 28}, ""}); return out; }
        out.push_back({{x, y, w, 28}, String(names[i].c_str())});
        x += w + 6;
    }
    return out;
}

// The OTHER drive this disk of the entry is in (-1 none): in the plan, or (while it runs) in the drives. One image must
// never be in two drives: the Pico then maps the same sectors to both (seen with Flowers: same "direct mapping"
// address for both), the Amiga sees two disks with one name, and ejecting one left the other's disk invisible to
// Workbench. By path above all (2026-12-05): the Pico's `drives` reply gives only paths.
int otherDrive(int disk) {
    if (!disksLive()) {
        std::vector<Slot> p = planNow();
        for (int d = 0; d < (int)p.size(); d++) if (d != dfSel && p[d].disk == disk) return d;
        return -1;
    }
    for (int d = 0; d < 4; d++) {
        if (d == dfSel) continue;
        const DriveState &o = drives[d];
        if (disk >= 0 && disk < (int)det.diskPaths.size() && o.path.length() && o.path == det.diskPaths[disk]) return d;
        if (o.sec == cur && o.entry == det.entry && o.disk == disk) return d;
    }
    return -1;
}

void drawDisks() {
    cv->fillScreen(C_BG);
    int n = det.diskPaths.size(), nd = drivesNow();
    bool live = disksLive();
    std::vector<Slot> plan = planNow();
    if (dfSel >= nd) dfSel = 0;
    auto label = [](int y, const char *t) { text(8, y + 10, t, 1, C_TEXT); };
    if (countRow()) {
        text(8, HEADER + 6, "Number of", 1, C_TEXT);          // two lines: the label column is narrow
        text(8, HEADER + 18, "Floppy Drives", 1, C_TEXT);
        for (int i = 0; i < 4; i++) {
            bool on = i + 1 == nd;
            button(countRect(i), String(i + 1).c_str(), 2, on);
            if (on && det.drivesOwn) cv->drawRoundRect(countRect(i).x - 1, countRect(i).y - 1, 48, 30, 7, C_WARN);   // its own
        }
    }
    label(HEADER + 38, "Configure Drive");
    for (int d = 0; d < nd; d++) button(dfDraw(d), (String("DF") + d).c_str(), 2, d == dfSel);
    label(disksTop(), "Game Disks");
    if (!n) text(LBL_W, disksTop() + 10, "No floppy disks in this entry.", 1, C_DIM);
    int cells = n + (live || !n ? 0 : 1);               // + Empty, before Play
    for (int i = 0; i < cells; i++) {
        Rect cell = diskCell(i, cells);
        if (i == n) { button(cell, "Empty", 1, dfSel < (int)plan.size() && plan[dfSel].disk == -1); continue; }
        String lab = diskName(det.diskLabels[i]);
        int fit = (cell.w - 4) / 6;                     // a long name (up to 12) cut to the button, with "."
        if ((int)lab.length() > fit) lab = lab.substring(0, fit - 1) + ".";
        bool here = live ? drives[dfSel].sec == cur && drives[dfSel].entry == det.entry && drives[dfSel].disk == i ||
                               (drives[dfSel].path.length() && drives[dfSel].path == det.diskPaths[i])
                         : dfSel < (int)plan.size() && plan[dfSel].disk == i;
        int o = otherDrive(i);
        int sz = (int)lab.length() * 12 <= cell.w - 6 && cell.h >= (o >= 0 ? 28 : 24) ? 2 : 1;
        if (o < 0) { button(cell, lab.c_str(), sz, here); continue; }
        // two lines, both centred: the disk, and the drive it is in (it cannot go in this drive too)
        button(cell, "", sz, here);
        String in = String("in DF") + o;
        int top = cell.y + (cell.h - (8 * sz + 2 + 8)) / 2;
        text(cell.x + (cell.w - (int)lab.length() * 6 * sz) / 2, top, lab, sz, here ? C_BG : C_TEXT);
        text(cell.x + (cell.w - (int)in.length() * 6) / 2, top + 8 * sz + 2, in, 1, here ? C_BG : C_ACCENT);
    }
    label(myRowY(), "My Disks");
    PicoDisks pd = picoDisksSnapshot();
    if (!pd.have) text(LBL_W, myRowY() + 10, picoDisksState() == FETCH_FAILED ? "Cannot read them" : "Reading...", 1, C_DIM);
    else if (pd.list.names.empty()) text(LBL_W, myRowY() + 10, "None yet (My disks... makes one)", 1, C_DIM);
    for (const auto &b : myButtons()) {
        if (!b.second.length()) { button(b.first, "More...", 1); continue; }
        String path = diskparse::path(b.second.c_str()).c_str();
        bool here = live ? drives[dfSel].path == path : plan[dfSel].disk == -2 && plan[dfSel].my == b.second;
        button(b.first, b.second.c_str(), 1, here);
    }
    if (live) {
        textFit(8, H - BAR - 23, String("DF") + dfSel + " now: " + drives[dfSel].desc, 1, C_DIM, W - 196);
        button(writeRect(), writeEnabled ? "Writing: ENABLED" : "Writing: protected", 1, writeEnabled);
        button(ejectRect(), (String("Eject DF") + dfSel).c_str(), 2);
    } else {
        textFit(8, H - BAR - 23, String("Play puts in DF") + dfSel + ": " + slotDesc(plan[dfSel]) +
                (det.planOwn.empty() ? " (the default)" : ""), 1, C_DIM, W - 16);
        if (!det.planOwn.empty()) button(ejectRect(), "Reset to default", 2);
    }
    button(blankRect(), "My disks...", 2);
    header("Disks", "");
    // its disks are in the drives (it is running): a disk chosen now goes in now, and is not saved in its plan
    if (live) text(W - 6 * 46 - 8, 12, "As the game is running: changes are not saved.", 1, C_WARN);
}

void drawShot() {
    cv->fillScreen(C_BG);
    if (det.shot) cv->draw16bitRGBBitmap((W - det.sw) / 2, (H - det.sh) / 2, det.shot, det.sw, det.sh);
    text(8, H - 12, "tap to close", 1, C_DIM);
}

// ---------- input ----------
// ---------- the Pico's WiFi: saved networks, networks in range, on-screen keyboard ----------
// Reading is done by picowifi.cpp in the background; changing anything (connect, join, forget) goes through
// the progress overlay (play.h opStart), so a join that takes half a minute is shown and can be waited out.
constexpr int WROW = 30;                                // list row height on the WiFi pages
int wTop() { return HEADER + 46; }                      // the list starts below the status block
int wListH() { return H - BAR - wTop(); }
String wsel;                                            // selected network name (saved list or scan list)
uint32_t forgetArmedAt = 0;                             // Forget needs a second tap within a few seconds
Page kbBack = WIFI;                                     // where the keyboard page returns to
String kbSsid, kbText;                                  // network being joined / what is typed
bool kbAskSsid = false;                                 // typing the network name (an "Other network"), then the password
bool kbDisk = false;                                    // naming a new disk for My disks instead
bool kbSearch = false;                                  // typing a search (kbFindAll: over every section)
bool kbFindAll = false;
int kbFound = 0;                                        // titles the search typed so far finds (shown as it is typed)
bool kbShift = false, kbSymbols = false, kbShow = false;
bool wifiOpActive = false;                              // a WiFi change is running or its overlay is showing
bool kbName = false;                                    // first-run: naming a new system
bool kbFirstPass = false;                               // first-run: the screen's password for the Pico's network
bool firstRun = false;                                  // no wifi.json: the setup pages instead of the landing page
bool frOpActive = false;                                // first-run: the 'name' command is running or showing
void frFinish(const String &ssid, const String &pass);  // first-run setup, below
void frSkipWifi();

enum KeyId { K_CHAR, K_SHIFT, K_BKSP, K_LAYER, K_SHOW, K_OK };
struct Key { Rect r; KeyId id; char c; String label; };

void buildKeys(std::vector<Key> &ks) {
    ks.clear();
    const int top = HEADER + 44, gap = 3, rows = 5;
    const int kh = min(40, (H - top - 4) / rows - gap), unit = (W - 12) / 10;
    auto add = [&](int row, float x0, float units, KeyId id, char c, const String &label) {
        ks.push_back({{6 + (int)(x0 * unit), top + row * (kh + gap), (int)(units * unit) - gap, kh}, id, c, label});
    };
    const char *r0 = kbSymbols ? "!@#$%^&*()" : "1234567890";
    const char *r1 = kbSymbols ? "-_=+[]{}\\|" : "qwertyuiop";
    const char *r2 = kbSymbols ? "`~:'\"<>?/" : "asdfghjkl";
    const char *r3 = "zxcvbnm";
    auto shifted = [&](char c) { return (kbShift && !kbSymbols && c >= 'a' && c <= 'z') ? (char)(c - 32) : c; };
    for (int i = 0; i < 10; i++) add(0, i, 1, K_CHAR, r0[i], String(r0[i]));
    for (int i = 0; i < 10; i++) add(1, i, 1, K_CHAR, shifted(r1[i]), String(shifted(r1[i])));
    for (int i = 0; i < 9; i++) add(2, 0.5f + i, 1, K_CHAR, shifted(r2[i]), String(shifted(r2[i])));
    if (!kbSymbols) {
        add(3, 0, 1.5f, K_SHIFT, 0, "Shift");
        for (int i = 0; i < 7; i++) add(3, 1.5f + i, 1, K_CHAR, shifted(r3[i]), String(shifted(r3[i])));
    }
    add(3, 8.5f, 1.5f, K_BKSP, 0, "Del");
    add(4, 0, 1.5f, K_LAYER, 0, kbSymbols ? "abc" : "?123");
    add(4, 1.5f, 1, K_CHAR, ',', ",");
    add(4, 2.5f, 3.5f, K_CHAR, ' ', "space");
    add(4, 6, 1, K_CHAR, '.', ".");
    bool plain = kbAskSsid || kbDisk || kbName || kbSearch;   // nothing to hide
    if (!plain) add(4, 7, 1.5f, K_SHOW, 0, kbShow ? "Hide" : "Show");
    add(4, plain ? 7 : 8.5f, plain ? 3 : 1.5f, K_OK, 0,
        kbSearch ? "Show" : kbName ? (firstRun ? "Name it" : "Rename") : kbFirstPass ? "Save" : kbDisk ? "Create" :
        kbAskSsid ? "Next" : "Join");
}

void drawKeyboard() {
    cv->fillScreen(C_BG);
    if (kbSearch) header(kbFindAll ? String("Search all titles") : String("Search ") + secs[cur].name,
                         kbText.length() ? String(kbFound) + " found" : String(""));
    else if (kbDisk) header(String("Name the new disk (DF") + dfSel + ")", "1-30 chars");
    else if (kbName) header(firstRun ? "Name this system" : "Rename this system", "1-20 chars");
    else if (kbFirstPass) header(String("Password for ") + kbSsid, "8-63 chars");
    else header(kbAskSsid ? "Network name" : String("Join ") + kbSsid, kbAskSsid ? "1-32 chars" : "8-63 chars");
    Rect f = {6, HEADER + 4, W - 12, 34};
    cv->fillRoundRect(f.x, f.y, f.w, f.h, 6, C_ROW_A);
    cv->drawRoundRect(f.x, f.y, f.w, f.h, 6, C_ACCENT);
    String shown = (kbAskSsid || kbDisk || kbName || kbSearch || kbShow) ? kbText : String(std::string(kbText.length(), '*').c_str());
    int fit = (f.w - 20) / 12 - 1;                      // size-2 characters that fit; show the end of a long entry
    if ((int)shown.length() > fit) shown = String("<") + shown.substring(shown.length() - fit + 1);
    text(f.x + 10, f.y + 9, shown + "_", 2, C_TEXT);
    std::vector<Key> ks;
    buildKeys(ks);
    for (const Key &k : ks) {
        bool primary = k.id == K_OK || (k.id == K_SHIFT && kbShift) || (k.id == K_SHOW && kbShow);
        int size = k.label.length() == 1 ? 2 : 1;
        button(k.r, k.label.c_str(), size, primary);
    }
}

String signalText(int rssi) { return rssi == 0 ? String("in use") : String(rssi) + " dBm"; }

void drawWifiRows(int count, const std::function<void(int, const Rect &)> &row, float sc) {
    for (int i = 0; i < count; i++) {
        int y = wTop() + i * WROW - (int)sc;
        if (y + WROW <= wTop() || y >= H - BAR) continue;
        row(i, {0, y, W, WROW});
    }
}

void drawWifiBar(const char *a, const char *b, const char *c, bool bOn) {
    cv->fillRect(0, H - BAR, W, BAR, C_BG);
    int bw = (W - 24) / 3;
    button({6, H - BAR + 4, bw, BAR - 8}, a, 2);
    if (bOn) button({12 + bw, H - BAR + 4, bw, BAR - 8}, b, 2);
    else {                                              // greyed: nothing selected
        cv->drawRoundRect(12 + bw, H - BAR + 4, bw, BAR - 8, 6, C_DIM);
        text(12 + bw + (bw - (int)strlen(b) * 12) / 2, H - BAR + 4 + (BAR - 8 - 16) / 2, b, 2, C_DIM);
    }
    button({18 + 2 * bw, H - BAR + 4, bw, BAR - 8}, c, 2);
}

float wMax(int n) { return max(0.0f, (float)n * WROW - wListH()); }

void drawWifiStatus(const PicoWifi &w, FetchState fs) {
    cv->fillRect(0, HEADER, W, wTop() - HEADER, C_BG);
    if (fs == FETCH_BUSY && !w.haveStatus) { text(10, HEADER + 10, "Reading the Pico's WiFi...", 2, C_DIM); return; }
    if (!w.haveStatus) { textFit(10, HEADER + 10, fs == FETCH_FAILED ? String("Cannot read: ") + w.error : String("No answer from the Pico"), 1, C_WARN, W - 20); return; }
    if (w.status.connected) {
        textFit(10, HEADER + 6, String("Connected: ") + w.status.ssid.c_str(), 2, C_ACCENT, W - 20);
        text(10, HEADER + 26, String(w.status.ip.c_str()) + (w.status.hasRssi ? String("   ") + w.status.rssi + " dBm" : String("")) +
                              (pico.linkUsed().length() ? String("   via ") + pico.linkUsed() : String("")), 1, C_DIM);
    } else {
        text(10, HEADER + 6, "Not connected", 2, C_WARN);
        text(10, HEADER + 26, "Pick a saved network and tap Connect", 1, C_DIM);
    }
}

void drawWifi() {
    cv->fillScreen(C_BG);
    PicoWifi w = picoWifiSnapshot();
    FetchState fs = picoWifiState();
    drawWifiRows(w.saved.size(), [&](int i, const Rect &r) {
        const wifiparse::Saved &s = w.saved[i];
        bool sel = wsel == s.ssid.c_str();
        cv->fillRect(r.x, r.y, r.w, r.h - 1, sel ? C_BTN_DOWN : (i % 2 ? C_ROW_B : C_ROW_A));
        textFit(10, r.y + 7, s.ssid.c_str(), 2, C_TEXT, W - 150);
        if (s.connected) text(W - 90, r.y + 11, "connected", 1, C_ACCENT);
        else if (s.noPassword) text(W - 90, r.y + 11, "no password", 1, C_DIM);
    }, scroll);
    if (w.haveSaved && w.saved.empty()) text(14, wTop() + 12, "No saved networks. Tap Scan / add.", 1, C_DIM);
    drawWifiStatus(w, fs);
    header("Pico WiFi", fs == FETCH_BUSY ? "reading..." : "");
    bool conn = w.haveStatus && w.status.connected;
    drawWifiBar(wsel.length() ? "Connect" : "Best", "Forget", "Scan / add", wsel.length() > 0 && !(conn && wsel == w.status.ssid.c_str()));
    (void)conn;
}

void drawWscan() {
    cv->fillScreen(C_BG);
    PicoWifi w = picoWifiSnapshot();
    FetchState fs = picoWifiState();
    drawWifiRows(w.found.size(), [&](int i, const Rect &r) {
        const wifiparse::Found &f = w.found[i];
        bool sel = wsel == f.ssid.c_str();
        cv->fillRect(r.x, r.y, r.w, r.h - 1, sel ? C_BTN_DOWN : (i % 2 ? C_ROW_B : C_ROW_A));
        textFit(10, r.y + 7, f.ssid.c_str(), 2, wifiparse::clearlyNotWpa2(f.security) ? C_DIM : C_TEXT, W - 190);
        text(W - 170, r.y + 11, signalText(f.rssi) + (f.saved ? "  saved" : "") + (wifiparse::clearlyNotWpa2(f.security) ? String("  ") + f.security.c_str() : String("")), 1,
             f.saved ? C_ACCENT : C_DIM);
    }, scroll);
    cv->fillRect(0, HEADER, W, wTop() - HEADER, C_BG);
    if (picoWifiScanning() && fs == FETCH_BUSY) text(10, HEADER + 10, "Scanning...", 2, C_DIM);
    else if (fs == FETCH_FAILED) textFit(10, HEADER + 10, String("Cannot scan: ") + w.error, 1, C_WARN, W - 20);
    else {
        text(10, HEADER + 6, String(w.found.size()) + (w.found.size() == 1 ? " network" : " networks") + " in range", 2, C_TEXT);
        text(10, HEADER + 26, firstRun ? "The Pico's WiFi: tap one, then Use. Skip = Bluetooth only."
                                       : "Tap one, then Use. Saved ones join with their password.", 1, C_DIM);
    }
    header(firstRun ? "WiFi for the system" : "Networks in range", "");
    drawWifiBar("Rescan", "Use", firstRun ? "Skip" : "Other...", wsel.length() > 0);
}

struct Pointer {
    bool down = false, moved = false, consumed = false;   // consumed: acted on press, ignore the rest
    bool stoppedFling = false;          // this touch only stopped a fling: it must not open a game
    int samples = 0;                    // the first readings as pressure builds are skewed
    int sx = 0, sy = 0, y = 0;
    float scroll0 = 0;                  // scroll position when the touch began
    uint32_t histMs[8] = {};            // recent positions, for fling speed
    int histY[8] = {};
    int histN = 0;
} ptr;
uint32_t lastContact;
int lastSx;
float flingV = 0;                       // scroll px per ms

// longer messages stay up longer (a second more for every 25 characters past 30)
void showToast(const String &s) { toast = s; toastUntil = millis() + 2500 + max(0, (int)s.length() - 30) * 40; dirty = true; }

// ---------- WiFi pages: taps ----------
String q(const String &s) { return String(wifiparse::quote(s.c_str()).c_str()); }      // one quoted shell argument

void wifiRefresh(bool scan) { picoWifiFetch(pico, scan); }

int wifiCount() {
    PicoWifi w = picoWifiSnapshot();
    return page == WSCAN ? (int)w.found.size() : (int)w.saved.size();
}

void wifiOpen(Page p) {
    page = p;
    scroll = 0; flingV = 0;
    wsel = "";
    forgetArmedAt = 0;
    dirty = true;
    wifiRefresh(p == WSCAN);
}

// A change on the Pico (connect, join, forget) with the progress overlay. A join takes up to 25 s a try, the Pico
// tries a hotspot that does not answer three times and then goes back to the old network: up to about 105 s.
bool wifiOp(const String &cmd, const String &subject, const char *run, const char *ok, const char *fail) {
    if (!pico.available()) { showToast("No link to the Pico"); return false; }
    if (picoWifiState() == FETCH_BUSY) { showToast("Busy, try again"); return false; }
    if (!opStart(pico, {cmd}, subject, subject, run, ok, fail, 120000)) { showToast("Already busy"); return false; }
    wifiOpActive = true;
    return true;
}

void kbOpen(const String &ssid, Page back) {
    kbSsid = ssid; kbText = ""; kbAskSsid = ssid.length() == 0; kbDisk = false; kbName = kbFirstPass = false;
    kbSearch = false;
    kbShift = kbSymbols = false;
    kbShow = true;                                      // passwords are shown as typed; the Hide key masks them
    kbBack = back;
    page = WKEY;
    dirty = true;
}

void mdCreate(const String &name);                      // My disks, below
void frNameSubmit(const String &name);                  // first-run setup, below
void sysRenameSubmit(const String &name);               // the System page, below

// Search: the keyboard counts the matches as it is typed; Show lists them (an empty search: none, back where it began)
int findCount(const std::string &key, bool all) {
    int n = 0;
    for (int sc = all ? groupFrom() : cur; sc <= (all ? groupTo() : cur); sc++)
        for (int i = 0; i < (int)secs[sc].entries.size(); i++)
            if ((!favOnly || favOf(sc, i)) && (!testedOnly || strchr(secs[sc].entries[i].flags, 'T')) &&
                titlesearch::matchesKey(secs[sc].entries[i].title, key)) n++;
    return n;
}
void findOpen(bool all, bool fromList) {
    if (!fromList) favOnly = testedOnly = false;                     // a search from the landing page: all titles (the star is per list)
    kbOpen("x", fromList ? LIST : homePage());
    kbSearch = true; kbFindAll = all; kbAskSsid = false;
    kbText = fromList ? findText : String("");          // Find on a list: the search it shows, to change
    kbFound = kbText.length() ? findCount(titlesearch::key(kbText.c_str()), all) : 0;
}
void findSubmit() {
    findText = kbText; findKey = titlesearch::key(kbText.c_str());
    if (findKey.empty()) { bool all = kbFindAll; findClear(); page = all ? homePage() : LIST; }
    else { findAll = kbFindAll; page = LIST; }
    rebuildVis();
    scroll = 0; vel = 0;
    dirty = true;
}

void kbSubmit() {
    if (kbSearch) { findSubmit(); return; }
    if (kbText.length() && (kbText[0] == ' ' || kbText[kbText.length() - 1] == ' ')) { showToast("No space at either end"); return; }
    if (kbDisk) { mdCreate(kbText); return; }
    if (kbName) { if (firstRun) frNameSubmit(kbText); else sysRenameSubmit(kbText); return; }
    if (kbFirstPass) {
        if (kbText.length() < 8 || kbText.length() > 63) { showToast("Password: 8 to 63 characters"); return; }
        frFinish(kbSsid, kbText);
        return;
    }
    if (kbAskSsid) {
        if (kbText.length() < 1 || kbText.length() > 32) { showToast("1 to 32 characters"); return; }
        kbSsid = kbText; kbText = ""; kbAskSsid = false; kbShow = true; kbShift = kbSymbols = false;
        dirty = true;
        return;
    }
    if (kbText.length() < 8 || kbText.length() > 63) { showToast("Password: 8 to 63 characters"); return; }
    wifiOp(String("wifi join ") + q(kbSsid) + " " + q(kbText), String("Join ") + kbSsid, "Joining...", "Joined", "Could not join");
}

bool wifiTap(int x, int y, bool release) {
    if (page == WKEY) {
        if (backHit().hit(x, y)) { page = kbBack; dirty = true; return true; }
        std::vector<Key> ks;
        buildKeys(ks);
        for (const Key &k : ks) {
            if (!k.r.hit(x, y)) continue;
            switch (k.id) {
            case K_CHAR: {
                size_t cap = kbDisk ? diskparse::DISK_NAME_MAX : kbName ? 20 : kbSearch ? 30 : kbAskSsid ? 32 : 63;
                if (kbText.length() < cap) kbText += k.c;
                if (kbShift && k.c >= 'A' && k.c <= 'Z') kbShift = false;          // shift is one-shot
                break;
            }
            case K_SHIFT:  kbShift = !kbShift; break;
            case K_BKSP:   if (kbText.length()) kbText.remove(kbText.length() - 1); break;
            case K_LAYER:  kbSymbols = !kbSymbols; kbShift = false; break;
            case K_SHOW:   kbShow = !kbShow; break;
            case K_OK:     kbSubmit(); break;
            }
            if (kbSearch && page == WKEY && k.id != K_OK) {
                std::string key = titlesearch::key(kbText.c_str());
                kbFound = key.empty() ? 0 : findCount(key, kbFindAll);
            }
            dirty = true;
            return true;
        }
        return false;
    }

    if (backHit().hit(x, y)) {
        if (firstRun) { page = FIRST; scroll = 0; }     // first-run WiFi step: back to the start (the Pico keeps its name)
        else if (page == WIFI) { page = MACHINE; scroll = 0; }
        else wifiOpen(WIFI);                            // from the scan list back to the saved networks
        dirty = true;
        return true;
    }

    PicoWifi w = picoWifiSnapshot();
    int bw = (W - 24) / 3;
    Rect a = {6, H - BAR + 4, bw, BAR - 8}, b = {12 + bw, H - BAR + 4, bw, BAR - 8}, c = {18 + 2 * bw, H - BAR + 4, bw, BAR - 8};
    bool inUse = w.haveStatus && w.status.connected && wsel == w.status.ssid.c_str();

    if (a.hit(x, y) || b.hit(x, y) || c.hit(x, y)) {
        dirty = true;
        if (page == WIFI) {
            if (a.hit(x, y)) {
                if (wsel.length()) wifiOp(String("wifi connect ") + q(wsel), String("Connect ") + wsel, "Connecting...", "Connected", "Could not connect");
                else wifiOp("wifi connect", "Connect the strongest saved network", "Connecting...", "Connected", "Could not connect");
            } else if (b.hit(x, y)) {
                if (!wsel.length()) return true;
                if (inUse) { showToast("That network is in use"); return true; }
                if (forgetArmedAt && millis() - forgetArmedAt < 4000) {
                    forgetArmedAt = 0;
                    wifiOp(String("wifi forget ") + q(wsel), String("Forget ") + wsel, "Forgetting...", "Forgotten", "Could not forget");
                } else {
                    forgetArmedAt = millis();
                    showToast("Tap Forget again to remove it");
                }
            } else wifiOpen(WSCAN);
        } else {                                        // WSCAN
            if (a.hit(x, y)) { wsel = ""; scroll = 0; wifiRefresh(true); }
            else if (b.hit(x, y)) {
                if (!wsel.length()) return true;
                const wifiparse::Found *hit = nullptr;
                for (const wifiparse::Found &f : w.found) if (wsel == f.ssid.c_str()) hit = &f;
                if (!hit) return true;
                if (firstRun &&!wifiparse::clearlyNotWpa2(hit->security)) kbOpen(wsel, WSCAN);  // the screen needs the password too
                else if (hit->saved) wifiOp(String("wifi connect ") + q(wsel), String("Connect ") + wsel, "Connecting...", "Connected", "Could not connect");
                else if (wifiparse::clearlyNotWpa2(hit->security)) showToast("Not a WPA2 network");
                else kbOpen(wsel, WSCAN);
            } else if (firstRun) frSkipWifi();
            else kbOpen("", WSCAN);
        }
        return true;
    }

    int n = wifiCount();
    if (y > wTop() && y < H - BAR) {                    // list rows select on release (they share the touch with scrolling)
        if (!release) return false;
        int i = (int)((y - wTop() + scroll) / WROW);
        if (i >= 0 && i < n) {
            wsel = page == WIFI ? String(w.saved[i].ssid.c_str()) : String(w.found[i].ssid.c_str());
            forgetArmedAt = 0;
            dirty = true;
            return true;
        }
    }
    return false;
}

// ---------- first-run setup ----------
// No /launcher/wifi.json on the card (docs/first-run-setup-design-2026-11-18.md): a new or an existing system, its
// Pico picked from a Bluetooth scan (unnamed Picos for a new one, named ones for an existing one), a name for a new
// one, the WiFi step (Skip allowed), then wifi.json is written and the normal pages start.
bool frNew = false;                     // "Set up a new system" was chosen
volatile bool frScanning = false;
std::vector<PicoAd> frScan;             // written by the scan task while frScanning, read here after
std::vector<PicoAd> frList;             // the Picos of the chosen group
String frSel;                           // the address picked in the list
PicoAd frPico;                          // the Pico being set up
volatile FetchState frInfo = FETCH_IDLE;  // what the Pico says: name, host, WiFi (read by a task)
String frInfoName, frInfoHost, frInfoSsid, frInfoIp, frInfoErr;
String frSsid, frPass;                  // the screen's network from the WiFi step ("" = skipped)
bool frSaving = false;                  // FDONE: waiting for frInfo, then wifi.json is written
String frSaveErr;

Rect frNewBtn() { return {20, H / 2 - 64, W - 40, 56}; }
Rect frOldBtn() { return {20, H / 2 + 8, W - 40, 56}; }
Rect frBarA() { return {6, H - BAR + 4, (W - 18) / 2, BAR - 8}; }
Rect frBarB() { return {12 + (W - 18) / 2, H - BAR + 4, (W - 18) / 2, BAR - 8}; }

// the Pico's rule: 1-20 letters, digits, spaces and -, at least one letter or digit
bool frNameOk(const String &s) {
    bool any = false;
    if (s.length() < 1 || s.length() > 20) return false;
    for (size_t i = 0; i < s.length(); i++) {
        char c = s[i];
        if (isalnum((unsigned char)c)) any = true;
        else if (c != ' ' && c != '-') return false;
    }
    return any;
}

// "Lounge Amiga" -> lounge-amiga, as the Pico makes it (used only if the Pico did not say)
String frSlug(const String &s) {
    String h;
    for (size_t i = 0; i < s.length(); i++) {
        char c = s[i];
        if (isalnum((unsigned char)c)) h += (char)tolower(c);
        else if (h.length() && h[h.length() - 1] != '-') h += '-';
    }
    while (h.length() && h[h.length() - 1] == '-') h.remove(h.length() - 1);
    return h;
}

void frScanTask(void *) {
    std::vector<PicoAd> v = bleLink.scanPicos(4);
    frScan = v;
    frScanning = false;
    vTaskDelete(nullptr);
}

void frStartScan() {
    if (frScanning) return;
    frSel = "";
    frList.clear();
    frScanning = true;
    if (xTaskCreatePinnedToCore(frScanTask, "frscan", 6144, nullptr, 1, nullptr, 0) != pdPASS) frScanning = false;
    dirty = true;
}

void frInfoTask(void *) {
    std::vector<String> l;
    String err, name, host, ssid, ip;
    bool ok = pico.command("name", l, err);
    if (ok)
        for (const String &s : l) {
            if (s.startsWith("name: ")) name = s.substring(6);
            else if (s.startsWith("host: ")) host = s.substring(6);
        }
    if (ok) ok = pico.command("wifi status", l, err);
    if (ok) {
        std::vector<std::string> v;
        for (const String &s : l) v.push_back(s.c_str());
        wifiparse::Status st = wifiparse::parseStatus(v);
        if (st.connected) { ssid = st.ssid.c_str(); ip = st.ip.c_str(); }
    }
    pico.close();
    if (name == "(none)") name = "";
    frInfoName = name; frInfoHost = host; frInfoSsid = ssid; frInfoIp = ip; frInfoErr = err;
    frInfo = ok ? FETCH_DONE : FETCH_FAILED;
    vTaskDelete(nullptr);
}

void frStartInfo() {
    if (frInfo == FETCH_BUSY) return;
    frInfo = FETCH_BUSY;
    if (xTaskCreatePinnedToCore(frInfoTask, "frinfo", 8192, nullptr, 2, nullptr, 0) != pdPASS) frInfo = FETCH_FAILED;
    dirty = true;
}

void frUse() {
    for (const PicoAd &a : frList) if (a.address == frSel) frPico = a;
    if (frPico.address != frSel) return;
    bleLink.setTarget(frPico.address);              // this Pico and no other from now on
    pico.setBleAddress(frPico.address);
    Serial.printf("setup: %s system, Pico %s '%s'\n", frNew ? "new" : "existing", frPico.address.c_str(), frPico.name.c_str());
    if (frNew) {
        kbOpen("", FSCAN);
        kbAskSsid = false;
        kbName = true;
    } else {
        page = FEXIST;
        frStartInfo();
    }
    dirty = true;
}

void frNameSubmit(const String &name) {
    if (!frNameOk(name)) { showToast("Letters, digits, spaces, -"); return; }
    if (!opStart(pico, {String("name \"") + name + "\""}, String("Name: ") + name, name, "Naming...", "Named", "Could not name")) {
        showToast("Busy, try again");
        return;
    }
    frOpActive = true;
}

void frFinish(const String &ssid, const String &pass) {
    frSsid = ssid;
    frPass = pass;
    frSaving = true;
    frSaveErr = "";
    page = FDONE;
    frStartInfo();                                  // the Pico's name, host and address as they are now
    dirty = true;
}

void frSkipWifi() { frFinish("", ""); }

void frSave() {
    WifiSetup s;
    s.ble = frPico.address;
    s.name = frInfoName.length() ? frInfoName : frPico.name;
    s.host = frInfoHost.length() ? frInfoHost : frSlug(s.name);
    s.pico = frInfoIp;
    s.ssid = frSsid;
    s.pass = frPass;
    String err;
    if (!wifiSaveSetup(s, err)) { frSaveErr = err; dirty = true; return; }
    firstRun = false;
    frPass = "";
    page = MACHINE;
    scroll = 0;
    showToast(String("Ready: ") + s.name);
}

// from uiTick: the scan, the name command and the Pico's answers as they finish
void frTick(PlayState ps) {
    static bool wasScanning;
    if (wasScanning && !frScanning) {
        frList.clear();
        for (const PicoAd &a : frScan) if (a.named != frNew) frList.push_back(a);
        Serial.printf("setup: %u Pico(s) seen, %u %s\n", (unsigned)frScan.size(), (unsigned)frList.size(), frNew ? "unnamed" : "named");
        dirty = true;
    }
    wasScanning = frScanning;

    static PlayState lastPs = PLAY_IDLE;
    if (frOpActive && lastPs != PLAY_IDLE && ps == PLAY_IDLE) {
        frOpActive = false;
        if (lastPs == PLAY_DONE) { kbName = false; kbText = ""; wifiOpen(WSCAN); }    // named: the WiFi step
        dirty = true;
    }
    lastPs = ps;

    static FetchState lastInfo = FETCH_IDLE;
    if (frInfo != lastInfo) {
        lastInfo = frInfo;
        if (page == FEXIST || page == FDONE) dirty = true;
        if (frSaving && page == FDONE && frInfo == FETCH_DONE) { frSaving = false; frSave(); }
        else if (frSaving && page == FDONE && frInfo == FETCH_FAILED) { frSaving = false; frSaveErr = "the Pico did not answer: " + frInfoErr; }
    }
}

void drawFirst() {
    cv->fillScreen(C_BG);
    text(8, 8, "SET UP THIS SCREEN", 2, C_ACCENT);
    wrapText(10, 36, "This screen is not set up yet. Is it for a new system (its Pico has no name yet), "
                     "or for one that is already set up?", 1, C_TEXT, W - 20, 0, H);
    button(frNewBtn(), "Set up a new system", 2, true);
    button(frOldBtn(), "Connect to an existing system", 2);
    text(10, H - 12, "The Pico must be on, and near the screen (Bluetooth).", 1, C_DIM);
}

void drawFscan() {
    cv->fillScreen(C_BG);
    drawWifiRows(frList.size(), [&](int i, const Rect &r) {
        const PicoAd &a = frList[i];
        bool sel = frSel == a.address;
        cv->fillRect(r.x, r.y, r.w, r.h - 1, sel ? C_BTN_DOWN : (i % 2 ? C_ROW_B : C_ROW_A));
        textFit(10, r.y + 7, a.name, 2, C_TEXT, W - 190);
        text(W - 170, r.y + 11, a.address + "  " + a.rssi + " dBm", 1, C_DIM);
    }, 0);
    cv->fillRect(0, HEADER, W, wTop() - HEADER, C_BG);
    if (frScanning) text(10, HEADER + 10, "Looking for Picos...", 2, C_DIM);
    else if (frList.empty()) {
        text(10, HEADER + 6, frNew ? "No new Pico found" : "No system found", 2, C_WARN);
        text(10, HEADER + 26, frNew ? "Is it on? An already named one is under 'existing'." : "Is its Pico on, and in range?", 1, C_DIM);
    } else {
        text(10, HEADER + 6, String(frList.size()) + " found", 2, C_TEXT);
        text(10, HEADER + 26, frNew ? "Tap the new Pico, then Use." : "Tap your system, then Use.", 1, C_DIM);
    }
    header(frNew ? "New system: its Pico" : "Existing system", frScanning ? "searching..." : "");
    cv->fillRect(0, H - BAR, W, BAR, C_BG);
    button(frBarA(), "Scan again", 2);
    if (frSel.length()) button(frBarB(), "Use", 2, true);
    else {
        Rect b = frBarB();
        cv->drawRoundRect(b.x, b.y, b.w, b.h, 6, C_DIM);
        text(b.x + (b.w - 36) / 2, b.y + (b.h - 16) / 2, "Use", 2, C_DIM);
    }
}

void drawFexist() {
    cv->fillScreen(C_BG);
    header(String("Join ") + frPico.name, "");
    cv->fillRect(0, H - BAR, W, BAR, C_BG);
    if (frInfo == FETCH_BUSY || frInfo == FETCH_IDLE) { text(10, HEADER + 20, "Asking the Pico...", 2, C_DIM); return; }
    if (frInfo == FETCH_FAILED) {
        text(10, HEADER + 20, "The Pico did not answer", 2, C_WARN);
        wrapText(10, HEADER + 48, frInfoErr, 1, C_DIM, W - 20, 0, H);
        button(frBarA(), "Try again", 2, true);
        return;
    }
    if (frInfoSsid.length()) {
        text(10, HEADER + 14, "The Pico is on the WiFi network", 1, C_DIM);
        textFit(10, HEADER + 30, frInfoSsid, 2, C_ACCENT, W - 20);
        wrapText(10, HEADER + 60, "This screen needs its password too, so new games added on the PC can reach it. "
                                  "Skip: Bluetooth only (no new games on this screen).", 1, C_TEXT, W - 20, 0, H);
        button(frBarA(), "Enter password", 2, true);
        button(frBarB(), "Skip", 2);
    } else {
        wrapText(10, HEADER + 20, "The Pico has no WiFi at the moment. This screen will use Bluetooth; its WiFi can be "
                                  "added later.", 1, C_TEXT, W - 20, 0, H);
        button(frBarA(), "Finish", 2, true);
    }
}

void drawFdone() {
    cv->fillScreen(C_BG);
    header("Setting up", "");
    cv->fillRect(0, H - BAR, W, BAR, C_BG);
    if (frSaveErr.length()) {
        text(10, HEADER + 20, "Could not finish", 2, C_WARN);
        wrapText(10, HEADER + 48, frSaveErr, 1, C_DIM, W - 20, 0, H);
        button(frBarA(), "Try again", 2, true);
    } else text(10, HEADER + 20, "Saving...", 2, C_DIM);
}

bool frTap(int x, int y, bool release) {
    switch (page) {
    case FIRST:
        if (frNewBtn().hit(x, y)) { frNew = true; page = FSCAN; frStartScan(); return true; }
        if (frOldBtn().hit(x, y)) { frNew = false; page = FSCAN; frStartScan(); return true; }
        return false;
    case FSCAN:
        if (backHit().hit(x, y)) { if (!frScanning) page = FIRST; dirty = true; return true; }
        if (frBarA().hit(x, y)) { frStartScan(); return true; }
        if (frBarB().hit(x, y)) { if (frSel.length() && !frScanning) frUse(); return true; }
        if (y > wTop() && y < H - BAR) {
            if (!release) return false;
            int i = (y - wTop()) / WROW;
            if (i >= 0 && i < (int)frList.size()) { frSel = frList[i].address; dirty = true; return true; }
        }
        return false;
    case FEXIST:
        if (backHit().hit(x, y)) { page = FSCAN; frStartScan(); return true; }
        if (frInfo == FETCH_FAILED && frBarA().hit(x, y)) { frStartInfo(); return true; }
        if (frInfo != FETCH_DONE) return false;
        if (frBarA().hit(x, y)) {
            if (frInfoSsid.length()) { kbOpen(frInfoSsid, FEXIST); kbAskSsid = false; kbFirstPass = true; }
            else frSkipWifi();
            dirty = true;
            return true;
        }
        if (frInfoSsid.length() && frBarB().hit(x, y)) { frSkipWifi(); return true; }
        return false;
    case FDONE:
        if (frSaveErr.length() && frBarA().hit(x, y)) { frSaving = true; frSaveErr = ""; frStartInfo(); return true; }
        return false;
    default:
        return false;
    }
}

// ---------- the System page: this screen's system, and Rename ----------
bool sysOpActive = false;               // the rename ('name') is running or its overlay is showing
Rect sysRenameBtn() { return {6, H - BAR + 4, (W - 18) / 2, BAR - 8}; }

void sysRenameSubmit(const String &name) {
    if (!frNameOk(name)) { showToast("Letters, digits, spaces, -"); return; }
    if (!pico.available()) { showToast("No link to the Pico"); return; }
    if (!opStart(pico, {String("name \"") + name + "\""}, String("Rename: ") + name, name, "Renaming...", "Renamed",
                 "Could not rename")) { showToast("Busy, try again"); return; }
    sysOpActive = true;
}

void sysTick(PlayState ps) {
    static PlayState lastPs = PLAY_IDLE;
    if (sysOpActive && lastPs != PLAY_IDLE && ps == PLAY_IDLE) {
        sysOpActive = false;
        if (lastPs == PLAY_DONE) {      // renamed: back to the page, and read the Pico again so wifi.json follows it
            kbName = false;
            kbText = "";
            page = SYSTEM;
            picoWifiFetch(pico, false);
        }
        dirty = true;
    }
    lastPs = ps;
    static String lastName, lastBle;     // the fetch noted a new name or Pico: show it
    if (page == SYSTEM && (wifiSystemName() != lastName || wifiSystemBle() != lastBle)) {
        lastName = wifiSystemName(); lastBle = wifiSystemBle(); dirty = true;
    }
}

void drawSystem() {
    cv->fillScreen(C_BG);
    header("System", "");
    String name = wifiSystemName(), host = wifiSystemHost(), ble = wifiSystemBle();
    int y = HEADER + 10;
    if (name.length()) textFit(10, y, name, 3, C_ACCENT, W - 20);
    else text(10, y, "Not named yet", 3, C_DIM);
    y += 36;
    auto row = [&](const char *label, const String &v) {
        text(10, y, label, 1, C_DIM);
        textFit(130, y, v, 1, C_TEXT, W - 140);
        y += 16;
    };
    row("Pico (Bluetooth)", ble.length() ? ble : String("not known yet (it is taken on the first contact)"));
    row("Pico on the network", (host.length() ? host : String("amiga-pico")) + ".local");
    row("This screen", String(host.length() ? host : String("amiga")) +
#if defined(BOARD_JC3248W535)
        "-screen-c.local"
#else
        "-screen-r.local"
#endif
    );
    row("Link to the Pico", pico.linkUsed().length() ? pico.linkUsed() : String("none yet"));
    wrapText(10, y + 6, "Rename changes the name on the Pico; every screen of this system takes it the next time it "
                        "reads the Pico.", 1, C_DIM, W - 20, 0, H);
    cv->fillRect(0, H - BAR, W, BAR, C_BG);
    button(sysRenameBtn(), "Rename", 2, true);
}

bool sysTap(int x, int y, bool release) {
    (void)release;
    if (backHit().hit(x, y)) { page = MACHINE; dirty = true; return true; }
    if (sysRenameBtn().hit(x, y)) {
        if (!pico.available()) { showToast("No link to the Pico"); return true; }
        kbOpen("", SYSTEM);
        kbAskSsid = false;
        kbName = true;
        kbText = wifiSystemName();
        dirty = true;
        return true;
    }
    return false;
}

// ---------- controllers: what the Pico has connected (Bluetooth and USB), battery, scan, disconnect ----------
// Read with `bt list` in the background (picopads.cpp), every few seconds while the page is open; scan and
// disconnect go through the progress overlay like the WiFi changes.
// ---------- My disks: named floppies on the Pico's card (Saved/<name>.adf), to save to while a game runs ----------
// The Pico's folder is the list (`ls Saved` each time the page opens and after every change) and `drives` says what is
// in each drive, so both screens and the Pico always agree; nothing is kept on this screen. DF0/DF1 at the top, tap a
// disk to put it in that drive with writing enabled, New disk makes a formatted, empty one and puts it in. From a game's
// Disks page, back returns there, where tapping the game's disk puts it back and write-protects the drives again.
// Same page as the 10" screen (esp32p4/main/ui.cpp).
constexpr int MROW = 36;
constexpr int MCAP = 22;                                // the "DF0 now:" line above the bottom bar
int mTop() { return HEADER + 26; }
float mdScroll = 0;
Page mdBack = LANDING;
bool mdOpActive = false;                                // a My disks change is running or its overlay is showing

float mdMax() { return max(0.0f, (float)picoDisksSnapshot().list.names.size() * MROW - (H - BAR - MCAP - mTop())); }

// What the Pico says is in the drives wins over what this screen remembers (a restart, the other screen, the OSD).
void syncDrives(const diskparse::Drives &d) {
    for (int i = 0; i < 4; i++) {
        String p = i < (int)d.paths.size() ? String(d.paths[i].c_str()) : String("");
        if (p == drives[i].path && drives[i].desc != "unknown") continue;
        DriveState fresh;
        fresh.path = p;
        if (!p.length()) {
            fresh.desc = "empty";
        } else {
            std::string n = diskparse::savedName(p.c_str());
            fresh.disk = -3;
            fresh.desc = n.empty() ? p.substring(p.lastIndexOf('/') + 1) : String("my disk \"") + n.c_str() + "\"";
        }
        drives[i] = fresh;
    }
}

void mdOpen(Page back, bool plan = false) {
    page = MYDISKS;
    mdBack = back;
    mdPlan = plan;
    mdScroll = 0;
    dirty = true;
    picoDisksFetch(pico);
}

bool mdBusy() {
    if (!pico.available()) { showToast("No link to the Pico"); return true; }
    if (picoDisksState() == FETCH_BUSY || picoWifiState() == FETCH_BUSY || picoPadsState() == FETCH_BUSY) {
        showToast("Busy, try again");
        return true;
    }
    return false;
}

// Put a saved disk (made first if create) into drive d with writing enabled.
bool mdInsert(int d, const String &name, bool create) {
    if (mdBusy()) return false;
    if (!savedDiskStart(pico, d, name, create)) { showToast("Already busy"); return false; }
    DriveState fresh;
    fresh.path = diskparse::path(name.c_str()).c_str();
    fresh.disk = -3;
    fresh.desc = String("my disk \"") + name + "\"";
    drives[d] = fresh;
    writeEnabled = true;
    mdOpActive = true;
    return true;
}

void mdCreate(const String &name) {
    std::string why = diskparse::nameProblem(name.c_str());
    if (!why.empty()) { showToast(why.c_str()); return; }
    for (const std::string &n : picoDisksSnapshot().list.names)
        if (strcasecmp(n.c_str(), name.c_str()) == 0) { showToast("There is already a disk called that"); return; }
    mdInsert(dfSel, name, true);
}

void drawMyDisks() {
    cv->fillScreen(C_BG);
    PicoDisks p = picoDisksSnapshot();
    FetchState fs = picoDisksState();
    const std::vector<std::string> &names = p.list.names;
    int nd = dfCount();
    if (dfSel >= nd) dfSel = 0;
    std::vector<Slot> plan = mdPlan ? planNow() : std::vector<Slot>();
    for (int i = 0; i < (int)names.size(); i++) {
        int y = mTop() + i * MROW - (int)mdScroll;
        if (y + MROW <= mTop() || y >= H - BAR - MCAP) continue;
        String path = diskparse::path(names[i]).c_str();
        int at = -1;                                    // the drive it is in (or planned for)
        for (int d = 0; d < nd; d++)
            if (mdPlan ? plan[d].disk == -2 && plan[d].my == names[i].c_str() : drives[d].path == path) { if (at < 0 || d == dfSel) at = d; }
        bool here = at == dfSel;
        cv->fillRect(0, y, W, MROW - 1, here ? C_BTN_DOWN : (i % 2 ? C_ROW_B : C_ROW_A));
        textFit(10, y + (MROW - 16) / 2, names[i].c_str(), 2, C_TEXT, W - 110);
        if (at >= 0) text(W - 90, y + (MROW - 8) / 2, String("in DF") + at, 1, C_ACCENT);
    }
    cv->fillRect(0, HEADER, W, mTop() - HEADER, C_BG);
    String df = String("DF") + dfSel;
    if (!p.have)
        textFit(10, HEADER + 8, fs == FETCH_FAILED ? String("Cannot read: ") + p.error : String("Reading the disks..."), 1,
                fs == FETCH_FAILED ? C_WARN : C_DIM, W - 20);
    else if (names.empty())
        textFit(10, HEADER + 8, mdPlan ? String("No disks yet: make one from Disks on the main screen.")
                                       : String("No disks yet. New disk makes a formatted, empty one in ") + df + ".", 1, C_DIM, W - 20);
    else
        textFit(10, HEADER + 8, (mdPlan ? String("Tap a disk: Play puts it in ") + df + " (writing on)"
                                        : String("Tap a disk to put it in ") + df + " (writing is turned on)") +
                                    (p.list.more ? ". More on the card than shown." : ""), 1, C_DIM, W - 20);
    cv->fillRect(0, H - BAR - MCAP, W, MCAP, C_BG);
    if (mdPlan)
        textFit(8, H - BAR - MCAP + 7, String("Play puts in ") + df + ": " + slotDesc(plan[dfSel]), 1, C_DIM, W - 16);
    else
        textFit(8, H - BAR - MCAP + 7, df + " now: " + drives[dfSel].desc + (writeEnabled ? "   writing enabled" : "   write-protected"), 1,
                C_DIM, W - 16);
    button(ejectRect(), (String(mdPlan ? "Empty " : "Eject ") + df).c_str(), 2);
    if (!mdPlan) button(blankRect(), (String("New disk in ") + df + "...").c_str(), 2);
    header(fs == FETCH_BUSY ? "My disks (reading...)" : "My disks", "");
    for (int d = 0; d < nd; d++)
        button(dfDraw(d), (String("DF") + d).c_str(), 1, d == dfSel);
}

// A planned drive changed (a disk index, -1 empty, -2 one of My disks): one taken from another drive swaps places.
void planSet(int disk, const String &my) {
    std::vector<Slot> p = planNow();
    Slot sl; sl.disk = disk; sl.my = my;
    if (p[dfSel] == sl) return;
    if (disk != -1)
        for (int d = 0; d < (int)p.size(); d++) if (d != dfSel && p[d] == sl) p[d] = p[dfSel];
    p[dfSel] = sl;
    saveDrives(det.drivesOwn, p);
}

bool mdTap(int x, int y, bool release) {
    if (backHit().hit(x, y)) { page = mdBack; dirty = true; return true; }
    for (int d = 0; d < dfCount(); d++)
        if (dfHit(d).hit(x, y)) { dfSel = d; dirty = true; return true; }
    if (mdPlan) {                                       // planning: nothing goes in now
        if (ejectRect().hit(x, y)) { planSet(-1, ""); dirty = true; return true; }
        if (y > mTop() && y < H - BAR - MCAP) {
            if (!release) return false;
            PicoDisks p = picoDisksSnapshot();
            int i = (int)((y - mTop() + mdScroll) / MROW);
            if (i < 0 || i >= (int)p.list.names.size()) return false;
            planSet(-2, p.list.names[i].c_str());
            page = mdBack;                              // back to the Disks page, the plan shown
            dirty = true;
            return true;
        }
        return false;
    }
    if (ejectRect().hit(x, y)) {
        if (!mdBusy() && ejectStart(pico, dfSel)) {
            DriveState empty;
            empty.desc = "empty";
            drives[dfSel] = empty;
            mdOpActive = true;
        }
        dirty = true;
        return true;
    }
    if (blankRect().hit(x, y)) {
        if (!mdBusy()) {
            kbOpen("", MYDISKS);
            kbAskSsid = false;
            kbDisk = true;
        }
        dirty = true;
        return true;
    }
    if (y > mTop() && y < H - BAR - MCAP) {             // rows act on release (they share the touch with scrolling)
        if (!release) return false;
        PicoDisks p = picoDisksSnapshot();
        int i = (int)((y - mTop() + mdScroll) / MROW);
        if (i < 0 || i >= (int)p.list.names.size()) return false;
        String n = p.list.names[i].c_str();
        String path = diskparse::path(p.list.names[i]).c_str();
        int other = -1;
        for (int d = 0; d < 4; d++) if (d != dfSel && drives[d].path == path) other = d;
        if (other >= 0)                                 // never one image in two drives
            showToast(String("\"") + n + "\" is in DF" + other + ": eject it there");
        else if (drives[dfSel].path == path && writeEnabled)
            showToast(String("\"") + n + "\" is already in DF" + dfSel);
        else
            mdInsert(dfSel, n, false);
        dirty = true;
        return true;
    }
    return false;
}

constexpr int PROW = 44;                                // two lines a controller
int pTop() { return HEADER + 30; }
String psel;                                            // the selected controller's id ("b0", "u3")
uint32_t discArmedAt = 0;                               // Disconnect needs a second tap within a few seconds
bool padsOpActive = false;
uint32_t padsNextFetch = 0;

void padsRefresh() {
    PicoPads p = picoPadsSnapshot();
    if (picoPadsFetch(pico)) padsNextFetch = millis() + (p.list.scanning ? 1500 : 3000);
}

void padsOpen() {
    page = PADS;
    scroll = 0; flingV = 0;
    psel = "";
    discArmedAt = 0;
    dirty = true;
    padsRefresh();
}

bool padsOp(const String &cmd, const String &subject, const char *run, const char *ok, const char *fail) {
    if (!pico.available()) { showToast("No link to the Pico"); return false; }
    if (picoPadsState() == FETCH_BUSY || picoWifiState() == FETCH_BUSY) { showToast("Busy, try again"); return false; }
    if (!opStart(pico, {cmd}, subject, subject, run, ok, fail, 8000)) { showToast("Already busy"); return false; }
    padsOpActive = true;
    return true;
}

void drawBattery(int x, int y, int pct, int power) {
    const int w = 60, h = 14;
    cv->drawRect(x, y, w, h, C_TEXT);
    cv->fillRect(x + w, y + 4, 3, h - 8, C_TEXT);       // the battery's knob
    uint16_t c = pct > 50 ? C_BTN_DOWN : pct > 20 ? C_ACCENT : C_WARN;
    cv->fillRect(x + 2, y + 2, (w - 4) * constrain(pct, 0, 100) / 100, h - 4, c);
    text(x + w + 8, y + 3, String(pct) + "%", 1, C_TEXT);
    if (power) text(x, y + 19, power == 1 ? "charging" : "full, on the cable", 1, C_ACCENT);
}

void drawPads() {
    cv->fillScreen(C_BG);
    PicoPads p = picoPadsSnapshot();
    FetchState fs = picoPadsState();
    const std::vector<padparse::Pad> &v = p.list.pads;
    for (int i = 0; i < (int)v.size(); i++) {
        int y = pTop() + i * PROW - (int)scroll;
        if (y + PROW <= pTop() || y >= H - BAR) continue;
        const padparse::Pad &d = v[i];
        bool sel = psel == d.id.c_str();
        cv->fillRect(0, y, W, PROW - 1, sel ? C_BTN_DOWN : (i % 2 ? C_ROW_B : C_ROW_A));
        textFit(10, y + 5, d.name.c_str(), 2, C_TEXT, W - 190);
        String sub = String(d.bluetooth ? "Bluetooth  " : "USB cable  ") + d.address.c_str() + (d.connected ? "" : "  connecting...");
        text(10, y + 27, sub, 1, d.connected ? C_DIM : C_ACCENT);
        if (d.battery >= 0) drawBattery(W - 170, y + 8, d.battery, d.power);
    }
    cv->fillRect(0, HEADER, W, pTop() - HEADER, C_BG);
    if (!p.have) textFit(10, HEADER + 8, fs == FETCH_FAILED ? String("Cannot read: ") + p.error : String("Reading the controllers..."), 1,
                         fs == FETCH_FAILED ? C_WARN : C_DIM, W - 20);
    else if (p.list.scanning) text(10, HEADER + 8, "Searching: put the controller in pairing mode", 1, C_ACCENT);
    else if (v.empty()) text(10, HEADER + 8, "Nothing connected. Pairing: hold Share + PS, then Scan", 1, C_DIM);
    else text(10, HEADER + 8, "Pair a new one: hold Share + PS (double flash), then Scan", 1, C_DIM);
    header("Controllers", fs == FETCH_BUSY ? "reading..." : String(v.size()) + " connected");
    bool canDisc = psel.length() && psel[0] == 'b';
    drawWifiBar("Scan", "Disconnect", "Refresh", canDisc);
}

bool padsTap(int x, int y, bool release) {
    if (backHit().hit(x, y)) { page = MACHINE; scroll = 0; dirty = true; return true; }
    int bw = (W - 24) / 3;
    Rect a = {6, H - BAR + 4, bw, BAR - 8}, b = {12 + bw, H - BAR + 4, bw, BAR - 8}, c = {18 + 2 * bw, H - BAR + 4, bw, BAR - 8};
    if (a.hit(x, y)) {
        padsOp("bt scan", "Scan for a controller", "Starting the search...", "Searching for 10 s", "Could not start the search");
        dirty = true;
        return true;
    }
    if (b.hit(x, y)) {
        dirty = true;
        if (!psel.length()) return true;
        if (psel[0] == 'u') { showToast("A USB controller: unplug its cable"); return true; }
        if (discArmedAt && millis() - discArmedAt < 4000) {
            discArmedAt = 0;
            padsOp(String("bt disconnect ") + psel, "Disconnect the controller", "Disconnecting...", "Disconnected", "Could not disconnect");
        } else {
            discArmedAt = millis();
            showToast("Tap Disconnect again");
        }
        return true;
    }
    if (c.hit(x, y)) { padsRefresh(); dirty = true; return true; }
    PicoPads p = picoPadsSnapshot();
    if (y > pTop() && y < H - BAR) {                    // rows select on release (they share the touch with scrolling)
        if (!release) return false;
        int i = (int)((y - pTop() + scroll) / PROW);
        if (i >= 0 && i < (int)p.list.pads.size()) {
            psel = p.list.pads[i].id.c_str();
            discArmedAt = 0;
            dirty = true;
            return true;
        }
    }
    return false;
}

float pMax() { return max(0.0f, (float)picoPadsSnapshot().list.pads.size() * PROW - (H - BAR - pTop())); }

// Per-game machine picks live in /launcher/overrides.json on the card; only real exceptions are kept.
void saveOverrides() {
    String out;
    serializeJson(overrides, out);
    TouchBusGuard g;
    SD.remove("/launcher/overrides.tmp");
    File f = SD.open("/launcher/overrides.tmp", FILE_WRITE);
    if (!f) return;
    f.print(out);
    f.close();
    SD.remove("/launcher/overrides.json");
    SD.rename("/launcher/overrides.tmp", "/launcher/overrides.json");
}

void cycleProfile() {
    int n;
    const char *const *names = profileNames(n);
    if (!n) { showToast("No machines defined in the title list"); return; }
    int idx = 0;
    for (int i = 0; i < n; i++) if (det.profile == names[i]) idx = i;
    det.profile = names[(idx + 1) % n];
    if (det.profile == det.defProfile) overrides.remove(det.key);
    else overrides[det.key] = det.profile;
    saveOverrides();
    if (libsyncActive()) {          // into the title list on the Pico, for every device (libsync.cpp)
        const Entry &e = secs[cur].entries[det.entry];
        libsyncSetMachine(secs[cur].dir, e.id, e.folder, det.profile == det.defProfile ? String("") : det.profile);
    }
}

void startPlay() {
    if (det.unsupported.length()) return;
    if (!canPlay()) { showToast(det.whdCmds.empty() ? "No disks to play" : "Use Play WHDLoad"); return; }
    if (!pico.available()) { showToast("No link to the Pico"); return; }
    if (picoWifiState() == FETCH_BUSY) { showToast("Busy, try again"); return; }
    PlayRequest r;
    r.title = det.title; r.profile = det.profile; r.disks = det.diskPaths; r.hdd = det.hdd; r.options = det.options;
    r.padmap = String(secs[cur].dir) + "/" + secs[cur].entries[det.entry].id;     // e.g. games/1583
    // the drives and what goes in each: the title's plan (its own, else disk k in DF(k)); one of My disks: writing on
    std::vector<Slot> plan = planNow();
    r.drives = plan.size();
    for (const Slot &sl : plan) {
        r.mounts.push_back(sl.disk == -2 ? String(diskparse::path(sl.my.c_str()).c_str())
                           : sl.disk >= 0 ? det.diskPaths[sl.disk] : String(""));
        if (sl.disk == -2) r.writable = true;
    }
    if (playStart(pico, r)) {
        for (int d = 0; d < 4; d++) {                   // so a refresh from the Pico keeps this
            Slot sl = d < (int)plan.size() ? plan[d] : Slot();
            drives[d].sec = sl.disk >= 0 ? cur : -1;
            drives[d].entry = sl.disk >= 0 ? det.entry : -1;
            drives[d].disk = sl.disk >= 0 ? sl.disk : sl.disk == -2 ? -3 : -1;
            drives[d].path = d < (int)r.mounts.size() ? r.mounts[d] : String("");
            drives[d].desc = sl.disk >= 0 ? det.title + ": disk " + det.diskLabels[sl.disk] : slotDesc(sl);
        }
        writeEnabled = r.writable;                      // a launch restores write protection (not for one of My disks)
    }
    else showToast("Already starting something");
}

// The title page's update floppy marker: read when the page opens (as soon as the Pico is free) and every 5 s after
// sending, for 3 minutes; the page redraws when it changes.
void whdUpdTick() {
    static FetchState lastFs = FETCH_IDLE;
    FetchState fs = picoWhdDoneState();
    if (fs != lastFs) {
        lastFs = fs;
        PicoWhdDone u = picoWhdDoneSnapshot();
        if (fs == FETCH_DONE && det.whdUpdAdf.length() && u.adf == det.whdUpdAdf) {
            if (u.state != det.whdUpdState && page == DETAIL) dirty = true;
            if (u.state == 1) {                         // the Amiga has it: recorded in the list, the button goes
                det.whdUpdJust = false;
                det.whdWatchUntil = 0;
                if (page == DETAIL && libsyncActive()) {     // into the title list, so no device offers it again
                    const Entry &e = secs[cur].entries[det.entry];
                    libsyncWhdDone(secs[cur].dir, e.id, e.folder);
                    det.whdUpdAdf = "";                      // no "Update again": the list now says updated
                    dirty = true;
                }
            }
            if (u.state >= 0 || !det.whdUpdJust) det.whdUpdState = u.state;
        }
    }
    if (page != DETAIL || !det.whdUpdAdf.length() || !det.whdCheckAt || (int32_t)(millis() - det.whdCheckAt) < 0 ||
        !pico.available())
        return;
    if (!picoWhdDoneFetch(pico, det.whdUpdAdf)) {   // busy (a Play, another read): try again shortly
        det.whdCheckAt = millis() + 1000;
        return;
    }
    det.whdCheckAt = det.whdWatchUntil && (int32_t)(det.whdWatchUntil - millis()) > 0 ? millis() + 5000 : 0;
}

// A newer WHDLoad slave: the hard-disk Workbench with the game's update floppy in DF0 (made on the PC,
// tools/build_whdupdate_disks.py). User-Startup runs it (volume WHDLAUNCH): it keeps the old slave as .old, copies the new
// one into the game's drawer and starts the game. Only commands every Pico has.
void startWhdUpdate() {
    if (!det.whdUpdAdf.length()) return;
    if (!pico.available()) { showToast("No link to the Pico"); return; }
    if (picoWifiState() == FETCH_BUSY) { showToast("Busy, try again"); return; }
    PlayRequest r;
    r.title = det.title + " (slave update)";
    r.profile = det.whdProfile; r.options = det.whdOptions; r.hdd = det.whdHdd;
    r.disks = {det.whdUpdAdf};
    // writable (P 0): the Amiga writes "done" on the floppy when the copy worked (docs/whdupdate-done-2026-12-03.md)
    r.options.push_back({'P', 0});
    r.padmap = String(secs[cur].dir) + "/" + secs[cur].entries[det.entry].id;
    r.save = false;                 // a one-off job: a power-on must not run it again
    if (playStart(pico, r)) {
        for (int d = 0; d < 4; d++) {
            drives[d].sec = drives[d].entry = drives[d].disk = -1;
            drives[d].path = d ? "" : det.whdUpdAdf;
            drives[d].desc = d ? String("empty") : String("WHDLoad update disk");
        }
        writeEnabled = false;
        if (!det.whdUpdDone) markWhdUpdated(det.key);
        det.whdUpdDone = true;          // the button stays ("Update again"): Play before the update has run would lose it
        det.whdUpdJust = true;
        det.whdUpdState = 0;
        det.whdWatchUntil = millis() + 180000;   // look at the floppy every 5 s for 3 minutes, until the Amiga marks it done
        det.whdCheckAt = millis() + 5000;
        dirty = true;
    }
    else showToast("Already starting something");
}

// The game's WHDLoad version: the hard-disk Workbench's machine and disks, the launch floppy in DF0 with this game's
// start line, written by the Pico (whd) while the Amiga is held in reset and before the floppy is mounted.
void startPlayWhd() {
    if (det.whdCmds.empty()) return;
    if (!pico.available()) { showToast("No link to the Pico"); return; }
    if (picoWifiState() == FETCH_BUSY) { showToast("Busy, try again"); return; }
    PlayRequest r;
    r.title = det.title + " (WHDLoad)";
    r.profile = det.whdProfile; r.options = det.whdOptions; r.hdd = det.whdHdd;
    r.disks = {det.whdAdf};
    r.prep = {"eject 0", det.whdCmds[det.whdSel]};
    r.padmap = String(secs[cur].dir) + "/" + secs[cur].entries[det.entry].id;     // the game's own pad mapping
    if (playStart(pico, r)) {
        for (int d = 0; d < 4; d++) {
            drives[d].sec = drives[d].entry = drives[d].disk = -1;
            drives[d].path = d ? "" : det.whdAdf;
            drives[d].desc = d ? String("empty") : String("WHDLoad launch disk");
        }
        writeEnabled = false;
    }
    else showToast("Already starting something");
}

// ---------- Controls: a title's pad mapping (docs/pad-key-mapping-design-2026-11-28.md) ----------
// The 10" screen's page (esp32p4/main/ui.cpp) at 480 wide: Port 2 / Port 1 tabs, the pad's inputs with what each
// does; tap one, then a joystick action or a key. The 10" picker shows the whole Amiga keyboard at once; here that
// would be 22 px a key, so the keys sit on three tabs (A-Z 0-9, Special, Keypad) beside the joystick actions, at about
// the WiFi keyboard's size. Each choice goes straight to the Pico (`padmap set|clear <title> ...`), which keeps the
// mapping on its card and makes it live at once when the title is the running game; the page then reads it back.
struct PadInput { const char *id, *label, *def, *stickLabel; };
const PadInput PAD_INPUTS[] = {
    {"up", "Up", "joystick up", "D-pad up"},          {"down", "Down", "joystick down", "D-pad down"},
    {"left", "Left", "joystick left", "D-pad left"},  {"right", "Right", "joystick right", "D-pad right"},
    {"lup", "Stick up", "joystick up", nullptr},      {"ldown", "Stick down", "joystick down", nullptr},
    {"lleft", "Stick left", "joystick left", nullptr}, {"lright", "Stick right", "joystick right", nullptr},
    {"cross", "Cross (X)", "fire", nullptr},          {"circle", "Circle (O)", "fire 2", nullptr},
    {"square", "Square", "nothing", nullptr},         {"triangle", "Triangle", "nothing", nullptr},
    {"l1", "L1", "mouse left button", nullptr},       {"r1", "R1", "mouse right button", nullptr},
    {"l2", "L2", "nothing", nullptr},                 {"r2", "R2", "nothing", nullptr},
    {"l3", "L3 (stick)", "nothing", nullptr},         {"r3", "R3 (stick)", "nothing", nullptr},
    {"share", "Share", "nothing", nullptr}};
constexpr int NPAD = sizeof PAD_INPUTS / sizeof PAD_INPUTS[0];
bool isStickInput(int i) { return i >= 4 && i < 8; }
// the inputs this Pico has, in page order (indexes into PAD_INPUTS)
std::vector<int> ctlInputs(const PicoPadmap &m) {
    std::vector<int> v;
    for (int i = 0; i < NPAD; i++)
        if (m.stick || !isStickInput(i)) v.push_back(i);
    return v;
}
const char *padLabel(const PicoPadmap &m, int i) {
    return m.stick && PAD_INPUTS[i].stickLabel ? PAD_INPUTS[i].stickLabel : PAD_INPUTS[i].label;
}
const char *const JOY_IDS[] = {"up", "down", "left", "right", "fire", "fire2"};
const char *const JOY_NAMES[] = {"Joy up", "Joy down", "Joy left", "Joy right", "Fire", "Fire 2"};

// The picker's keys (usage codes as a USB keyboard sends them; the core: End = Help, Home/PageUp = keypad ( and ),
// the GUI keys = the Amiga keys), as the web launcher offers them.
struct PKey { uint8_t usage; const char *label; bool pad; };
const PKey KEYS_AZ[] = {
    {0x1e, "1"}, {0x1f, "2"}, {0x20, "3"}, {0x21, "4"}, {0x22, "5"}, {0x23, "6"}, {0x24, "7"}, {0x25, "8"}, {0x26, "9"},
    {0x27, "0"},
    {0x14, "Q"}, {0x1a, "W"}, {0x08, "E"}, {0x15, "R"}, {0x17, "T"}, {0x1c, "Y"}, {0x18, "U"}, {0x0c, "I"}, {0x12, "O"},
    {0x13, "P"},
    {0x04, "A"}, {0x16, "S"}, {0x07, "D"}, {0x09, "F"}, {0x0a, "G"}, {0x0b, "H"}, {0x0d, "J"}, {0x0e, "K"}, {0x0f, "L"},
    {0x1d, "Z"}, {0x1b, "X"}, {0x06, "C"}, {0x19, "V"}, {0x05, "B"}, {0x11, "N"}, {0x10, "M"}};
const int AZ_ROWS[] = {10, 10, 9, 7};                   // a keyboard's rows, each centred
const PKey KEYS_SPECIAL[] = {
    {0x29, "Esc"}, {0x3a, "F1"}, {0x3b, "F2"}, {0x3c, "F3"}, {0x3d, "F4"}, {0x3e, "F5"},
    {0x3f, "F6"}, {0x40, "F7"}, {0x41, "F8"}, {0x42, "F9"}, {0x43, "F10"}, {0x4c, "Del"},
    {0x4d, "Help"}, {0x2b, "Tab"}, {0x28, "Return"}, {0x2c, "Space"}, {0x2a, "Bksp"}, {0x39, "Caps"},
    {0xe0, "Ctrl"}, {0xe1, "Shift L"}, {0xe5, "Shift R"}, {0xe2, "Alt L"}, {0xe6, "Alt R"}, {0xe3, "Amiga L"},
    {0xe7, "Amiga R"}, {0x35, "`"}, {0x2d, "-"}, {0x2e, "="}, {0x31, "\\"}, {0x2f, "["},
    {0x30, "]"}, {0x33, ";"}, {0x34, "'"}, {0x36, ","}, {0x37, "."}, {0x38, "/"}};
const PKey KEYS_PAD[] = {
    {0x5f, "7", true}, {0x60, "8", true}, {0x61, "9", true}, {0x4a, "(", true}, {0x4b, ")", true}, {0x54, "/", true},
    {0x5c, "4", true}, {0x5d, "5", true}, {0x5e, "6", true}, {0x55, "*", true}, {0x56, "-", true}, {0x57, "+", true},
    {0x59, "1", true}, {0x5a, "2", true}, {0x5b, "3", true}, {0x62, "0", true}, {0x63, ".", true}, {0x58, "Enter", true},
    {0x50, "Left"}, {0x52, "Up"}, {0x51, "Down"}, {0x4f, "Right"}};

// The Acorns' keyboards (AcornPads.kt): letters and digits as above, the rest where each core has it. Controls for an Acorn
// title are in its record, not on the Pico: per controller instead of per port, and Play sends them.
const PKey KEYS_BBC[] = {
    {0x29, "Escape"}, {0x2b, "Tab"}, {0x39, "Caps Lk"}, {0xe0, "Ctrl"}, {0xe2, "Shift Lk"}, {0xe1, "Shift"},
    {0x28, "Return"}, {0x2a, "Delete"}, {0x4d, "Copy"}, {0x2c, "Space"}, {0x50, "Left"}, {0x4f, "Right"},
    {0x52, "Up"}, {0x51, "Down"}, {0x2d, "-"}, {0x2e, "^"}, {0x64, "\\"}, {0x35, "@"},
    {0x2f, "["}, {0x31, "_"}, {0x33, ";"}, {0x34, ":"}, {0x30, "]"}, {0x36, ","}, {0x37, "."}, {0x38, "/"}};
const PKey KEYS_BBC_F[] = {{0x43, "f0"}, {0x3a, "f1"}, {0x3b, "f2"}, {0x3c, "f3"}, {0x3d, "f4"},
                           {0x3e, "f5"}, {0x3f, "f6"}, {0x40, "f7"}, {0x41, "f8"}, {0x42, "f9"}};
const PKey KEYS_ELECTRON[] = {
    {0x29, "Escape"}, {0x39, "Caps/Fn"}, {0xe0, "Ctrl"}, {0xe1, "Shift"}, {0x28, "Return"}, {0x2a, "Delete"},
    {0x4d, "Copy"}, {0x2c, "Space"}, {0x50, "Left"}, {0x4f, "Right"}, {0x52, "Up"}, {0x51, "Down"},
    {0x2d, "-"}, {0x33, ";"}, {0x34, ":"}, {0x36, ","}, {0x37, "."}, {0x38, "/"}};
const PKey KEYS_ATOM[] = {
    {0x29, "Esc"}, {0xe0, "Ctrl"}, {0x39, "Lock"}, {0xe1, "Shift"}, {0xe2, "Rept"}, {0x28, "Return"},
    {0x2a, "Delete"}, {0x4d, "Copy"}, {0x2c, "Space"}, {0x4f, "<>"}, {0x52, "^v"}, {0x2d, "-"},
    {0x34, ":"}, {0x2b, "^"}, {0x2e, "@"}, {0x31, "\\"}, {0x33, ";"}, {0x2f, "["}, {0x30, "]"}, {0x36, ","}, {0x37, "."}, {0x38, "/"}};
#define KEYSET(k) (n = sizeof k / sizeof k[0], k)
bool ctlAcorn = false;                                  // the Controls page shows an Acorn title's
std::string ctlMachine;                                 // and the machine whose keys it offers
// the picker's keys on tab 1-3 (n 0: no such tab on this machine)
const PKey *cpKeys(int tab, int &n) {
    n = 0;
    if (tab == 1) return KEYSET(KEYS_AZ);
    if (!ctlAcorn) return tab == 2 ? KEYSET(KEYS_SPECIAL) : KEYSET(KEYS_PAD);
    bool bbc = ctlMachine == "beeb" || ctlMachine == "master";
    if (tab == 2) return bbc ? KEYSET(KEYS_BBC) : ctlMachine == "atom" ? KEYSET(KEYS_ATOM) : KEYSET(KEYS_ELECTRON);
    return bbc ? KEYSET(KEYS_BBC_F) : nullptr;
}

String ctlTitle, ctlGame;                               // "games/1583" and the game's name
int ctlPort = 2, ctlSel = -1;                           // the tab, and the input being picked for (index into PAD_INPUTS)
int cpTab = 0;                                          // the picker's tab: 0 joystick, 1 A-Z 0-9, 2 special, 3 keypad
uint32_t ctlClearArmedAt = 0;

// A target as the page shows it: a joystick action, or the key's name (the web launcher's names).
String keyName(const String &v) {
    for (int i = 0; i < 6; i++)
        if (v == JOY_IDS[i]) return JOY_NAMES[i];
    unsigned u = strtoul(v.c_str(), nullptr, 16);
    if (ctlAcorn) {
        for (int t = 1; t < 4; t++) {
            int n;
            const PKey *k = cpKeys(t, n);
            for (int i = 0; i < n; i++) if (k[i].usage == u) return String("key ") + k[i].label;
        }
        return "key " + v + ", not on this machine";
    }
    if (u >= 0x04 && u <= 0x1d) return String("key ") + (char)('A' + u - 0x04);
    if (u >= 0x1e && u <= 0x27) return String("key ") + "1234567890"[u - 0x1e];
    if (u >= 0x3a && u <= 0x43) return "key F" + String(u - 0x39);
    if (u >= 0x59 && u <= 0x61) return "key Pad " + String(u - 0x58);
    static const std::pair<unsigned, const char *> names[] = {
        {0x29, "Esc"}, {0x4c, "Del"}, {0x4d, "Help"}, {0x35, "`"}, {0x2d, "-"}, {0x2e, "="}, {0x31, "\\"},
        {0x2a, "Backspace"}, {0x2b, "Tab"}, {0x2f, "["}, {0x30, "]"}, {0x28, "Return"}, {0xe0, "Ctrl"},
        {0x39, "Caps Lock"}, {0x33, ";"}, {0x34, "'"}, {0xe1, "Shift (left)"}, {0x36, ","}, {0x37, "."}, {0x38, "/"},
        {0xe5, "Shift (right)"}, {0xe2, "Alt (left)"}, {0xe3, "Amiga (left)"}, {0x2c, "Space"},
        {0xe7, "Amiga (right)"}, {0xe6, "Alt (right)"}, {0x52, "Up"}, {0x51, "Down"}, {0x50, "Left"},
        {0x4f, "Right"}, {0x4a, "Pad ("}, {0x4b, "Pad )"}, {0x54, "Pad /"}, {0x55, "Pad *"}, {0x56, "Pad -"},
        {0x57, "Pad +"}, {0x58, "Enter"}, {0x63, "Pad ."}, {0x62, "Pad 0"}};
    for (const auto &n : names)
        if (n.first == u) return String("key ") + n.second;
    return "key " + v;
}

// What the snapshot has for one input on the current tab ("" = unmapped).
String ctlTarget(const PicoPadmap &m, int i) {
    for (const auto &kv : m.map[ctlPort - 1])
        if (kv.first == PAD_INPUTS[i].id) return kv.second;
    return "";
}

// The mapping shown: the Pico's, or an Acorn record's (map[0] controller 1, map[1] controller 2).
rules::Controls acornControls();
PicoPadmap ctlMap() {
    if (!ctlAcorn) return picoPadmapSnapshot();
    PicoPadmap m;
    m.have = m.stick = true;
    m.title = ctlTitle;
    m.live = playLive() == ctlTitle;
    for (auto &p : acornControls())
        if (p.first == "1" || p.first == "2")
            for (auto &i : p.second) m.map[p.first[0] - '1'].push_back({i.first.c_str(), i.second.c_str()});
    return m;
}
FetchState ctlState() { return ctlAcorn ? FETCH_DONE : picoPadmapState(); }
// What an input does when nothing is mapped to it.
String ctlDefault(const PicoPadmap &m, int i) {
    if (!ctlAcorn) return PAD_INPUTS[i].def;
    if (isStickInput(i)) {
        bool any = false;
        for (int k = 4; k < 8; k++) any |= k != i && ctlTarget(m, k).length();
        return any ? PAD_INPUTS[i].def : "as the D-pad";
    }
    return i < 4 || !strcmp(PAD_INPUTS[i].id, "cross") ? PAD_INPUTS[i].def : "nothing";
}
void ctlSetAcorn(const char *input, const String &target);  // "" = unmapped; input nullptr: everything
void ctlSendAcorn();
void ctlOpenAcorn();

void ctlOpen() {
    ctlAcorn = false;
    if (!pico.available()) { showToast("No link to the Pico"); return; }
    ctlTitle = String(secs[cur].dir) + "/" + secs[cur].entries[det.entry].id;     // e.g. games/1583
    ctlGame = det.title;
    ctlPort = 2;
    ctlSel = -1;
    ctlClearArmedAt = 0;
    if (!picoPadmapFetch(pico, ctlTitle)) showToast("Busy, try again");
    page = CONTROLS;
    dirty = true;
}

// One change: the Pico edits the title's file (and the live mapping if it is running), then the page reads it back.
void ctlEdit(const String &cmd) {
    if (!picoPadmapFetch(pico, ctlTitle, cmd)) showToast("Busy, try again");
    dirty = true;
}

int ctlTop() { return HEADER + 50; }                    // below the tabs and the live/saved line
Rect ctlTab(int port) { return {(port == 2) != ctlAcorn ? 6 : 6 + (W - 18) / 2 + 6, HEADER + 4, (W - 18) / 2, 28}; }
// input n of count: 4 columns, as many rows as it takes between the tabs and the bottom bar
Rect ctlPin(int n, int count) {
    const int cols = 4, gap = 4, rows = (count + cols - 1) / cols;
    int pw = (W - 12 - (cols - 1) * gap) / cols, ph = (H - BAR - 4 - ctlTop() - (rows - 1) * gap) / rows;
    return {6 + (n % cols) * (pw + gap), ctlTop() + (n / cols) * (ph + gap), pw, ph};
}
Rect ctlSend() { return {W - 308, H - BAR + 4, 148, BAR - 8}; }     // an Acorn title's: without a Play
Rect ctlClearAll() { return {W - 154, H - BAR + 4, 148, BAR - 8}; }

void drawControls() {
    cv->fillScreen(C_BG);
    header("Controls: " + ctlGame, "");
    PicoPadmap m = ctlMap();
    FetchState fs = ctlState();
    bool mine = m.title == ctlTitle;
    for (int p : {2, 1})
        button(ctlTab(p), ctlAcorn ? (p == 1 ? "Controller 1" : "Controller 2") : p == 2 ? "Port 2 (joystick)" : "Port 1 (mouse port)", 1, p == ctlPort);
    if (mine && !m.supported) {
        wrapText(10, ctlTop() + 10, "This Pico has no pad mappings yet: it needs firmware ble2b36 or later.", 2, C_WARN,
                 W - 20, HEADER, H);
        return;
    }
    if (!mine || !m.have) {
        String s = fs == FETCH_FAILED && mine ? "Cannot read: " + m.error : String("Reading the mapping...");
        wrapText(10, ctlTop() + 10, s, 2, fs == FETCH_FAILED ? C_WARN : C_DIM, W - 20, HEADER, H);
        return;
    }
    textFit(8, HEADER + 37, fs == FETCH_BUSY ? String("Reading...")
                            : m.live ? String("This game is running: changes work straight away.")
                                     : String("Saved for this game: it works the next time you Play it."),
            1, fs == FETCH_BUSY ? C_DIM : m.live ? C_ACCENT : C_DIM, W - 16);
    std::vector<int> ins = ctlInputs(m);
    for (size_t k = 0; k < ins.size(); k++) {
        int i = ins[k];
        Rect r = ctlPin((int)k, (int)ins.size());
        String v = ctlTarget(m, i);
        cv->fillRoundRect(r.x, r.y, r.w, r.h, 6, v.length() ? C_BTN_DOWN : C_ROW_A);
        cv->drawRoundRect(r.x, r.y, r.w, r.h, 6, v.length() ? C_TEXT : C_DIM);
        int gapY = max(2, (r.h - 18) / 3);              // two lines of 8 px, spread over the button's height
        textFit(r.x + 5, r.y + gapY, padLabel(m, i), 1, C_TEXT, r.w - 10);
        textFit(r.x + 5, r.y + 2 * gapY + 9, v.length() ? keyName(v) : ctlDefault(m, i), 1,
                v.length() ? C_TEXT : C_DIM, r.w - 10);
    }
    cv->fillRect(0, H - BAR, W, BAR, C_HEAD);
    text(8, H - BAR + 8, "Tap a button to change it.", 1, C_DIM);
    if (!ctlAcorn) text(8, H - BAR + 22, "Options: menu. Right stick: mouse.", 1, C_DIM);
    else button(ctlSend(), "Send to it now", 1);
    if (m.map[0].size() + m.map[1].size()) button(ctlClearAll(), "Clear all (both)", 1);
}

bool ctlTap(int x, int y, bool release) {
    if (release) return false;
    if (backHit().hit(x, y)) { page = ctlAcorn ? ACT : DETAIL; dirty = true; return true; }
    if (ctlAcorn && ctlSend().hit(x, y)) { ctlSendAcorn(); dirty = true; return true; }
    for (int p : {2, 1})
        if (ctlTab(p).hit(x, y)) { ctlPort = p; dirty = true; return true; }
    PicoPadmap m = ctlMap();
    if (m.title != ctlTitle || !m.have || !m.supported) return true;
    if (ctlState() == FETCH_BUSY) { showToast("Busy, try again"); return true; }
    std::vector<int> ins = ctlInputs(m);
    for (size_t k = 0; k < ins.size(); k++)
        if (ctlPin((int)k, (int)ins.size()).hit(x, y)) {
            ctlSel = ins[k];
            // open on the tab that holds what it does now (the joystick actions when it is unmapped)
            String v = ctlTarget(m, ctlSel);
            unsigned u = v.length() == 2 && isxdigit((unsigned char)v[0]) ? strtoul(v.c_str(), nullptr, 16) : 0x100;
            cpTab = 0;
            for (int t = 1, n; t < 4; t++) {
                const PKey *k = cpKeys(t, n);
                for (int j = 0; j < n; j++) if (k[j].usage == u) cpTab = t;
            }
            page = CPICK;
            dirty = true;
            return true;
        }
    if (m.map[0].size() + m.map[1].size() && ctlClearAll().hit(x, y)) {
        if (ctlClearArmedAt && millis() - ctlClearArmedAt < 4000) {
            ctlClearArmedAt = 0;
            if (ctlAcorn) ctlSetAcorn(nullptr, "");
            else ctlEdit("padmap clear " + ctlTitle);
        } else {
            ctlClearArmedAt = millis();
            showToast("Tap Clear all again");
        }
    }
    return true;
}

// The picker: tabs for the joystick actions and the keys, each a grid of finger-sized buttons.
const char *const CP_TABS[] = {"Joystick", "A-Z 0-9", "Special", "Keypad"};
int cpTop() { return HEADER + 38; }
Rect cpTabRect(int i) { int w = (W - 12 - 3 * 4) / 4; return {6 + i * (w + 4), HEADER + 4, w, 28}; }
// cell (col, row) of a cols x rows grid filling the space below the tabs
Rect cpCell(float col, int row, int cols, int rows, float span = 1) {
    const int gap = 4;
    float cw = (float)(W - 12 + gap) / cols;
    int ch = (H - 4 - cpTop() + gap) / rows;
    return {6 + (int)(col * cw), cpTop() + row * ch, (int)(span * cw) - gap, ch - gap};
}
bool cpTabThere(int i) { int n = 1; if (i) cpKeys(i, n); return n > 0; }
// the buttons of the open tab: (rect, usage) for keys, usage 0x100 + i for joystick action i, 0x200 = Clear
std::vector<std::pair<Rect, unsigned>> cpButtons() {
    std::vector<std::pair<Rect, unsigned>> v;
    if (cpTab == 0) {
        for (int i = 0; i < (ctlAcorn ? 5 : 6); i++) v.push_back({cpCell(i % 3, i / 3, 3, 3), 0x100u + i});
        v.push_back({cpCell(0, 2, 3, 3, 3), 0x200u});
    } else if (cpTab == 1) {
        int k = 0;
        for (int r = 0; r < 4; r++)
            for (int c = 0; c < AZ_ROWS[r]; c++, k++) v.push_back({cpCell((10 - AZ_ROWS[r]) / 2.0f + c, r, 10, 4), KEYS_AZ[k].usage});
    } else {
        int n;
        const PKey *ks = cpKeys(cpTab, n);
        int rows = (n + 5) / 6;
        for (int i = 0; i < n; i++) v.push_back({cpCell(i % 6, i / 6, 6, rows), ks[i].usage});
    }
    return v;
}
// a key's label on the open tab (the keypad's / - . look like the Special tab's but are other keys)
const char *cpLabel(unsigned u, bool &pad) {
    int n;
    const PKey *ks = cpKeys(cpTab, n);
    pad = false;
    for (int i = 0; i < n; i++)
        if (ks[i].usage == u) { pad = ks[i].pad; return ks[i].label; }
    return "?";
}

void drawCpick() {
    cv->fillScreen(C_BG);
    PicoPadmap m = ctlMap();
    String curv = ctlSel >= 0 ? ctlTarget(m, ctlSel) : "";
    unsigned curKey = curv.length() == 2 && isxdigit((unsigned char)curv[0]) ? strtoul(curv.c_str(), nullptr, 16) : 0x1000;
    for (const auto &b : cpButtons()) {
        const Rect &r = b.first;
        unsigned u = b.second;
        if (u == 0x200) {                               // Clear: back to what the input does unmapped
            String l = String("Clear (back to ") + ctlDefault(m, ctlSel) + ")";
            cv->fillRoundRect(r.x, r.y, r.w, r.h, 6, curv.length() ? C_BTN : C_ROW_A);
            cv->drawRoundRect(r.x, r.y, r.w, r.h, 6, curv.length() ? C_TEXT : C_DIM);
            textFit(r.x + 10, r.y + (r.h - 16) / 2, l, 2, curv.length() ? C_TEXT : C_DIM, r.w - 20);
            continue;
        }
        bool on, pad = false;
        const char *label;
        if (u >= 0x100) { label = JOY_NAMES[u - 0x100]; on = curv == JOY_IDS[u - 0x100]; }
        else { label = cpLabel(u, pad); on = u == curKey; }
        int size = (int)strlen(label) * 12 <= r.w - 6 ? 2 : 1;
        cv->fillRoundRect(r.x, r.y, r.w, r.h, 6, on ? C_ACCENT : pad ? C_ROW_A : u >= 0x100 ? C_BTN_DOWN : C_BTN);
        cv->drawRoundRect(r.x, r.y, r.w, r.h, 6, C_TEXT);
        int tw = strlen(label) * 6 * size;
        text(r.x + (r.w - tw) / 2, r.y + (r.h - 8 * size) / 2, label, size, on ? C_BG : C_TEXT);
    }
    for (int i = 0; i < 4; i++)
        if (cpTabThere(i)) button(cpTabRect(i), i == 3 && ctlAcorn ? "f keys" : CP_TABS[i], 2, i == cpTab);
    // the header: which input, and what it does now
    cv->fillRect(0, 0, W, HEADER, C_HEAD);
    button({4, 3, 56, 26}, "<", 2);
    if (ctlSel >= 0) {
        String now = "now: " + (curv.length() ? keyName(curv) : ctlDefault(m, ctlSel));
        int rw = now.length() * 6;
        text(W - rw - 8, 12, now, 1, C_DIM);
        textFit(70, 9, String(padLabel(m, ctlSel)) + (ctlAcorn ? ", pad " : ", port ") + ctlPort, 2, C_TEXT, W - 70 - rw - 16);
    }
}

bool cpickTap(int x, int y, bool release) {
    if (release) return false;
    auto done = [&](const String &cmd) {
        if (cmd.length()) ctlEdit(cmd);
        page = CONTROLS;
        ctlSel = -1;
        dirty = true;
        return true;
    };
    if (backHit().hit(x, y) || ctlSel < 0) return done("");
    for (int i = 0; i < 4; i++)
        if (cpTabThere(i) && cpTabRect(i).hit(x, y)) { cpTab = i; dirty = true; return true; }
    if (ctlState() == FETCH_BUSY) { showToast("Busy, try again"); return true; }
    String base = ctlTitle + " " + ctlPort + " " + PAD_INPUTS[ctlSel].id;
    for (const auto &b : cpButtons()) {
        if (!b.first.hit(x, y)) continue;
        unsigned u = b.second;
        if (ctlAcorn) {
            char hx[3];
            snprintf(hx, sizeof hx, "%02x", u & 0xff);
            ctlSetAcorn(PAD_INPUTS[ctlSel].id, u == 0x200 ? "" : u >= 0x100 ? JOY_IDS[u - 0x100] : hx);
            return done("");
        }
        if (u == 0x200) {
            PicoPadmap m = picoPadmapSnapshot();
            return done(ctlTarget(m, ctlSel).length() ? "padmap clear " + base : String(""));
        }
        if (u >= 0x100) return done("padmap set " + base + " " + JOY_IDS[u - 0x100]);
        char hx[3];
        snprintf(hx, sizeof hx, "%02x", u);
        return done("padmap set " + base + " " + hx);
    }
    return true;                                        // the gaps between buttons
}

#include "ui_multi.inl"

// Returns true if the touch hit something. List rows only act on release (they share the
// touch with scrolling); everything else acts on press so it feels immediate.
bool onTap(int x, int y, bool release) {
    bool hit = true;
    if (playState() != PLAY_IDLE) {                     // a launch is showing: it takes every touch
        if (playState() != PLAY_RUNNING) { playClear(); dirty = true; }
        return true;
    }
    switch (page) {
    case LANDING:
        if (backHit().hit(x, y)) { machOpen(); return true; }
        if (findAllBtn().hit(x, y)) { cur = 0; findOpen(true, false); return true; }
        if (myDisksBtn().hit(x, y)) {
            if (!pico.available()) showToast("No link to the Pico");
            else mdOpen(LANDING);
            dirty = true;
            return true;
        }
        for (int i = 0; i < AMIGA_SECS; i++)
            if (tileRect(i).hit(x, y)) {
                cur = i; scroll = 0; vel = 0; page = LIST; dirty = true;
                testedOnly = false;
                findClear();                            // a section opens with no search
                rebuildVis();
                if (pico.available()) favsFetch(pico);  // the shared list may have changed elsewhere
                if (pico.available() && playState() != PLAY_RUNNING) libsyncRequest();   // and the title list
                return true;
            }
        return false;
    case LIST: {
        if (backHit().hit(x, y)) { if (findAll) findClear(); if (homePage() == MACHINE) machOpen(); else page = homePage(); }
        else if (cur >= ACORN0 && cur < C64S && testedRect().hit(x, y)) { testedOnly = !testedOnly; rebuildVis(); scroll = 0; }
        else if (findRect().hit(x, y)) { findOpen(findAll, true); return true; }
        else if (upRect().hit(x, y)) scroll = max(0.0f, scroll - (H - HEADER - ROW));
        else if (downRect().hit(x, y)) scroll = min(maxScroll(), scroll + (H - HEADER - ROW));
        else if (azRect().hit(x, y)) page = LETTERS;
        else if (cur != C64S && favRect().hit(x, y)) {
            favOnly = !favOnly;
            rebuildVis();
            scroll = 0;
            if (!favsLoaded() && pico.available()) favsFetch(pico);
        }
        else if (x < W - STRIP && y >= HEADER) {
            if (!release) return false;
            int i = (int)((y - HEADER + scroll) / ROW);
            if (i >= 0 && i < (int)vis.size()) {
                cur = visSec(i);
                if (cur == C64S) openC64(visIdx(i));
                else if (cur >= ACORN0) openAcorn(cur, visIdx(i));
                else openDetail(visIdx(i));
            }   // a search over all: its section
        } else hit = false;
        dirty = true;
        return hit;
    }
    case LETTERS:
        if (backHit().hit(x, y)) page = LIST;
        else {
            hit = false;
            for (int i = 0; i < 27; i++)
                if (letterRect(i).hit(x, y)) { jumpTo(letterOf(i)); page = LIST; hit = true; }
        }
        dirty = true;
        return hit;
    case DETAIL:
        if (backHit().hit(x, y)) { freeDetail(); page = LIST; }
        else if (canPlay() && playRect().hit(x, y)) startPlay();
        else if (favRect().hit(x, y)) {                 // shown at once, saved on the Pico in the background
            bool on = !isFav(favKey(det.entry));
            favSet(pico, favKey(det.entry), on);
            showToast(on ? "Added to favourites" : "Taken out of favourites");
        }
        else if (controlsDetailBtn().hit(x, y)) ctlOpen();
        else if (whdStrip() && whdPlayRect().hit(x, y)) startPlayWhd();
        else if (whdStrip() && det.whdUpdAdf.length() && whdUpdRect().hit(x, y)) startWhdUpdate();
        else if (whdStrip() && det.whdCmds.size() > 1 && whdPickRect().hit(x, y))
            det.whdSel = (det.whdSel + 1) % det.whdCmds.size();
        else {
            hit = false;
            for (const BarItem &b : barButtons())
                if (b.r.hit(x, y)) {
                    hit = true;
                    if (b.id == B_MACH) cycleProfile();
                    else if (b.id == B_DISKS) { page = DISKS; picoDisksFetch(pico); }   // what is really in the drives
                    else {
                        free(det.shot);
                        det.shot = decodeJpeg(entryPath(secs[cur], secs[cur].entries[det.entry].id, ".scr"), det.sw, det.sh);
                        page = SHOT;
                    }
                    break;
                }
        }
        dirty = true;
        return hit;
    case DISKS: {
        if (backHit().hit(x, y)) { page = DETAIL; dirty = true; return true; }
        for (int d = 0; d < drivesNow(); d++)
            if (dfHit(d).hit(x, y)) { dfSel = d; dirty = true; return true; }
        if (countRow())                                 // the title's own number of drives
            for (int i = 0; i < 4; i++)
                if (countRect(i).hit(x, y)) {
                    if (i + 1 != drivesNow()) saveDrives(i + 1, det.planOwn.empty() ? std::vector<Slot>() : planNow());
                    return true;
                }
        bool live = disksLive();
        for (const auto &b : myButtons())               // My Disks: More..., or one of them into the plan / the drive
            if (b.first.hit(x, y)) {
                if (!b.second.length()) {
                    if (!pico.available()) showToast("No link to the Pico");
                    else mdOpen(DISKS, !live);
                } else if (!live) planSet(-2, b.second);
                else {
                    String path = diskparse::path(b.second.c_str()).c_str();
                    int other = -1;
                    for (int d = 0; d < 4; d++) if (d != dfSel && drives[d].path == path) other = d;
                    if (other >= 0) showToast("\"" + b.second + "\" is in DF" + other + ": eject it there");
                    else if (drives[dfSel].path == path && writeEnabled) showToast("\"" + b.second + "\" is already in DF" + dfSel);
                    else mdInsert(dfSel, b.second, false);
                }
                dirty = true;
                return true;
            }
        if (!live) {                                    // before Play: the plan
            int n = det.diskPaths.size(), cells = n ? n + 1 : 0;
            if (ejectRect().hit(x, y) && !det.planOwn.empty()) { saveDrives(det.drivesOwn, {}); return true; }
            if (blankRect().hit(x, y)) {
                if (!pico.available()) showToast("No link to the Pico");
                else mdOpen(DISKS, true);
                dirty = true;
                return true;
            }
            for (int i = 0; i < cells; i++) if (diskCell(i, cells).hit(x, y)) { planSet(i == n ? -1 : i, ""); return true; }
            return false;
        }
        if (writeRect().hit(x, y)) {                    // toggle floppy write protection (all drives)
            if (!pico.available()) { showToast("No link to the Pico"); return true; }
            std::vector<String> inserted;
            for (int d = 0; d < 4; d++) inserted.push_back(drives[d].path);
            if (writeProtectStart(pico, writeEnabled, inserted)) writeEnabled = !writeEnabled;
            dirty = true;                               // stay in the picker
            return true;
        }
        int n = det.diskPaths.size(), op = -3;          // op: which disk index, -1 eject
        if (ejectRect().hit(x, y)) op = -1;
        else if (blankRect().hit(x, y)) {
            if (!pico.available()) showToast("No link to the Pico");
            else mdOpen(DISKS);
            dirty = true;
            return true;
        } else for (int i = 0; i < n; i++) if (diskCell(i, n).hit(x, y)) op = i;
        if (op == -3) return false;
        int other = op >= 0 ? otherDrive(op) : -1;
        if (other >= 0) {                               // never the same image in two drives
            showToast(diskName(det.diskLabels[op]) + " is in DF" + other + ": eject it there first");
            return true;
        }
        if (!pico.available()) { showToast("No link to the Pico"); return true; }
        // a game disk going back after saving to one of My disks: protect the drives again, unless a saved disk stays
        // in another drive (protection is one setting for all)
        bool savedElsewhere = false;
        for (int d = 0; d < 4; d++)
            if (d != dfSel && !diskparse::savedName(drives[d].path.c_str()).empty()) savedElsewhere = true;
        bool protect = op >= 0 && writeEnabled && !savedElsewhere;
        bool started = op >= 0 ? swapStart(pico, dfSel, det.diskPaths[op], String("disk ") + det.diskLabels[op], protect)
                     : op == -1 ? ejectStart(pico, dfSel)
                                : blankStart(pico, dfSel);
        if (started && protect) writeEnabled = false;
        if (started) {
            DriveState &dr = drives[dfSel];
            dr.sec = op >= 0 ? cur : -1;
            dr.entry = op >= 0 ? det.entry : -1;
            dr.disk = op;                               // an index, -1 for empty, -2 for blank
            dr.path = op >= 0 ? det.diskPaths[op] : op == -1 ? String("") : String(BLANK_ADF[dfSel]);
            dr.desc = op >= 0 ? det.title + ": disk " + det.diskLabels[op] : op == -1 ? String("empty") : String("blank disk");
            if (op == -2) writeEnabled = true;          // a blank disk is there to be written to
        }
        dirty = true;                                   // stay in the picker: the overlay shows over it, then the new state
        return true;
    }
    case SHOT:
        free(det.shot); det.shot = nullptr;
        page = DETAIL;
        dirty = true;
        return true;
    case WIFI:
    case WSCAN:
    case WKEY:
        return wifiTap(x, y, release);
    case PADS:
        return padsTap(x, y, release);
    case MYDISKS:
        return mdTap(x, y, release);
    case FIRST:
    case FSCAN:
    case FEXIST:
    case FDONE:
        return frTap(x, y, release);
    case SYSTEM:
        return sysTap(x, y, release);
    case CONTROLS:
        return ctlTap(x, y, release);
    case CPICK:
        return cpickTap(x, y, release);
    case MACHINE:
        return machineTap(x, y);
    case ACORN:
        return acornTap(x, y);
    case ACT:
        return acornTitleTap(x, y, release);
    case C64T:
        return c64Tap(x, y);
    }
    return hit;
}

// Follow the finger: the content moves by exactly how far the finger is from where it began.
void dragTo(int y) {
    float target = ptr.scroll0 - (y - ptr.sy);
    if (page == LIST) { scroll = constrain(target, 0.0f, maxScroll()); dirty = true; }
    else if (page == DETAIL) { det.scroll = constrain(target, 0.0f, max(0.0f, (float)det.textH - (H - HEADER - BAR - whdStrip() - 10))); dirty = true; }
    else if (page == WIFI || page == WSCAN) { scroll = constrain(target, 0.0f, wMax(wifiCount())); dirty = true; }
    else if (page == PADS) { scroll = constrain(target, 0.0f, pMax()); dirty = true; }
    else if (page == MYDISKS) { mdScroll = constrain(target, 0.0f, mdMax()); dirty = true; }
    else if (page == ACT) { ac.scroll = constrain(target, 0.0f, max(0.0f, (float)ac.height - (H - HEADER - BAR - 10))); dirty = true; }
}
float scrollNow() { return page == DETAIL ? det.scroll : page == MYDISKS ? mdScroll : page == ACT ? ac.scroll : scroll; }
// the machines, from the title list's copy on this card (libsync.cpp keeps it; play.cpp has none of its own)
void loadMachines() {
    size_t len;
    if (char *j = slurp("/launcher/lib/system.json", len)) { playSetMachines(j, len); free(j); }
}
}  // namespace

void uiBegin(Arduino_Canvas *canvas, Section *sections, int sectionCount) {
    secs = sections;
    nsecs = sectionCount;
    cv = canvas;
    C_BG = cv->color565(0, 24, 56);
    C_ROW_A = cv->color565(0, 36, 80);
    C_ROW_B = cv->color565(0, 46, 98);
    C_HEAD = cv->color565(0, 85, 170);
    C_TEXT = cv->color565(255, 255, 255);
    C_DIM = cv->color565(150, 170, 200);
    C_ACCENT = cv->color565(255, 136, 0);
    C_WARN = cv->color565(255, 90, 90);
    C_BTN = cv->color565(0, 60, 130);
    C_BTN_DOWN = cv->color565(0, 120, 60);
    TJpgDec.setSwapBytes(false);
    touchStartTask();
    iconQueue = xQueueCreate(48, sizeof(int));
    xTaskCreatePinnedToCore(iconTask, "icons", 4096, nullptr, 1, nullptr, 0);
    size_t len;
    if (char *j = slurp("/launcher/overrides.json", len)) { deserializeJson(overrides, j, len); free(j); }
    loadMachines();
    firstRun = !wifiHasConfig();
    if (firstRun) { page = FIRST; Serial.println("setup: no wifi.json on the card: first-run setup"); }
}

bool uiFirstRun() { return firstRun; }

void uiInvalidate() { dirty = true; }

bool uiReloadSection(const char *dir) {
    for (int s = 0; s < nsecs; s++) {
        if (strcmp(secs[s].dir, dir) != 0) continue;
        // the pages of that section point into its index: the open title is found again by its number after the index
        // is read again (its page stays, showing the new details); the list stays; a title that went: back to the list
        bool here = cur == s && !firstRun;
        bool onList = (here || (findAll && !firstRun && s >= groupFrom() && s <= groupTo())) && (page == LIST || page == LETTERS);
        bool onTitle = here && s < ACORN0 && (page == DETAIL || page == SHOT || page == DISKS || page == CONTROLS || page == CPICK ||
                               (page == MYDISKS && mdBack == DETAIL));
        int keepId = onTitle && det.entry >= 0 && det.entry < (int)secs[s].entries.size() ? secs[s].entries[det.entry].id : -1;
        Page was = page;
        if (here && page == MYDISKS && keepId < 0) mdBack = LANDING;
        bool ok;
        ok = loadSection(secs[s]);          // slurp() takes the bus lock itself, in pieces (it is not recursive)
        if (here || onList || onTitle || findAll) {             // (a search over all sections holds entries of this one)
            rebuildVis();
            scroll = constrain(scroll, 0.0f, maxScroll());
        }
        if (onTitle) {
            int ni = -1;
            for (int i = 0; i < (int)secs[s].entries.size(); i++)
                if (secs[s].entries[i].id == keepId) { ni = i; break; }
            if (ni < 0) { freeDetail(); page = LIST; if (was == MYDISKS) { page = MYDISKS; mdBack = LIST; } }
            else if (was == DETAIL) openDetail(ni);                   // the title's page again, with its new details
            else det.entry = ni;                                       // its screenshot, disks, controls: the same title
        }
        int msg = -1 - s;
        xQueueSend(iconQueue, &msg, portMAX_DELAY);
        Serial.printf("%s reloaded: %u entries%s\n", secs[s].dir, (unsigned)secs[s].entries.size(), ok ? "" : " (index missing!)");
        showToast(String(secs[s].name) + " updated");
        dirty = true;
        return true;
    }
    return false;
}

void uiStatus(const String &s) {
    footer = s;
    if (page == LANDING || page == MACHINE || page == ACORN) dirty = true;
}

static uint32_t gDrawUs, gDrawMax, gFlushMax, gLoops, gDraws, gLastRpt, gTickMax, gQueueMax;

constexpr int DRAG_SLOP = 16;          // px of finger travel before a touch counts as a drag

void touchDown(const TouchSample &t) {
    ptr = Pointer();
    ptr.down = true;
    ptr.samples = 1;
    ptr.sx = t.x;                                       // (was t.y: a quick tap, under 4 samples, hit where x = y,
    ptr.y = ptr.sy = t.y;                               //  so the star at the top became Back)
    ptr.scroll0 = scrollNow();
    ptr.histN = 0;
    ptr.stoppedFling = fabsf(flingV) > 0.05f;
    flingV = 0;                                         // a new touch stops a fling at once
    lastSx = t.x;
}

void touchMove(const TouchSample &t) {
    ptr.samples++;
    if (ptr.samples == 4) {                             // settled: restart from here
        ptr.sx = lastSx = t.x;
        ptr.sy = t.y;
        ptr.scroll0 = scrollNow();
        if (onTap(ptr.sx, ptr.sy, false)) ptr.consumed = true;     // buttons act on press
    }
    ptr.y = t.y;
    if (ptr.samples >= 4 && !ptr.consumed) {
        if (!ptr.moved && abs(t.y - ptr.sy) > DRAG_SLOP) ptr.moved = true;
        if (ptr.moved) dragTo(t.y);
    }
    if (ptr.histN < 8) { ptr.histMs[ptr.histN] = t.ms; ptr.histY[ptr.histN++] = t.y; }
    else {
        memmove(ptr.histMs, ptr.histMs + 1, 7 * sizeof ptr.histMs[0]);
        memmove(ptr.histY, ptr.histY + 1, 7 * sizeof ptr.histY[0]);
        ptr.histMs[7] = t.ms; ptr.histY[7] = t.y;
    }
}

void touchUp() {
    if (!ptr.moved && !ptr.consumed && !ptr.stoppedFling) onTap(ptr.sx, ptr.sy, true);
    if (ptr.moved && ptr.histN >= 2) {                  // fling at the finger's last speed
        int last = ptr.histN - 1, first = last;
        while (first > 0 && ptr.histMs[last] - ptr.histMs[first - 1] <= 100) first--;
        uint32_t dt = ptr.histMs[last] - ptr.histMs[first];
        if (dt >= 8) flingV = -(float)(ptr.histY[last] - ptr.histY[first]) / dt;
        if (fabsf(flingV) < 0.15f) flingV = 0;
    }
    ptr.down = false;
}

void uiTick() {
    uint32_t t0 = micros(), now = millis();
    static uint32_t lastTick;
    gLoops++;
    if (now - gLastRpt > 2000) {
        Serial.printf("perf: %u loops/2s, %u draws, draw max %u us, flush max %u us, tick max %u us, queue max %u\n",
                      (unsigned)gLoops, (unsigned)gDraws, (unsigned)gDrawMax, (unsigned)gFlushMax, (unsigned)gTickMax, (unsigned)gQueueMax);
        gLoops = gDraws = gDrawMax = gFlushMax = gTickMax = gQueueMax = 0;
        gLastRpt = now;
    }
    TouchSample t;
    int n = 0;
    while (touchNext(t)) {                              // everything the touch task saw since last frame
        n++;
        if (!t.down) continue;
        lastContact = t.ms;
        if (!ptr.down) touchDown(t); else touchMove(t);
    }
    if (n > (int)gQueueMax) gQueueMax = n;
    if (ptr.down && now - lastContact > RELEASE_GRACE_MS) touchUp();   // resistive screens drop contact mid-drag

    uint32_t dt = lastTick ? now - lastTick : 0;
    lastTick = now;
    if (!ptr.down && flingV != 0 && page == LIST) {     // fling
        scroll += flingV * dt;
        if (scroll <= 0 || scroll >= maxScroll()) { scroll = constrain(scroll, 0.0f, maxScroll()); flingV = 0; }
        flingV *= expf(-(float)dt / 350.0f);
        if (fabsf(flingV) < 0.02f) flingV = 0;
        dirty = true;
    }
    if (toast.length() && now > toastUntil) { toast = ""; dirty = true; }
    static uint32_t lastPlayDraw, doneAt;
    PlayState ps = playState();
    if (ps == PLAY_RUNNING && now - lastPlayDraw > 150) { lastPlayDraw = now; dirty = true; }
    if (ps == PLAY_DONE) { if (!doneAt) { doneAt = now; dirty = true; } else if (now - doneAt > 2500) { playClear(); doneAt = 0; dirty = true; } }
    else doneAt = 0;
    if (iconArrived) { iconArrived = false; if (page == LIST || page == DETAIL) dirty = true; }
    if (favsChanged()) {
        if (page == LIST || page == LETTERS) { rebuildVis(); scroll = constrain(scroll, 0.0f, maxScroll()); }
        if (page == LIST || page == DETAIL) dirty = true;
    }
    { String m = favsTakeMessage(); if (m.length()) showToast(m); }
    if (uint8_t m = libsyncTakeChanged()) {     // the title list changed: those sections' files are new
        static const char *const dirs[4] = {"workbench", "games", "demos", "utils"};
        for (int i = 0; i < 4; i++) if (m & (1 << i)) uiReloadSection(dirs[i]);
        if (m & 0x40) { loadMachines(); dirty = true; }     // system.json changed: the machines
        size_t len;
        if (char *j = slurp("/launcher/overrides.json", len)) { overrides.clear(); deserializeJson(overrides, j, len); free(j); }
        if (page == DETAIL && det.machineEditable && det.key.length()) {    // the open title's machine, as the list has it now
            const char *ov = overrides[det.key.c_str()] | (const char *)nullptr;
            String now = ov ? String(ov) : det.defProfile;
            if (now != det.profile) { det.profile = now; dirty = true; }
        }
    }
    for (uint32_t k : libsyncTakeTitles()) {           // a title's page file written: its open page shows it again
        static const char *const dirs2[4] = {"workbench", "games", "demos", "utils"};
        if ((page != DETAIL && page != DISKS) || (k >> 16) > 3 || strcmp(secs[cur].dir, dirs2[k >> 16]) != 0) continue;
        if (det.entry < 0 || det.entry >= (int)secs[cur].entries.size() || secs[cur].entries[det.entry].id != (k & 0xffff)) continue;
        float sc = det.scroll;
        openDetail(det.entry);                          // its new details (a slave update recorded, a note, a manual)
        det.scroll = sc;
        dirty = true;
    }
    { String m = libsyncTakeMessage(); if (m.length()) showToast(m); }
    {   // the WiFi pages: redraw as the background read progresses and finishes
        static FetchState lastFs = FETCH_IDLE;
        static uint32_t lastFsDraw;
        FetchState fs = picoWifiState();
        bool onWifi = page == WIFI || page == WSCAN;
        if (fs != lastFs) { lastFs = fs; if (onWifi) dirty = true; }
        if (onWifi && fs == FETCH_BUSY && now - lastFsDraw > 250) { lastFsDraw = now; dirty = true; }
        // a WiFi change finished and its overlay is gone: back to the list after a join, and read the new state
        static PlayState lastPs = PLAY_IDLE;
        if (wifiOpActive && lastPs != PLAY_IDLE && ps == PLAY_IDLE) {
            wifiOpActive = false;
            if (firstRun && lastPs == PLAY_DONE && page == WKEY) { String p = kbText; kbText = ""; frFinish(kbSsid, p); }
            else if (lastPs == PLAY_DONE && page == WKEY) { page = WIFI; scroll = 0; kbText = ""; }
            wsel = "";
            if (page == WIFI) wifiRefresh(false);
            else if (page == WSCAN) wifiRefresh(true);
            dirty = true;
        }
        lastPs = ps;
    }
    frTick(ps);
    machineTick(ps);
    multiTick();
    whdUpdTick();
    {   // Controls: redraw when the mapping (or an edit's result) arrives; say why an edit failed
        static FetchState lastFs = FETCH_IDLE;
        FetchState fs = picoPadmapState();
        if (fs != lastFs) {
            lastFs = fs;
            if (fs == FETCH_FAILED && (page == CONTROLS || page == CPICK)) {
                PicoPadmap m = picoPadmapSnapshot();
                if (m.have) showToast("Not changed: " + m.error);
            }
            if (page == CONTROLS || page == CPICK) dirty = true;
        }
    }
    sysTick(ps);
    {   // My disks: take the Pico's word for the drives and write protection; read again after each change
        static FetchState lastFs = FETCH_IDLE;
        static PlayState lastPs = PLAY_IDLE;
        FetchState fs = picoDisksState();
        if (fs != lastFs) {
            lastFs = fs;
            if (fs == FETCH_DONE) {
                PicoDisks p = picoDisksSnapshot();
                syncDrives(p.drives);
                if (p.writeProtect >= 0) writeEnabled = p.writeProtect == 0;
            }
            if (page == MYDISKS || page == DISKS) dirty = true;
        }
        if (mdOpActive && lastPs != PLAY_IDLE && ps == PLAY_IDLE) {
            mdOpActive = false;
            if (lastPs == PLAY_DONE && page == WKEY && kbDisk) { page = MYDISKS; kbText = ""; }   // made and in the drive
            if (page == MYDISKS) picoDisksFetch(pico);
            dirty = true;
        }
        lastPs = ps;
    }
    {   // the Controllers page: read again every few seconds (more often while a search runs), redraw on news
        static FetchState lastFs = FETCH_IDLE;
        static PlayState lastPs = PLAY_IDLE;
        FetchState fs = picoPadsState();
        if (fs != lastFs) { lastFs = fs; if (page == PADS) dirty = true; }
        if (padsOpActive && lastPs != PLAY_IDLE && ps == PLAY_IDLE) { padsOpActive = false; psel = ""; padsNextFetch = 0; }
        lastPs = ps;
        if (page == PADS && ps == PLAY_IDLE && fs != FETCH_BUSY && (int32_t)(now - padsNextFetch) >= 0) padsRefresh();
    }
    if (!dirty) { if (micros() - t0 > gTickMax) gTickMax = micros() - t0; return; }
    dirty = false;
    gDraws++;
    uint32_t td = micros();
    switch (page) {
    case LANDING: drawLanding(); break;
    case LIST: drawList(); break;
    case LETTERS: drawLetters(); break;
    case DETAIL: drawDetail(); break;
    case SHOT: drawShot(); break;
    case DISKS: drawDisks(); break;
    case WIFI: drawWifi(); break;
    case WSCAN: drawWscan(); break;
    case WKEY: drawKeyboard(); break;
    case PADS: drawPads(); break;
    case MYDISKS: drawMyDisks(); break;
    case FIRST: drawFirst(); break;
    case FSCAN: drawFscan(); break;
    case FEXIST: drawFexist(); break;
    case FDONE: drawFdone(); break;
    case SYSTEM: drawSystem(); break;
    case CONTROLS: drawControls(); break;
    case CPICK: drawCpick(); break;
    case MACHINE: drawMachine(); break;
    case ACORN: drawAcorn(); break;
    case ACT: drawAcornTitle(); break;
    case C64T: drawC64Title(); break;
    }
    drawPlayOverlay();
    if (toast.length()) {
        // one line if it fits, else wrapped at spaces onto as many as it needs (12 px a character at size 2)
        int perLine = (W - 40) / 12;
        std::vector<String> lines;
        String rest = toast;
        while ((int)rest.length() > perLine) {
            int cut = rest.lastIndexOf(' ', perLine);
            if (cut <= 0) cut = perLine;
            lines.push_back(rest.substring(0, cut));
            rest = rest.substring(cut);
            rest.trim();
        }
        lines.push_back(rest);
        int longest = 0;
        for (const String &l : lines) longest = max(longest, (int)l.length());
        int w = longest * 12 + 20, h = (int)lines.size() * 22 + 18;
        cv->fillRoundRect((W - w) / 2, H / 2 - h / 2, w, h, 8, C_ACCENT);
        for (size_t i = 0; i < lines.size(); i++)
            text((W - w) / 2 + 10, H / 2 - h / 2 + 12 + (int)i * 22, lines[i], 2, C_BG);
    }
    gDrawUs = micros() - td;
    if (gDrawUs > gDrawMax) gDrawMax = gDrawUs;
    uint32_t tf = micros();
    cv->flush();
    if (micros() - tf > gFlushMax) gFlushMax = micros() - tf;
}
