// The launcher pages at 1280x800, ported from esp32/src/ui.cpp (keep the behaviour in step). The S3 screens compose
// each page in a canvas; here one full-screen LVGL object draws the current page in its DRAW_MAIN event (LVGL calls it
// once per render band, so the drawing below must not change state), and its press events drive the same touch logic.
// Pages: landing, lists with icons, A-Z, detail, screenshot, disks, the Pico's WiFi (saved networks, networks in
// range, keyboard), controllers, and the progress overlay for launches and changes.
#include "ui.hpp"

#include <ArduinoJson.h>
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <string>
#include <vector>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "images.hpp"
#include "lvgl_port.h"
#include "lvgl.h"
#include "akeys.hpp"
#include "ble.h"
#include "esp_system.h"
#include "net.h"
#include "newsystem.hpp"
#include "picocmd.hpp"
#include "picofavs.hpp"
#include "libsync.hpp"
#include "picofetch.hpp"
#include "pico.h"
#include "play.hpp"
#include "sdcard.h"
#include "shared.hpp"
#include "../../screen/src/listfiles.h"
#include "../../screen/src/padkeys.h"
#include "../../screen/src/titlesearch.h"

static const char *TAG = "ui";

namespace {
constexpr int W = 1280, H = 800;
// The S3 layout scaled for 1280x800 (it was 480x320): header, list row, A-Z strip, detail page bottom bar
constexpr int HEADER = 80, ROW = 104, STRIP = 120, BAR = 96;
constexpr int ICON_SRC_W = 36, ICON_SRC_H = 48, ICON_K = 2, ICON_W = ICON_SRC_W * ICON_K, ICON_H = ICON_SRC_H * ICON_K;
constexpr int DRAG_SLOP = 16;  // px of finger travel before a touch counts as a drag
// 1: 10 s after start, open Games and scroll it by itself for 3 s, logging frame times (measuring without touching it)
#define UI_BENCH 0

// Text sizes: the S3 code's sizes 1, 2 and 3 (6x8, 12x16, 18x24 px glyphs at 480x320)
const lv_font_t *F1 = &lv_font_montserrat_20;
const lv_font_t *FB = &lv_font_montserrat_24;  // body text: descriptions
const lv_font_t *F2 = &lv_font_montserrat_32;
const lv_font_t *F3 = &lv_font_montserrat_48;

// Workbench 1.x flavoured, as on the S3 screens
lv_color_t C_BG, C_ROW_A, C_ROW_B, C_HEAD, C_TEXT, C_DIM, C_ACCENT, C_WARN, C_BTN, C_BTN_DOWN;
const uint8_t TILE_COLOUR[4][3] = {{0, 85, 170}, {255, 136, 0}, {136, 68, 204}, {34, 153, 85}};

Section *secs;
int nsecs;
lv_obj_t *root;
lv_layer_t *L;  // the layer being drawn into (only valid inside the draw event)

SemaphoreHandle_t footerMu;
std::string footer, footerNext;
volatile bool footerChanged;

// FIRST, FSCAN, FEXIST, FDONE: first-run setup (no wifi.json on the card), see "first-run setup" below
// SYSTEM: this screen's system (name, Pico, Rename)
// CONTROLS, CPICK: a title's pad mapping and the key / joystick action picker for one input
enum Page { LANDING, LIST, LETTERS, DETAIL, SHOT, DISKS, WIFI, WSCAN, WKEY, PADS, MANUAL, MYDISKS, AKEYS,
            FIRST, FSCAN, FEXIST, FDONE, SYSTEM, CONTROLS, CPICK,
            MACHINE, ACORN, ACT, C64T };  // the first page, the Acorns' home and title page, a C64 game (ui_multi.inl)
Page page = MACHINE;  // LANDING: the Amiga's home
int cur = 0;  // current section
constexpr int AMIGA_SECS = 4, ACORN0 = 4, C64S = 8, SECS = 9;  // main.cpp's sections: the Amiga's, the Acorns' from 4, the C64
int groupFrom() { return cur < ACORN0 ? 0 : cur < C64S ? ACORN0 : C64S; }  // the current machine's sections
int groupTo() { return cur < ACORN0 ? AMIGA_SECS - 1 : cur < C64S ? C64S - 1 : C64S; }
Page homePage() { return cur < ACORN0 ? LANDING : cur < C64S ? ACORN : MACHINE; }
float scroll = 0;
float flingV = 0;
bool dirty = true;
std::string toast;
int64_t toastUntil;

int64_t refrStart;  // measuring (temporary), see refrEvent()
bool drewPage;      // this refresh redrew the page (not just the perf monitor's label)
uint32_t partUs[6];  // drawList parts: background, rows' fills, icons, texts, header+strip
uint32_t frames, frameUsSum, frameUsMax, drawUsSum;

int64_t nowMs() { return esp_timer_get_time() / 1000; }

void loadMachines();  // the machines from the title list (below)

void showToast(const std::string &s) {
  toast = s;
  toastUntil = nowMs() + 2500;
  dirty = true;
}

// ---------- icon cache ----------
// Icons live in one pack file per section (<dir>.icp, entry id * ICON_BYTES) and are loaded by a background task, so
// drawing never waits for the SD card. A miss returns nullptr and queues the load; the row shows a placeholder.
constexpr int ICON_SRC_BYTES = ICON_SRC_W * ICON_SRC_H * 2;
constexpr int ICON_HD_BYTES = ICON_W * ICON_H * 2;  // <dir>.ich: already 72x96
constexpr int ICON_SLOTS = 128;
struct IconSlot {
  volatile int sec = -1, id = -1;
  uint16_t *px = nullptr;  // ICON_W x ICON_H, already enlarged
  lv_image_dsc_t dsc{};
  volatile uint8_t state = 0;  // 0 empty, 1 loading, 2 ready
  uint32_t used = 0;
};
IconSlot icons[ICON_SLOTS];
uint32_t useCounter;
QueueHandle_t iconQueue;
volatile bool iconArrived;

void iconTask(void *) {
  // static: the PC test runs this task from its beginning again and again
  static FILE *packs[SECS] = {};  // one open pack per section; only this task touches them
  static FILE *hdPacks[SECS] = {};
  static bool hdTried[SECS] = {};
  static int kept[3] = {-1, -1, -1};  // the sections whose packs are open, the latest first: the card allows few open files
  auto closeSec = [&](int s) {
    if (packs[s]) fclose(packs[s]);
    if (hdPacks[s]) fclose(hdPacks[s]);
    packs[s] = hdPacks[s] = nullptr;
    hdTried[s] = false;
  };
  static uint16_t raw[ICON_SRC_W * ICON_SRC_H];  // not on the stack: with FATFS's reads it overflowed 4 KB (2026-11-05)
  for (;;) {
    int i;
    if (xQueueReceive(iconQueue, &i, portMAX_DELAY) != pdTRUE) continue;
    if (i < 0) {  // -1 - sec: that section's files were replaced (uiReloadSection): reopen its packs, forget its icons
      int s = -1 - i;
      if (s >= 0 && s < SECS) {
        closeSec(s);
        for (IconSlot &o : icons)
          if (o.sec == s && o.state != 1) {
            o.sec = -1;
            o.id = -1;
            o.state = 0;
          }
      }
      continue;
    }
    IconSlot &sl = icons[i];
    int sec = sl.sec, id = sl.id;
    if (!sl.px) {
      sl.px = (uint16_t *)heap_caps_malloc(ICON_W * ICON_H * 2, MALLOC_CAP_SPIRAM);
      sl.dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
      sl.dsc.header.cf = LV_COLOR_FORMAT_RGB565;
      sl.dsc.header.w = ICON_W;
      sl.dsc.header.h = ICON_H;
      sl.dsc.header.stride = ICON_W * 2;
      sl.dsc.data = (const uint8_t *)sl.px;
      sl.dsc.data_size = ICON_W * ICON_H * 2;
    }
    bool ok = false;
    if (sec >= 0 && sec < SECS && kept[0] != sec) {
      int k = 0;
      while (k < 2 && kept[k] != sec) k++;
      if (kept[k] >= 0 && kept[k] != sec) closeSec(kept[k]);
      for (; k > 0; k--) kept[k] = kept[k - 1];
      kept[0] = sec;
    }
    // the 10" icons (<dir>.ich, 72x96, made from the source art by tools/build_esp32_card.py) when the card has them
    if (sl.px && sec >= 0 && sec < SECS) {
      if (!hdTried[sec]) {
        hdTried[sec] = true;
        hdPacks[sec] = fopen((std::string(SD_ROOT "/launcher/") + secs[sec].dir + ".ich").c_str(), "rb");
      }
      if (hdPacks[sec] && fseek(hdPacks[sec], (long)id * ICON_HD_BYTES, SEEK_SET) == 0 &&
          fread(sl.px, 1, ICON_HD_BYTES, hdPacks[sec]) == ICON_HD_BYTES)
        ok = true;
    }
    // else the small screens' 36x48 icons, doubled
    if (!ok && sl.px && sec >= 0 && sec < SECS) {
      if (!packs[sec]) packs[sec] = fopen((std::string(SD_ROOT "/launcher/") + secs[sec].dir + ".icp").c_str(), "rb");
      if (packs[sec] && fseek(packs[sec], (long)id * ICON_SRC_BYTES, SEEK_SET) == 0 &&
          fread(raw, 1, ICON_SRC_BYTES, packs[sec]) == ICON_SRC_BYTES) {
        for (int y = 0; y < ICON_SRC_H; y++)
          for (int x = 0; x < ICON_SRC_W; x++) {
            uint16_t c = raw[y * ICON_SRC_W + x];
            uint16_t *d = sl.px + (y * ICON_K) * ICON_W + x * ICON_K;
            d[0] = d[1] = d[ICON_W] = d[ICON_W + 1] = c;
          }
        ok = true;
      }
    }
    if (ok) {
      sl.state = 2;
      iconArrived = true;
    } else {
      sl.sec = -1;
      sl.id = -1;
      sl.state = 0;
    }
  }
}

const lv_image_dsc_t *iconFor(int sec, uint16_t id) {
  IconSlot *victim = nullptr;
  for (IconSlot &s : icons) {
    if (s.sec == sec && s.id == id) {
      s.used = ++useCounter;
      return s.state == 2 ? &s.dsc : nullptr;
    }
    if (s.state != 1 && (!victim || s.used < victim->used)) victim = &s;
  }
  if (!victim) return nullptr;
  victim->sec = sec;
  victim->id = id;
  victim->state = 1;
  victim->used = ++useCounter;
  int idx = victim - icons;
  if (xQueueSend(iconQueue, &idx, 0) != pdTRUE) {
    victim->sec = -1;
    victim->id = -1;
    victim->state = 0;
  }
  return nullptr;
}

// ---------- drawing helpers ----------
struct Rect {
  int x, y, w, h;
  bool hit(int px, int py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

void fill(int x, int y, int w, int h, lv_color_t c, int radius = 0) {
  lv_draw_rect_dsc_t d;
  lv_draw_rect_dsc_init(&d);
  d.bg_color = c;
  d.bg_opa = LV_OPA_COVER;
  d.radius = radius;
  d.border_width = 0;
  lv_area_t a = {x, y, x + w - 1, y + h - 1};
  lv_draw_rect(L, &d, &a);
}

void frame(int x, int y, int w, int h, lv_color_t c, int radius, int width = 2) {
  lv_draw_rect_dsc_t d;
  lv_draw_rect_dsc_init(&d);
  d.bg_opa = LV_OPA_TRANSP;
  d.radius = radius;
  d.border_color = c;
  d.border_width = width;
  d.border_opa = LV_OPA_COVER;
  lv_area_t a = {x, y, x + w - 1, y + h - 1};
  lv_draw_rect(L, &d, &a);
}

int textW(const std::string &s, const lv_font_t *f) {
  lv_point_t p;
  lv_text_get_size(&p, s.c_str(), f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
  return p.x;
}

int lineH(const lv_font_t *f) { return lv_font_get_line_height(f); }

void text(int x, int y, const std::string &s, const lv_font_t *f, lv_color_t c) {
  if (s.empty()) return;
#ifdef SCREEN_TEST
  simText(x, y, textW(s, f), s, f);  // test/sim/sim.cpp: does it fit, and has the font its characters
#endif
  lv_draw_label_dsc_t d;
  lv_draw_label_dsc_init(&d);
  d.font = f;
  d.color = c;
  d.text = s.c_str();
  d.text_local = 1;
  d.flag = LV_TEXT_FLAG_EXPAND;  // one line, never wrapped
  lv_area_t a = {x, y, x + textW(s, f) + 4, y + lineH(f)};
  lv_draw_label(L, &d, &a);
}

// One line cut with "..." to fit maxW pixels.
void textFit(int x, int y, const std::string &s, const lv_font_t *f, lv_color_t c, int maxW) {
  if (textW(s, f) <= maxW) return text(x, y, s, f, c);
  size_t lo = 0, hi = s.size();  // the longest prefix that fits with "..." (binary search: measuring is not cheap)
  while (lo < hi) {
    size_t mid = (lo + hi + 1) / 2;
    if (textW(s.substr(0, mid) + "...", f) <= maxW) lo = mid;
    else hi = mid - 1;
  }
  text(x, y, s.substr(0, lo) + "...", f, c);
}

// Word-wrapped text; returns its height.
int wrapText(int x, int y, const std::string &s, const lv_font_t *f, lv_color_t c, int width) {
  if (s.empty()) return 0;
  lv_point_t p;
  lv_text_get_size(&p, s.c_str(), f, 0, 0, width, LV_TEXT_FLAG_NONE);
  lv_draw_label_dsc_t d;
  lv_draw_label_dsc_init(&d);
  d.font = f;
  d.color = c;
  d.text = s.c_str();
  d.text_local = 1;
  lv_area_t a = {x, y, x + width - 1, y + p.y};
  lv_draw_label(L, &d, &a);
  return p.y;
}

int wrapHeight(const std::string &s, const lv_font_t *f, int width) {
  if (s.empty()) return 0;
  lv_point_t p;
  lv_text_get_size(&p, s.c_str(), f, 0, 0, width, LV_TEXT_FLAG_NONE);
  return p.y;
}

void image(const lv_image_dsc_t *img, int x, int y) {
  lv_draw_image_dsc_t d;
  lv_draw_image_dsc_init(&d);
  d.src = img;
  lv_area_t a = {x, y, x + (int)img->header.w - 1, y + (int)img->header.h - 1};
  lv_draw_image(L, &d, &a);
}

void button(const Rect &r, const std::string &label, const lv_font_t *f, bool primary = false) {
  fill(r.x, r.y, r.w, r.h, primary ? C_ACCENT : C_BTN, 12);
  frame(r.x, r.y, r.w, r.h, C_TEXT, 12);
  int tw = textW(label, f);
  if (tw > r.w - 12) textFit(r.x + 6, r.y + (r.h - lineH(f)) / 2, label, f, primary ? C_BG : C_TEXT, r.w - 12);
  else text(r.x + (r.w - tw) / 2, r.y + (r.h - lineH(f)) / 2, label, f, primary ? C_BG : C_TEXT);
}

Rect backRect() { return {10, 10, 130, HEADER - 20}; }
Rect backHit() { return {0, 0, 180, HEADER + 20}; }  // finger-sized; the drawn button is smaller

void header(const std::string &title, const std::string &right, int width = 760) {
  fill(0, 0, W, HEADER, C_HEAD);
  button(backRect(), "<", F2);
  textFit(160, (HEADER - lineH(F2)) / 2, title, F2, C_TEXT, width);
  if (!right.empty()) text(W - 20 - textW(right, F1), (HEADER - lineH(F1)) / 2, right, F1, C_DIM);
}

// ---------- landing ----------
Rect tileRect(int i) {
  int top = 92, th = (H - top - 60 - 16) / 2, tw = (W - 48) / 2;
  return {16 + (i % 2) * (tw + 16), top + (i / 2) * (th + 16), tw, th};
}
Rect wifiBtn() { return {W - 220, 12, 200, 64}; }  // the Pico's WiFi settings
Rect padsBtn() { return {W - 436, 12, 200, 64}; }  // the controllers (Bluetooth and USB)
Rect headerBtn() { return {W - 220, 10, 200, HEADER - 20}; }  // a home page's own button in its header
Rect myDisksBtn() { return {W - 220, 10, 200, HEADER - 20}; }  // My disks: saved floppies
Rect keysBtn() { return {W - 436, 10, 200, HEADER - 20}; }  // the Amiga keyboard
Rect findAllBtn() { return {W - 260, H - 58, 240, 50}; }  // Search over every section, right of the footer
Rect systemBtn() { return {12, 12, W - 436 - 24, 64}; }  // the title: this screen's system (name, Rename)
Rect keysDetailBtn() { return {W - 360, 10, 200, HEADER - 20}; }  // the same from a game's page, in its header
Rect controlsDetailBtn() { return {W - 580, 10, 200, HEADER - 20}; }  // the title's pad mapping (Controls page)

void drawLanding() {
  fill(0, 0, W, H, C_BG);
  header("Amiga", "");
  for (int i = 0; i < AMIGA_SECS; i++) {
    Rect r = tileRect(i);
    const uint8_t *c = TILE_COLOUR[i % 4];
    fill(r.x, r.y, r.w, r.h, lv_color_make(c[0], c[1], c[2]), 20);
    frame(r.x, r.y, r.w, r.h, C_TEXT, 20, 3);
    text(r.x + 36, r.y + 70, secs[i].name, F3, C_TEXT);
    size_t n = secs[i].entries.size();
    text(r.x + 36, r.y + 150, n ? std::to_string(n) + (n == 1 ? " entry" : " entries") : "nothing here yet", F1, C_TEXT);
  }
  textFit(20, H - 40, footer, F1, C_DIM, W - 300);
  button(myDisksBtn(), "Disks", F2);
  button(keysBtn(), "Keyboard", F2);
  button(findAllBtn(), "Search", F2);
}

// ---------- list ----------
// Favourites (picofavs.hpp): the star in the list's header shows only them; A-Z then jumps within them.
// Search (esp32/src/titlesearch.h, the rule every launcher shares): Find on the list searches that section, Search on
// the landing page every section (findAll: the list page then shows titles of all sections, in their order). With the
// star on, only favourites are searched.
bool favOnly = false;
bool testedOnly = false;  // the Acorn lists' tick: only titles marked as tested
std::string findText;    // the search as typed ("" = none)
std::string findKey;     // titlesearch::key(findText)
bool findAll = false;    // the list shows a search over every section
std::vector<uint32_t> vis;  // the entries shown, in order: section << 16 | entry
inline int visSec(int i) { return vis[i] >> 16; }
inline int visIdx(int i) { return vis[i] & 0xffff; }
std::string favKey(int sec, int i) { return std::string(secs[sec].dir) + "/" + std::to_string(secs[sec].entries[i].id); }
std::string favKey(int i) { return favKey(cur, i); }
bool favOf(int sec, int i) { return sec < ACORN0 ? isFav(favKey(sec, i)) : sec < C64S && acornIsFav(favKey(sec, i)); }
bool shown(int sec, int i) { return (!favOnly || favOf(sec, i)) && (!testedOnly || strchr(secs[sec].entries[i].flags, 'T')); }
void rebuildVis() {
  vis.clear();
  for (int sc = findAll ? groupFrom() : cur; sc <= (findAll ? groupTo() : cur); sc++)
    for (int i = 0; i < (int)secs[sc].entries.size(); i++)
      if (shown(sc, i) &&
          (findKey.empty() || titlesearch::matchesKey(secs[sc].entries[i].title, findKey)))
        vis.push_back((uint32_t)sc << 16 | i);
}
void findClear() {
  findText.clear();
  findKey.clear();
  findAll = false;
}

// a five-pointed star: filled, or a gold outline (a filled star with a smaller one in `hole` over it)
void starShape(int cx, int cy, float r, lv_color_t c) {
  float px[10], py[10];
  for (int k = 0; k < 10; k++) {
    float a = -3.14159265f / 2 + k * 3.14159265f / 5, rr = k & 1 ? r * 0.42f : r;
    px[k] = cx + rr * cosf(a);
    py[k] = cy + rr * sinf(a);
  }
  lv_draw_triangle_dsc_t d;
  for (int k = 0; k < 10; k++) {
    int j = (k + 1) % 10;
    lv_draw_triangle_dsc_init(&d);
    d.color = c;
    d.opa = LV_OPA_COVER;
    d.p[0].x = cx; d.p[0].y = cy;
    d.p[1].x = px[k]; d.p[1].y = py[k];
    d.p[2].x = px[j]; d.p[2].y = py[j];
    lv_draw_triangle(L, &d);
  }
}
lv_color_t starGold() { return lv_color_make(255, 204, 51); }
void drawStar(int cx, int cy, int r, bool filled, lv_color_t hole) {
  starShape(cx, cy, r, starGold());
  if (!filled) starShape(cx, cy + 1, r * 0.62f, hole);
}
Rect findRect() { return {W - 474, 10, 120, HEADER - 20}; }  // the list header's Find, left of the star
Rect testedRect() { return {W - 588, 10, 100, HEADER - 20}; }  // an Acorn list's tick, left of Find
Rect favRect() { return {W - 340, 10, 110, HEADER - 20}; }   // the list header's star, left of the count
Rect favDetailRect() { return {W - 700, 10, 100, HEADER - 20}; }   // a title's star, left of Controls

float maxScroll() { return std::max(0.0f, (float)vis.size() * ROW - (H - HEADER)); }
int stripH() { return (H - HEADER - 24) / 3; }
Rect upRect() { return {W - STRIP + 6, HEADER + 6, STRIP - 12, stripH()}; }
Rect azRect() { return {W - STRIP + 6, HEADER + 6 + (stripH() + 6), STRIP - 12, stripH()}; }
Rect downRect() { return {W - STRIP + 6, HEADER + 6 + 2 * (stripH() + 6), STRIP - 12, stripH()}; }

void drawList() {
  Section &s = secs[cur];
  int64_t tp = esp_timer_get_time();
  auto part = [&](int i) { int64_t t = esp_timer_get_time(); partUs[i] += t - tp; tp = t; };
  int n = vis.size();
  // only the background the rows leave uncovered (no overdraw: every full-screen fill costs memory bandwidth)
  int rowsEnd = HEADER + n * ROW - (int)scroll;
  if (rowsEnd < H) fill(0, std::max(rowsEnd, HEADER), W - STRIP, H - std::max(rowsEnd, HEADER), C_BG);
  part(0);
  if (!n && !findKey.empty()) {
    text(40, 300, "Nothing matches.", F2, C_DIM);
    text(40, 360, favOnly ? "Only favourites are searched: tap the star for all." : "Tap Find to change the search.", F1, C_DIM);
  } else if (!n && favOnly) {
    text(40, 300, "No favourites here yet.", F2, C_DIM);
    text(40, 360, favsLoaded() ? "Open a title and tap its star." : "Reading the list from the Pico...", F1, C_DIM);
  } else if (!n && testedOnly) {
    text(40, 300, "Nothing marked as tested yet.", F2, C_DIM);
  } else if (!n && cur >= ACORN0) {
    bool looked = cur == C64S && multisyncC64Looked();
    text(40, 300, looked ? "No games yet." : "Not copied yet.", F2, C_DIM);
    text(40, 360, looked ? "Add them with the phone app or the web launcher."
                         : "The list comes from the board's card by itself (WiFi is quickest).", F1, C_DIM);
  } else if (!n) {
    text(40, 300, "Nothing here yet.", F2, C_DIM);
    text(40, 360, "The list comes from the board's card by itself.", F1, C_DIM);
  }
  int first = std::max(0, (int)(scroll / ROW)), last = std::min(n - 1, (int)((scroll + H - HEADER) / ROW));
  for (int i = std::max(0, first - 6); i <= std::min(n - 1, last + 10); i++)  // prefetch around the view first,
    if (i < first || i > last) iconFor(visSec(i), secs[visSec(i)].entries[visIdx(i)].id);  // so the visible rows stay newest
  for (int i = first; i <= last; i++) {
    const Entry &e = secs[visSec(i)].entries[visIdx(i)];
    int y = HEADER + i * ROW - (int)scroll;
    part(3);
    fill(0, y, W - STRIP, ROW, i & 1 ? C_ROW_B : C_ROW_A);
    part(1);
    if (const lv_image_dsc_t *img = iconFor(visSec(i), e.id)) image(img, 12, y + (ROW - ICON_H) / 2);
    else fill(12, y + 8, ICON_W, ICON_H - 8, C_BTN);
    part(2);
    bool bad = strchr(e.flags, 'U');
    std::string tags;  // right-aligned on the second line
    if (strchr(e.flags, 'A')) tags = "AGA";
    if (bad) tags += tags.empty() ? "UNSUPPORTED" : "  UNSUPPORTED";
    bool second = e.sub[0] || !tags.empty();
    int tx = 12 + ICON_W + 20, tw = W - STRIP - tx - 16;
    textFit(tx, second ? y + 14 : y + (ROW - lineH(F2)) / 2, e.title, F2, bad ? C_DIM : C_TEXT, tw);
    int tagW = tags.empty() ? 0 : textW(tags, F1);
    if (e.sub[0]) textFit(tx, y + 62, e.sub, F1, C_DIM, tw - tagW - 20);
    if (!tags.empty()) text(W - STRIP - 16 - tagW, y + 62, tags, F1, bad ? C_WARN : C_ACCENT);
    if (visSec(i) >= ACORN0 && strchr(e.flags, 'T')) text(W - STRIP - 16 - textW("tested", F1), y + 62, "tested", F1, C_ACCENT);
    if (!favOnly && favOf(visSec(i), visIdx(i))) drawStar(W - STRIP - 30, y + 30, 14, true, C_BG);
  }
  part(3);
  bool acornList = cur >= ACORN0 && cur < C64S;
  int room = (acornList ? testedRect().x : findRect().x) - 176;
  if (findKey.empty()) header(s.name, std::to_string(n) + (favOnly ? " favourites" : " items"), room);
  else header(std::string(findAll ? "All" : s.name) + ": " + findText, std::to_string(n) + " found", room);
  button(findRect(), "Find", F2, !findKey.empty());
  if (acornList) button(testedRect(), LV_SYMBOL_OK, F2, testedOnly);
  if (cur != C64S) {
    Rect r = favRect();
    fill(r.x, r.y, r.w, r.h, favOnly ? starGold() : C_BTN, 12);
    frame(r.x, r.y, r.w, r.h, C_TEXT, 12);
    if (favOnly) starShape(r.x + r.w / 2, r.y + r.h / 2 + 2, 24, C_BG);
    else drawStar(r.x + r.w / 2, r.y + r.h / 2 + 2, 24, true, C_BTN);
  }
  fill(W - STRIP, HEADER, STRIP, H - HEADER, C_BG);
  button(upRect(), "^", F3);
  button(azRect(), "A-Z", F2);
  button(downRect(), "v", F3);
  if (maxScroll() > 0) {  // scroll position marker
    int th = 60, ty = HEADER + 4 + (int)((H - HEADER - th - 8) * scroll / maxScroll());
    fill(W - 6, ty, 6, th, C_ACCENT);
  }
  part(4);
}

// ---------- A-Z jump ----------
Rect letterRect(int i) {
  int ch = (H - HEADER - 36) / 4, cw = (W - 24) / 7;
  return {12 + (i % 7) * cw, HEADER + 12 + (i / 7) * (ch + 6), cw - 10, ch};
}
char letterOf(int i) { return i == 0 ? '#' : 'A' + i - 1; }

void drawLetters() {
  fill(0, 0, W, H, C_BG);
  for (int i = 0; i < 27; i++) button(letterRect(i), std::string(1, letterOf(i)), F3);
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
    if ((letter == '#' && !isLetter) || (isLetter && c >= letter && letter != '#')) {
      idx = i;
      break;
    }
  }
  if (idx >= n) idx = n - 1;
  scroll = std::clamp((float)idx * ROW, 0.0f, maxScroll());
}

// ---------- detail ----------
struct Detail {
  std::string title, developer, publisher, year, description, profile, unsupported, warn;
  std::string key, defProfile;   // override key (folder/title) and the profile without an override
  bool machineEditable = false;  // games pick their machine; a Workbench defines its own
  std::vector<std::string> diskPaths, diskLabels, hdd;
  std::vector<std::pair<char, int>> options;
  int disks = 0, entry = -1;
  bool aga = false, hasShot = false;
  float scroll = 0;
  int textH = 0;
  int manualPages = 0;  // the manual's pages on the card (<NNNN>m/001.jpg ..., tools/fetch_manuals.py)
  std::string manualLabel;
  // its WHDLoad version on games.hdf (the card's "whd" block, tools/build_esp32_card.py): the hard-disk Workbench's
  // machine and disks, the launch floppy, and per WHDLoad icon its name and the Pico's whd command
  std::string whdProfile, whdAdf;
  std::vector<std::string> whdHdd, whdNames, whdCmds;
  std::vector<std::pair<char, int>> whdOptions;
  int whdSel = 0;
  // a newer slave: its update floppy on the Tang's card (tools/build_whdupdate_disks.py) and "slave: old -> new"
  std::string whdUpdAdf, whdUpdText;
  bool whdUpdDone = false;  // already sent from this screen once: the button says "Update again"
  // the floppy's done marker, read from the Pico (whddone): 1 done, 0 not done, -1 unknown (older floppy or Pico)
  int whdUpdState = -1;
  bool whdUpdJust = false;      // sent just now: the Amiga is (probably) doing it
  int64_t whdCheckAt = 0;       // next marker read (ms), 0 = none due
  int64_t whdWatchUntil = 0;    // after sending: read every 5 s until then (3 minutes)
  // its own floppy drive count (1-4, 0 none: its machine's, else one per disk) and disk plan (per drive: a disk index,
  // -1 empty, -2 one of My disks named in planMy), from the list's "drives" / "plan" (2026-12-14, as the web launcher)
  int drivesOwn = 0;
  std::vector<int> planOwn;
  std::vector<std::string> planMy;
};
Detail det;

// Slave updates done from this screen: /launcher/whdupdated.txt, one game key per line. The card's "u" block stays
// until the PC learns of the update; it only changes the button to "Update again" (twice just copies the slave again).
constexpr const char *WHD_UPDATED = SD_ROOT "/launcher/whdupdated.txt";
bool whdUpdated(const std::string &key) {
  FILE *f = fopen(WHD_UPDATED, "r");
  if (!f) return false;
  char line[200];
  bool found = false;
  while (!found && fgets(line, sizeof line, f)) {
    line[strcspn(line, "\r\n")] = 0;
    found = key == line;
  }
  fclose(f);
  return found;
}
void markWhdUpdated(const std::string &key) {
  if (FILE *f = fopen(WHD_UPDATED, "a")) {
    fprintf(f, "%s\n", key.c_str());
    fclose(f);
  }
}
Pic cover, shot, manPic;
int manPage = 1;  // the manual page shown, from 1
float manScroll = 0;  // how far down that page (its own: the games list keeps its place)
int dfSel = 0;  // the drive the disk picker acts on (0 = DF0 ... 3 = DF3)
bool mdPlan = false;  // My disks opened from a title's Disks page before Play: a tap plans the disk
// What is in each drive, as last set from this screen. It belongs to the drives, not to the entry being viewed, so it
// survives leaving and reopening an entry. The screen never reads the drives back from the Pico.
struct DriveState {
  int sec = -1, entry = -1;  // which entry the disk belongs to (-1 none)
  int disk = -1;             // index within that entry, -1 empty, -2 blank disk, -3 another (one of My disks)
  std::string path;          // on the Pico's card, as `drives` reports it ("" empty or not known)
  std::string desc = "unknown";
} drives[4];
bool writeEnabled = false;  // floppy writing (one setting for all drives); Play restores protection
JsonDocument overrides;

void freeDetail() {
  cover.release();
  shot.release();
  manPic.release();
}

// ---------- floppy drives and the disk plan (2026-12-14, as web/server.py drives_why / plan_of, esp32/src/ui.cpp) ----------
// A title's drives: its own count, else its machine's ("D"), else one per disk up to 4 (a Workbench or hard-disk title 2).
// Its plan: which disk Play puts in each drive (disk index, -1 empty, -2 one of My disks), its own where it has one,
// else disk k in DF(k), a disk never twice.
struct Slot {
  int disk = -1;
  std::string my;
  bool operator==(const Slot &o) const { return disk == o.disk && my == o.my; }
};

int drivesNow(bool own = true) {
  if (own && det.drivesOwn >= 1 && det.drivesOwn <= 4) return det.drivesOwn;
  if (int m = machineDrives(det.profile)) return m;
  if (!det.machineEditable || !det.hdd.empty()) return 2;
  return std::max(1, std::min(4, (int)det.diskPaths.size()));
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
    for (int e = 0; e < n; e++)
      if (set[e] && p[e].disk == d) used = true;
    p[d].disk = d < disks && !used ? d : -1;
  }
  return p;
}

// "1" or "A" reads "Disk 1" / "Disk A"; a named disk (Workbench's Extras) keeps its name
std::string diskName(std::string l) {
  while (!l.empty() && l.back() == ' ') l.pop_back();
  while (!l.empty() && l.front() == ' ') l.erase(0, 1);
  return l.size() <= 2 ? "Disk " + l : l;
}

std::string slotDesc(const Slot &sl) {
  if (sl.disk == -2) return "my disk \"" + sl.my + "\"";
  if (sl.disk >= 0 && sl.disk < (int)det.diskLabels.size()) return diskName(det.diskLabels[sl.disk]);
  return "empty";
}

// Before Play the Disks page shows and changes the plan; while the title runs (one of its disks in a drive) the drives.
bool disksLive() {
  for (int d = 0; d < 4; d++)
    for (const std::string &p : det.diskPaths)
      if (!drives[d].path.empty() && drives[d].path == p) return true;
  return false;
}

// The title's own drives and plan: on this screen now, and into the list in the background (every device sees it).
// A plan that is the default again, or a count that is, is not kept.
void saveDrives(int own, const std::vector<Slot> &plan) {
  if (!libsyncActive()) return showToast("No title list on the Pico: not saved");
  det.drivesOwn = own;
  if (drivesNow(false) == own) det.drivesOwn = 0;
  det.planOwn.clear();
  det.planMy.clear();
  std::vector<Slot> def = planNow(false);
  bool isDef = plan.size() == def.size();
  for (size_t i = 0; isDef && i < plan.size(); i++)
    if (!(plan[i] == def[i])) isDef = false;
  std::string json;
  if (!plan.empty() && !isDef) {
    JsonDocument d;
    JsonArray a = d.to<JsonArray>();
    for (const Slot &sl : plan) {
      det.planOwn.push_back(sl.disk);
      det.planMy.push_back(sl.my);
      if (sl.disk == -2) a.add(sl.my);
      else a.add(sl.disk);
    }
    serializeJson(d, json);
  }
  const Entry &e = secs[cur].entries[det.entry];
  libsyncSetDrives(secs[cur].dir, e.id, e.folder, det.drivesOwn, json);
  dirty = true;
}

// The title page's update floppy marker: read when the page opens (as soon as the Pico is free) and every 5 s after
// sending, for 3 minutes; the page redraws when it changes.
void whdUpdTick() {
  static FetchState lastFs = FETCH_IDLE;
  FetchState fs = picoWhdDoneState();
  if (fs != lastFs) {
    lastFs = fs;
    PicoWhdDone u = picoWhdDoneSnapshot();
    if (fs == FETCH_DONE && u.adf == det.whdUpdAdf && !det.whdUpdAdf.empty()) {
      if (u.state != det.whdUpdState) dirty = page == DETAIL || dirty;
      if (u.state == 1) {
        det.whdUpdJust = false, det.whdWatchUntil = 0;
        if (page == DETAIL && libsyncActive()) {  // into the title list, so no device offers it again
          const Entry &e = secs[cur].entries[det.entry];
          libsyncWhdDone(secs[cur].dir, e.id, e.folder);
          det.whdUpdAdf.clear();  // no "Update again": the list now says updated
          dirty = true;
        }
      }
      if (u.state >= 0 || !det.whdUpdJust) det.whdUpdState = u.state;
    }
  }
  if (page != DETAIL || det.whdUpdAdf.empty() || !det.whdCheckAt || nowMs() < det.whdCheckAt || !picoAvailable()) return;
  if (!picoWhdDoneFetch(det.whdUpdAdf)) {  // busy (a Play, another read): try again shortly
    det.whdCheckAt = nowMs() + 1000;
    return;
  }
  det.whdCheckAt = det.whdWatchUntil > nowMs() ? nowMs() + 5000 : 0;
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
      det.profile = ov ? ov : det.defProfile;
      det.machineEditable = strcmp(s.dir, "workbench") != 0;
      if (!det.machineEditable) {
        det.profile = pr ? pr : "A1200";
        det.description = d["about"] | "";
      }
      for (JsonVariant k : d["disks"].as<JsonArray>()) {
        det.diskPaths.push_back(k["p"] | "");
        det.diskLabels.push_back(k["l"] | "");
      }
      for (JsonVariant h : d["hdd"].as<JsonArray>()) det.hdd.push_back(h.as<const char *>());
      for (JsonPair kv : d["options"].as<JsonObject>()) det.options.push_back({kv.key().c_str()[0], kv.value().as<int>()});
      det.drivesOwn = d["drives"] | 0;
      if (det.drivesOwn < 1 || det.drivesOwn > 4) det.drivesOwn = 0;
      for (JsonVariant v : d["plan"].as<JsonArray>()) {
        if (v.is<const char *>()) {
          det.planOwn.push_back(-2);
          det.planMy.push_back(v.as<const char *>());
        } else {
          int k = v | -1;
          det.planOwn.push_back(k >= -1 && k < (int)det.diskPaths.size() ? k : -1);
          det.planMy.push_back("");
        }
      }
      det.manualPages = d["manual"]["pages"] | 0;
      det.manualLabel = d["manual"]["label"] | "Manual";
      JsonObject w = d["whd"];
      if (!w.isNull()) {
        det.whdProfile = w["profile"] | "A1200";
        det.whdAdf = w["adf"] | "Launcher/whdlaunch.adf";
        for (JsonVariant h : w["hdd"].as<JsonArray>()) det.whdHdd.push_back(h.as<const char *>());
        for (JsonPair kv : w["options"].as<JsonObject>()) det.whdOptions.push_back({kv.key().c_str()[0], kv.value().as<int>()});
        for (JsonVariant l : w["l"].as<JsonArray>()) {
          det.whdNames.push_back(l["n"] | "");
          det.whdCmds.push_back(l["c"] | "");
        }
        if (!w["u"].isNull()) {
          det.whdUpdAdf = w["u"]["adf"] | "";
          det.whdUpdText = w["u"]["t"] | "";
          det.whdUpdDone = whdUpdated(det.key);
          det.whdCheckAt = 1;   // read the marker as soon as the Pico is free (whdUpdTick)
        }
      }
    }
    free(j);
  }
  // the 10" art (.cvh/.sch, at the size shown) when the card has it, else the small screens' art enlarged
  if (!loadJpeg(entryPath(s, e.id, ".cvh"), 1, cover)) loadJpeg(entryPath(s, e.id, ".cvr"), 2, cover);
  det.hasShot = fileExists(entryPath(s, e.id, ".sch")) || fileExists(entryPath(s, e.id, ".scr"));
  page = DETAIL;
}

Rect playRect() { return {W - 280, H - BAR + 12, 264, BAR - 24}; }
// PLAY only for something it can boot: floppy disks, a hard disk of its own, or a Workbench (as the web launcher).
// A WHDLoad-only title ("disks": []) has Play WHDLoad only: PLAY booted an empty A500 to the Kickstart screen
// (Steve's "Dizzy: Spellbound", 2026-12-18).
bool canPlay() { return !det.diskPaths.empty() || !det.hdd.empty() || !det.machineEditable; }
// Play WHDLoad: a strip above the bar, only for a game with a WHDLoad version (the bar is full)
int whdStrip() { return det.whdCmds.empty() ? 0 : 72; }
Rect whdPlayRect() { return {W - 280, H - BAR - 62, 264, 52}; }
Rect whdPickRect() { return {W - 280 - 16 - 360, H - BAR - 62, 360, 52}; }
Rect whdUpdRect() { return {24, H - BAR - 62, 280, 52}; }  // Update slave: in place of the strip's label

// The buttons left of Play, nearest first: only those that apply to this entry.
enum BarBtn { B_SHOT, B_DISKS, B_MACH, B_MAN };
struct BarItem {
  BarBtn id;
  Rect r;
};
std::vector<BarItem> barButtons() {
  std::vector<BarBtn> ids;
  if (det.hasShot) ids.push_back(B_SHOT);
  if (det.manualPages > 0) ids.push_back(B_MAN);
  ids.push_back(B_DISKS);
  if (det.machineEditable) ids.push_back(B_MACH);
  std::vector<BarItem> out;
  int x = canPlay() ? playRect().x - 16 : W - 16;  // no PLAY: the others move up to the corner
  for (BarBtn id : ids) {
    // all four fit left of Play: "Machine: A1200 4MB" needs the most width
    int w = id == B_MACH ? 300 : id == B_MAN ? 220 : 200;
    x -= w;
    out.push_back({id, {x, H - BAR + 12, w, BAR - 24}});
    x -= 16;
  }
  return out;
}

void drawDetail() {
  fill(0, 0, W, H, C_BG);
  // scrolling text first; the header and bottom bar are drawn over its edges
  int x = 300, y = HEADER + 16 - (int)det.scroll, w = W - x - 24;
  y += wrapText(x, y, det.title, F3, C_TEXT, w) + 12;
  auto line = [&](const char *label, const std::string &v) {
    if (v.empty()) return;
    text(x, y, label, F1, C_DIM);
    text(x + 170, y, v, F1, C_TEXT);
    y += 32;
  };
  line("Developer", det.developer);
  line("Publisher", det.publisher);
  line("Year", det.year);
  line("Machine", det.profile);
  line("Disks", std::to_string(det.disks) + (det.aga ? "  (AGA)" : ""));
  if (!det.unsupported.empty()) y += wrapText(x, y + 4, "UNSUPPORTED: " + det.unsupported, F1, C_WARN, w) + 12;
  if (!det.warn.empty()) y += wrapText(x, y + 4, det.warn, F1, C_WARN, w) + 12;
  if (!det.whdUpdText.empty() && !det.whdUpdAdf.empty()) {
    const char *head = det.whdUpdState == 1 ? "Up to date: the Amiga has this update. "
                       : det.whdUpdJust     ? "Update in progress: see the Amiga for the patch progress. "
                       : det.whdUpdState == 0 ? (det.whdUpdDone ? "Sent earlier but not finished on the Amiga: "
                                                                : "Newer WHDLoad slave: ")
                       : det.whdUpdDone     ? "WHDLoad slave update sent from this screen earlier: "
                                            : "Newer WHDLoad slave: ";
    bool dim = det.whdUpdState == 1 || (det.whdUpdDone && !det.whdUpdJust && det.whdUpdState == -1);
    y += wrapText(x, y + 4, head + det.whdUpdText, F1, dim ? C_DIM : C_ACCENT, w) + 12;
  }
  y += 16;
  y += wrapText(x, y, det.description, FB, C_TEXT, w);
  det.textH = y + (int)det.scroll - (HEADER + 16);

  // cover (or the icon when there is no art)
  if (cover.ok()) image(&cover.dsc, 24, HEADER + 16);
  else if (const lv_image_dsc_t *img = iconFor(cur, secs[cur].entries[det.entry].id)) image(img, 24 + 84, HEADER + 60);
  header(secs[cur].name, std::to_string(det.entry + 1) + "/" + std::to_string(secs[cur].entries.size()));
  button(keysDetailBtn(), "Keyboard", F1);
  button(controlsDetailBtn(), "Controls", F1);
  {  // the favourite star: filled gold when it is one, a gold outline when not
    Rect r = favDetailRect();
    fill(r.x, r.y, r.w, r.h, C_BTN, 12);
    frame(r.x, r.y, r.w, r.h, C_TEXT, 12);
    drawStar(r.x + r.w / 2, r.y + r.h / 2 + 2, 24, isFav(favKey(det.entry)), C_BTN);
  }
  fill(0, H - BAR, W, BAR, C_HEAD);
  for (const BarItem &b : barButtons()) {
    if (b.id == B_SHOT) button(b.r, "Screenshot", F1);
    else if (b.id == B_MAN) button(b.r, "Instructions", F1);
    else if (b.id == B_DISKS)
      button(b.r, det.diskPaths.size() > 1 ? "Disks: " + std::to_string(det.diskPaths.size()) : std::string("Drives"), F1);
    else button(b.r, "Machine: " + det.profile, F1);
  }
  bool bad = !det.unsupported.empty();
  if (canPlay()) button(playRect(), bad ? "Can't play" : "PLAY", bad ? F1 : F2, !bad);
  if (whdStrip()) {
    fill(0, H - BAR - whdStrip(), W, whdStrip(), C_BG);
    if (!det.whdUpdAdf.empty())
      button(whdUpdRect(), det.whdUpdState == 1 || (det.whdUpdDone && det.whdUpdState == -1) ? "Update again" : "Update slave", F1);
    else text(24, H - BAR - 50, "From the hard disk:", F1, C_DIM);
    if (det.whdCmds.size() > 1) button(whdPickRect(), det.whdNames[det.whdSel] + "  >", F1);
    button(whdPlayRect(), "Play WHDLoad", F1, true);
  }
}

float detailMax() { return std::max(0.0f, (float)det.textH - (H - HEADER - BAR - whdStrip() - 20)); }

void drawPlayOverlay() {
  PlayState st = playState();
  if (st == PLAY_IDLE) return;
  int bh = 560, by = (H - bh) / 2, bx = 100, bw = W - 200;
  lv_color_t edge = st == PLAY_FAILED ? C_WARN : C_ACCENT;
  fill(bx, by, bw, bh, C_BG, 20);
  frame(bx, by, bw, bh, edge, 20, 4);
  textFit(bx + 30, by + 24, playHeading(), F2, edge, bw - 60);
  std::string subject = playSubject();
  textFit(bx + 30, by + 76, subject.empty() ? det.title : subject, F1, C_TEXT, bw - 60);
  std::vector<String> log = playLog();
  int rows = 12, first = log.size() > (size_t)rows ? log.size() - rows : 0, y = by + 120;
  for (size_t i = first; i < log.size(); i++, y += 30)
    textFit(bx + 30, y, log[i], F1, startsWith(log[i], "ERROR") || startsWith(log[i], "usage") ? C_WARN : C_DIM, bw - 60);
  if (st == PLAY_RUNNING) textFit(bx + 30, by + bh - 50, playStatus(), F1, C_ACCENT, bw - 60);
  else if (st == PLAY_FAILED) text(bx + 30, by + bh - 50, "Tap to close", F1, C_TEXT);
}

// ---------- disks ----------
// The Disks page as the web launcher's (2026-12-14): labelled rows "Number of Floppy Drives" 1-4, "Configure Drive"
// DF0.., "Game Disks" (Disk 1, Disk 2...; Empty before Play), "My Disks" (as many as fit, then More...). Before Play
// (none of the title's disks in a drive) a tap changes the plan, which disk Play puts in each drive (saved in the list);
// while the title runs it puts the disk in now, Eject leaves the drive empty. My disks keeps its DF buttons in the header.
constexpr int LBL_W = 300;  // the row labels' column
int dfCount() {  // the DF buttons: the title's drives; My disks from the landing: the drives the Amiga has now
  if (page == MYDISKS && !mdPlan) {
    int n = picoDisksSnapshot().driveCount;
    return n >= 1 && n <= 4 ? n : 2;
  }
  return drivesNow();
}
Rect dfRect(int d) {
  if (page == DISKS) return {LBL_W + d * 150, HEADER + 96, 140, 64};
  int n = dfCount();
  return {W - n * 145 - 10 + d * 145, 10, 135, HEADER - 20};
}
Rect dfHit(int d) {
  if (page == DISKS) return {LBL_W + d * 150, HEADER + 92, 150, 72};
  int n = dfCount();
  return {W - n * 145 - 15 + d * 145, 0, 145, HEADER + 16};
}
Rect ejectRect() { return {12, H - BAR + 12, (W - 36) / 2, BAR - 24}; }
Rect blankRect() { return {24 + (W - 36) / 2, H - BAR + 12, (W - 36) / 2, BAR - 24}; }
Rect writeRect() { return {W - 436, H - BAR - 84, 420, 68}; }
bool countRow() { return det.machineEditable && !det.diskPaths.empty(); }
Rect countRect(int i) { return {LBL_W + i * 110, HEADER + 16, 100, 64}; }  // Number of Floppy Drives 1 2 3 4
int disksTop() { return HEADER + 176; }
int myRowY() { return H - BAR - 96 - 76; }  // above the caption line and the bottom bar

// n cells: the title's disks, plus Empty before Play
Rect diskCell(int i, int n) {
  int cols = 5, rows = (n + cols - 1) / cols;
  int avail = myRowY() - 12 - disksTop();
  int ch = std::min(90, (avail - (rows - 1) * 10) / std::max(rows, 1)), cw = (W - LBL_W - 12) / cols;
  return {LBL_W + (i % cols) * cw, disksTop() + (i / cols) * (ch + 10), cw - 10, ch};
}

// The My Disks row: name buttons as many as fit, the last "More..." when they do not all fit (name "" = More...).
std::vector<std::pair<Rect, std::string>> myButtons() {
  std::vector<std::pair<Rect, std::string>> out;
  const std::vector<std::string> &names = picoDisksSnapshot().list.names;
  int x = LBL_W, y = myRowY(), right = W - 12, moreW = 150;
  for (size_t i = 0; i < names.size(); i++) {
    int w = std::min(300, textW(names[i], F1) + 40);
    bool last = i + 1 == names.size();
    if (x + w > right - (last ? 0 : moreW + 10)) {
      out.push_back({{x, y, moreW, 64}, ""});
      return out;
    }
    out.push_back({{x, y, w, 64}, names[i]});
    x += w + 10;
  }
  return out;
}

// The OTHER drive this disk of the entry is in (-1 none): in the plan, or (while it runs) in the drives. One image must
// never be in two drives: the Pico then maps the same sectors to both, the Amiga sees two disks with one name, and
// ejecting one left the other invisible. By path above all (2026-12-05): the Pico's `drives` reply gives only paths.
int otherDrive(int disk) {
  if (!disksLive()) {
    std::vector<Slot> p = planNow();
    for (int d = 0; d < (int)p.size(); d++)
      if (d != dfSel && p[d].disk == disk) return d;
    return -1;
  }
  for (int d = 0; d < 4; d++) {
    if (d == dfSel) continue;
    const DriveState &o = drives[d];
    if (disk >= 0 && disk < (int)det.diskPaths.size() && !o.path.empty() && o.path == det.diskPaths[disk]) return d;
    if (o.sec == cur && o.entry == det.entry && o.disk == disk) return d;
  }
  return -1;
}

void drawDisks() {
  fill(0, 0, W, H, C_BG);
  int n = det.diskPaths.size(), nd = drivesNow();
  bool live = disksLive();
  std::vector<Slot> plan = planNow();
  if (dfSel >= nd) dfSel = 0;
  auto label = [](int y, const std::string &t) { text(20, y + (64 - lineH(F1)) / 2, t, F1, C_TEXT); };
  if (countRow()) {
    label(HEADER + 16, "Number of Floppy Drives");
    for (int i = 0; i < 4; i++) {
      bool on = i + 1 == nd;
      button(countRect(i), std::to_string(i + 1), F2, on);
      if (on && det.drivesOwn) {  // its own choice, not its default
        Rect r = countRect(i);
        fill(r.x, r.y + r.h - 6, r.w, 6, C_WARN, 2);
      }
    }
  }
  label(HEADER + 96, "Configure Drive");
  for (int d = 0; d < nd; d++) button(dfRect(d), "DF" + std::to_string(d), F2, d == dfSel);
  label(disksTop(), "Game Disks");
  if (!n) text(LBL_W, disksTop() + 20, "No floppy disks in this entry.", F1, C_DIM);
  int cells = n + (live || !n ? 0 : 1);  // + Empty, before Play
  for (int i = 0; i < cells; i++) {
    Rect cell = diskCell(i, cells);
    if (i == n) {
      button(cell, "Empty", F2, dfSel < (int)plan.size() && plan[dfSel].disk == -1);
      continue;
    }
    std::string lab = diskName(det.diskLabels[i]);
    bool here = live ? (drives[dfSel].sec == cur && drives[dfSel].entry == det.entry && drives[dfSel].disk == i) ||
                           (!drives[dfSel].path.empty() && drives[dfSel].path == det.diskPaths[i])
                     : dfSel < (int)plan.size() && plan[dfSel].disk == i;
    int o = otherDrive(i);
    const lv_font_t *f = textW(lab, F2) <= cell.w - 16 ? F2 : F1;
    if (o < 0) {
      button(cell, lab, f, here);
      continue;
    }
    // two lines, both centred: the disk, and the drive it is in (it cannot go in this drive too)
    button(cell, "", f, here);
    std::string in = "in DF" + std::to_string(o);
    int top = cell.y + (cell.h - (lineH(f) + lineH(F1))) / 2;
    text(cell.x + (cell.w - textW(lab, f)) / 2, top, lab, f, here ? C_BG : C_TEXT);
    text(cell.x + (cell.w - textW(in, F1)) / 2, top + lineH(f), in, F1, here ? C_BG : C_ACCENT);
  }
  label(myRowY(), "My Disks");
  PicoDisks pd = picoDisksSnapshot();
  if (!pd.have)
    text(LBL_W, myRowY() + (64 - lineH(F1)) / 2, picoDisksState() == FETCH_FAILED ? "Cannot read them" : "Reading...", F1, C_DIM);
  else if (pd.list.names.empty())
    text(LBL_W, myRowY() + (64 - lineH(F1)) / 2, "None yet (My disks... makes one)", F1, C_DIM);
  for (const auto &b : myButtons()) {
    if (b.second.empty()) {
      button(b.first, "More...", F1);
      continue;
    }
    bool here = live ? drives[dfSel].path == diskparse::path(b.second) : plan[dfSel].disk == -2 && plan[dfSel].my == b.second;
    button(b.first, b.second, F1, here);
  }
  if (live) {
    textFit(20, H - BAR - 64, "DF" + std::to_string(dfSel) + " now: " + drives[dfSel].desc, F1, C_DIM, W - 480);
    button(writeRect(), writeEnabled ? "Writing: ENABLED" : "Writing: protected", F1, writeEnabled);
  } else
    textFit(20, H - BAR - 64, "Play puts in DF" + std::to_string(dfSel) + ": " + slotDesc(plan[dfSel]) +
                                  (det.planOwn.empty() ? " (the default)" : ""), F1, C_DIM, W - 40);
  fill(0, H - BAR, W, BAR, C_HEAD);
  if (live) button(ejectRect(), "Eject DF" + std::to_string(dfSel), F2);
  else if (!det.planOwn.empty()) button(ejectRect(), "Reset to default", F2);
  button(blankRect(), "My disks...", F2);
  header("Disks", "");
  // its disks are in the drives (it is running): a disk chosen now goes in now, and is not saved in its plan
  if (live) {
    std::string m = "As the game is running: changes are not saved.";
    text(W - 20 - textW(m, F1), (HEADER - lineH(F1)) / 2, m, F1, C_WARN);
  }
}

// A planned drive changed (a disk index, -1 empty, -2 one of My disks): one taken from another drive swaps places.
void planSet(int disk, const std::string &my) {
  std::vector<Slot> p = planNow();
  Slot sl;
  sl.disk = disk;
  sl.my = my;
  if (p[dfSel] == sl) return;
  if (disk != -1)
    for (int d = 0; d < (int)p.size(); d++)
      if (d != dfSel && p[d] == sl) p[d] = p[dfSel];
  p[dfSel] = sl;
  saveDrives(det.drivesOwn, p);
}

void drawShot() {
  fill(0, 0, W, H, C_BG);
  if (shot.ok()) image(&shot.dsc, (W - shot.w) / 2, (H - shot.h) / 2);
  text(20, H - 40, "tap to close", F1, C_DIM);
}

// ---------- the manual: one page at a time, 1200 wide; drag to scroll down a page, Prev / Next to turn ----------
Rect manPrevRect() { return {12, H - BAR + 12, 300, BAR - 24}; }
Rect manNextRect() { return {W - 312, H - BAR + 12, 300, BAR - 24}; }
float manMax() { return std::max(0.0f, (float)manPic.h - (H - HEADER - BAR)); }

void manLoad(int p) {
  manPic.release();
  manPage = std::clamp(p, 1, std::max(det.manualPages, 1));
  char ext[24];
  snprintf(ext, sizeof ext, "m/%03d.jpg", manPage);
  loadJpeg(entryPath(secs[cur], secs[cur].entries[det.entry].id, ext), 1, manPic);
  manScroll = flingV = 0;
}

void drawManual() {
  fill(0, 0, W, H, C_BG);
  if (manPic.ok()) image(&manPic.dsc, (W - manPic.w) / 2, HEADER - (int)manScroll);
  else text(40, HEADER + 40, "This page could not be read from the card.", F1, C_WARN);
  header(det.manualLabel, "Page " + std::to_string(manPage) + "/" + std::to_string(det.manualPages));
  fill(0, H - BAR, W, BAR, C_HEAD);
  if (manPage > 1) button(manPrevRect(), "< Previous", F2);
  if (manPage < det.manualPages) button(manNextRect(), "Next >", F2);
  textFit(330, H - BAR + 32, det.title, F1, C_DIM, W - 660);
}

// ---------- the Pico's WiFi: saved networks, networks in range, on-screen keyboard ----------
// Reading is done by picofetch.cpp in the background; changing anything (connect, join, forget) goes through the
// progress overlay (play.hpp opStart), so a join that takes half a minute is shown and can be waited out.
constexpr int WROW = 72;  // list row height on the WiFi pages
int wTop() { return HEADER + 110; }  // the list starts below the status block
int wListH() { return H - BAR - wTop(); }
std::string wsel;            // selected network name (saved list or scan list)
int64_t forgetArmedAt = 0;   // Forget needs a second tap within a few seconds
Page kbBack = WIFI;          // where the keyboard page returns to
std::string kbSsid, kbText;  // network being joined / what is typed
bool kbAskSsid = false;      // typing the network name (an "Other network"), then the password
bool kbDisk = false;         // naming a new disk for My disks instead
bool kbSearch = false;       // typing a search (kbFindAll: over every section)
bool kbFindAll = false;
int kbFound = 0;             // titles the search typed so far finds (shown as it is typed)
bool kbShift = false, kbSymbols = false, kbShow = false;
bool wifiOpActive = false;   // a WiFi change is running or its overlay is showing
bool kbName = false;         // first-run: naming a new system
bool kbFirstPass = false;    // first-run: the screen's password for the Pico's network
bool firstRun = false;       // no wifi.json: the setup pages instead of the landing page
bool frOpActive = false;     // first-run: the 'name' command is running or showing
void frFinish(const std::string &ssid, const std::string &pass);  // first-run setup, below
void frSkipWifi();
void frNameSubmit(const std::string &name);
void sysRenameSubmit(const std::string &name);  // the System page, below

enum KeyId { K_CHAR, K_SHIFT, K_BKSP, K_LAYER, K_SHOW, K_OK };
struct Key {
  Rect r;
  KeyId id;
  char c;
  std::string label;
};

void buildKeys(std::vector<Key> &ks) {
  ks.clear();
  const int top = HEADER + 116, gap = 10, rows = 5;
  const int kh = std::min(110, (H - top - 12) / rows - gap), unit = (W - 24) / 10;
  auto add = [&](int row, float x0, float units, KeyId id, char c, const std::string &label) {
    ks.push_back({{12 + (int)(x0 * unit), top + row * (kh + gap), (int)(units * unit) - gap, kh}, id, c, label});
  };
  const char *r0 = kbSymbols ? "!@#$%^&*()" : "1234567890";
  const char *r1 = kbSymbols ? "-_=+[]{}\\|" : "qwertyuiop";
  const char *r2 = kbSymbols ? "`~:'\"<>?/" : "asdfghjkl";
  const char *r3 = "zxcvbnm";
  auto shifted = [&](char c) { return (kbShift && !kbSymbols && c >= 'a' && c <= 'z') ? (char)(c - 32) : c; };
  for (int i = 0; i < 10; i++) add(0, i, 1, K_CHAR, r0[i], std::string(1, r0[i]));
  for (int i = 0; i < 10; i++) add(1, i, 1, K_CHAR, shifted(r1[i]), std::string(1, shifted(r1[i])));
  for (int i = 0; i < 9; i++) add(2, 0.5f + i, 1, K_CHAR, shifted(r2[i]), std::string(1, shifted(r2[i])));
  if (!kbSymbols) {
    add(3, 0, 1.5f, K_SHIFT, 0, "Shift");
    for (int i = 0; i < 7; i++) add(3, 1.5f + i, 1, K_CHAR, shifted(r3[i]), std::string(1, shifted(r3[i])));
  }
  add(3, 8.5f, 1.5f, K_BKSP, 0, "Del");
  add(4, 0, 1.5f, K_LAYER, 0, kbSymbols ? "abc" : "?123");
  add(4, 1.5f, 1, K_CHAR, ',', ",");
  add(4, 2.5f, 3.5f, K_CHAR, ' ', "space");
  add(4, 6, 1, K_CHAR, '.', ".");
  bool plain = kbAskSsid || kbDisk || kbName || kbSearch;  // nothing to hide
  if (!plain) add(4, 7, 1.5f, K_SHOW, 0, kbShow ? "Hide" : "Show");
  add(4, plain ? 7 : 8.5f, plain ? 3 : 1.5f, K_OK, 0,
      kbSearch ? "Show" : kbName ? (firstRun ? "Name it" : "Rename") : kbFirstPass ? "Save" : kbDisk ? "Create" :
      kbAskSsid ? "Next" : "Join");
}

void drawKeyboard() {
  fill(0, 0, W, H, C_BG);
  if (kbSearch) header(kbFindAll ? std::string("Search all titles") : std::string("Search ") + secs[cur].name,
                       kbText.empty() ? std::string() : std::to_string(kbFound) + " found");
  else if (kbDisk) header("Name the new disk (DF" + std::to_string(dfSel) + ")", "1-30 chars");
  else if (kbName) header(firstRun ? "Name this system" : "Rename this system", "1-20 chars");
  else if (kbFirstPass) header("Password for " + kbSsid, "8-63 chars");
  else header(kbAskSsid ? "Network name" : "Join " + kbSsid, kbAskSsid ? "1-32 chars" : "8-63 chars");
  Rect f = {12, HEADER + 16, W - 24, 84};
  fill(f.x, f.y, f.w, f.h, C_ROW_A, 12);
  frame(f.x, f.y, f.w, f.h, C_ACCENT, 12);
  std::string shown = (kbAskSsid || kbDisk || kbName || kbSearch || kbShow) ? kbText : std::string(kbText.size(), '*');
  shown += "_";
  while (shown.size() > 1 && textW(shown, F2) > f.w - 40) shown.erase(0, 1);  // show the end of a long entry
  text(f.x + 20, f.y + (f.h - lineH(F2)) / 2, shown, F2, C_TEXT);
  std::vector<Key> ks;
  buildKeys(ks);
  for (const Key &k : ks) {
    bool primary = k.id == K_OK || (k.id == K_SHIFT && kbShift) || (k.id == K_SHOW && kbShow);
    button(k.r, k.label, k.label.size() == 1 ? F3 : F2, primary);
  }
}

std::string signalText(int rssi) { return rssi == 0 ? std::string("in use") : std::to_string(rssi) + " dBm"; }

template <typename F>
void drawWifiRows(int count, F row) {
  for (int i = 0; i < count; i++) {
    int y = wTop() + i * WROW - (int)scroll;
    if (y + WROW <= wTop() || y >= H - BAR) continue;
    row(i, Rect{0, y, W, WROW});
  }
}

Rect barRect(int i) {
  int bw = (W - 48) / 3;
  return {12 + i * (bw + 12), H - BAR + 12, bw, BAR - 24};
}

void drawWifiBar(const char *a, const char *b, const char *c, bool bOn) {
  fill(0, H - BAR, W, BAR, C_HEAD);
  button(barRect(0), a, F2);
  if (bOn) button(barRect(1), b, F2);
  else {  // greyed: nothing selected
    Rect r = barRect(1);
    fill(r.x, r.y, r.w, r.h, C_BG, 12);
    frame(r.x, r.y, r.w, r.h, C_DIM, 12);
    text(r.x + (r.w - textW(b, F2)) / 2, r.y + (r.h - lineH(F2)) / 2, b, F2, C_DIM);
  }
  button(barRect(2), c, F2);
}

float wMax(int n) { return std::max(0.0f, (float)n * WROW - wListH()); }

void drawWifiStatus(const PicoWifi &w, FetchState fs) {
  fill(0, HEADER, W, wTop() - HEADER, C_BG);
  if (fs == FETCH_BUSY && !w.haveStatus) return text(20, HEADER + 30, "Reading the Pico's WiFi...", F2, C_DIM);
  if (!w.haveStatus)
    return textFit(20, HEADER + 36, fs == FETCH_FAILED ? "Cannot read: " + w.error : std::string("No answer from the Pico"),
                   F1, C_WARN, W - 40);
  if (w.status.connected) {
    textFit(20, HEADER + 14, "Connected: " + w.status.ssid, F2, C_ACCENT, W - 40);
    const char *link = pico_link_used();
    text(20, HEADER + 62,
         w.status.ip + (w.status.hasRssi ? "   " + std::to_string(w.status.rssi) + " dBm" : std::string()) +
             (*link ? std::string("   via ") + link : std::string()),
         F1, C_DIM);
  } else {
    text(20, HEADER + 14, "Not connected", F2, C_WARN);
    text(20, HEADER + 62, "Pick a saved network and tap Connect", F1, C_DIM);
  }
}

void drawWifi() {
  fill(0, 0, W, H, C_BG);
  PicoWifi w = picoWifiSnapshot();
  FetchState fs = picoWifiState();
  drawWifiRows(w.saved.size(), [&](int i, const Rect &r) {
    const wifiparse::Saved &sv = w.saved[i];
    bool sel = wsel == sv.ssid;
    fill(r.x, r.y, r.w, r.h - 2, sel ? C_BTN_DOWN : (i % 2 ? C_ROW_B : C_ROW_A));
    textFit(20, r.y + (WROW - lineH(F2)) / 2, sv.ssid, F2, C_TEXT, W - 300);
    if (sv.connected) text(W - 220, r.y + (WROW - lineH(F1)) / 2, "connected", F1, C_ACCENT);
    else if (sv.noPassword) text(W - 220, r.y + (WROW - lineH(F1)) / 2, "no password", F1, C_DIM);
  });
  if (w.haveSaved && w.saved.empty()) text(28, wTop() + 30, "No saved networks. Tap Scan / add.", F1, C_DIM);
  drawWifiStatus(w, fs);
  header("Pico WiFi", fs == FETCH_BUSY ? "reading..." : "");
  bool conn = w.haveStatus && w.status.connected;
  drawWifiBar(wsel.empty() ? "Best" : "Connect", "Forget", "Scan / add", !wsel.empty() && !(conn && wsel == w.status.ssid));
}

void drawWscan() {
  fill(0, 0, W, H, C_BG);
  PicoWifi w = picoWifiSnapshot();
  FetchState fs = picoWifiState();
  drawWifiRows(w.found.size(), [&](int i, const Rect &r) {
    const wifiparse::Found &f = w.found[i];
    bool sel = wsel == f.ssid, weak = wifiparse::clearlyNotWpa2(f.security);
    fill(r.x, r.y, r.w, r.h - 2, sel ? C_BTN_DOWN : (i % 2 ? C_ROW_B : C_ROW_A));
    textFit(20, r.y + (WROW - lineH(F2)) / 2, f.ssid, F2, weak ? C_DIM : C_TEXT, W - 440);
    text(W - 400, r.y + (WROW - lineH(F1)) / 2,
         signalText(f.rssi) + (f.saved ? "  saved" : "") + (weak ? "  " + f.security : std::string()), F1,
         f.saved ? C_ACCENT : C_DIM);
  });
  fill(0, HEADER, W, wTop() - HEADER, C_BG);
  if (picoWifiScanning() && fs == FETCH_BUSY) text(20, HEADER + 30, "Scanning...", F2, C_DIM);
  else if (fs == FETCH_FAILED) textFit(20, HEADER + 36, "Cannot scan: " + w.error, F1, C_WARN, W - 40);
  else {
    text(20, HEADER + 14,
         std::to_string(w.found.size()) + (w.found.size() == 1 ? " network" : " networks") + " in range", F2, C_TEXT);
    text(20, HEADER + 62, firstRun ? "The Pico's WiFi: tap one, then Use. Skip = Bluetooth only."
                                   : "Tap one, then Use. Saved ones join with their password.", F1, C_DIM);
  }
  header(firstRun ? "WiFi for the system" : "Networks in range", "");
  drawWifiBar("Rescan", "Use", firstRun ? "Skip" : "Other...", !wsel.empty());
}

void wifiRefresh(bool scan) { picoWifiFetch(scan); }

int wifiCount() {
  PicoWifi w = picoWifiSnapshot();
  return page == WSCAN ? (int)w.found.size() : (int)w.saved.size();
}

void wifiOpen(Page p) {
  page = p;
  scroll = flingV = 0;
  wsel.clear();
  forgetArmedAt = 0;
  dirty = true;
  wifiRefresh(p == WSCAN);
}

std::string q(const std::string &s) { return wifiparse::quote(s); }  // one quoted shell argument

// A change on the Pico (connect, join, forget) with the progress overlay. A join takes up to 25 s a try, the Pico tries
// a network that does not answer three times and then goes back to the old one: up to about 105 s.
bool wifiOp(const std::string &cmd, const std::string &subject, const char *run, const char *ok, const char *fail) {
  if (!picoAvailable()) return showToast("No link to the Pico"), false;
  if (picoWifiState() == FETCH_BUSY) return showToast("Busy, try again"), false;
  if (!opStart({cmd}, subject, subject, run, ok, fail, 120000)) return showToast("Already busy"), false;
  wifiOpActive = true;
  return true;
}

void mdCreate(const std::string &name);  // My disks, below

void kbOpen(const std::string &ssid, Page back) {
  kbSsid = ssid;
  kbText.clear();
  kbAskSsid = ssid.empty();
  kbDisk = false;
  kbName = kbFirstPass = false;
  kbSearch = false;
  kbShift = kbSymbols = false;
  kbShow = true;  // passwords are shown as typed; the Hide key masks them
  kbBack = back;
  page = WKEY;
  dirty = true;
}

// Search: the keyboard counts the matches as it is typed; Show lists them (an empty search: none, back where it began)
int findCount(const std::string &key, bool all) {
  int n = 0;
  for (int sc = all ? groupFrom() : cur; sc <= (all ? groupTo() : cur); sc++)
    for (int i = 0; i < (int)secs[sc].entries.size(); i++)
      if (shown(sc, i) && titlesearch::matchesKey(secs[sc].entries[i].title, key)) n++;
  return n;
}
void findOpen(bool all, bool fromList) {
  if (!fromList) favOnly = testedOnly = false;  // a search from the landing page: all titles (the star is per list)
  kbOpen("x", fromList ? LIST : homePage());
  kbSearch = true;
  kbFindAll = all;
  kbAskSsid = false;
  kbText = fromList ? findText : std::string();  // Find on a list: the search it shows, to change
  kbFound = kbText.empty() ? 0 : findCount(titlesearch::key(kbText), all);
}
void findSubmit() {
  findText = kbText;
  findKey = titlesearch::key(kbText);
  if (findKey.empty()) {
    bool all = kbFindAll;
    findClear();
    page = all ? homePage() : LIST;
  } else {
    findAll = kbFindAll;
    page = LIST;
  }
  rebuildVis();
  scroll = flingV = 0;
  dirty = true;
}

void kbSubmit() {
  if (kbSearch) return findSubmit();
  if (!kbText.empty() && (kbText.front() == ' ' || kbText.back() == ' ')) return showToast("No space at either end");
  if (kbDisk) return mdCreate(kbText);
  if (kbName) return firstRun ? frNameSubmit(kbText) : sysRenameSubmit(kbText);
  if (kbFirstPass) {
    if (kbText.size() < 8 || kbText.size() > 63) return showToast("Password: 8 to 63 characters");
    return frFinish(kbSsid, kbText);
  }
  if (kbAskSsid) {
    if (kbText.size() < 1 || kbText.size() > 32) return showToast("1 to 32 characters");
    kbSsid = kbText;
    kbText.clear();
    kbAskSsid = false;
    kbShow = true;
    kbShift = kbSymbols = false;
    dirty = true;
    return;
  }
  if (kbText.size() < 8 || kbText.size() > 63) return showToast("Password: 8 to 63 characters");
  wifiOp("wifi join " + q(kbSsid) + " " + q(kbText), "Join " + kbSsid, "Joining...", "Joined", "Could not join");
}

bool wifiTap(int x, int y, bool release) {
  if (page == WKEY) {
    if (backHit().hit(x, y)) {
      page = kbBack;
      dirty = true;
      return true;
    }
    std::vector<Key> ks;
    buildKeys(ks);
    for (const Key &k : ks) {
      if (!k.r.hit(x, y)) continue;
      switch (k.id) {
        case K_CHAR:
          if (kbText.size() < (kbDisk ? diskparse::DISK_NAME_MAX : kbName ? 20u : kbSearch ? 30u : kbAskSsid ? 32u : 63u)) kbText += k.c;
          if (kbShift && k.c >= 'A' && k.c <= 'Z') kbShift = false;  // shift is one-shot
          break;
        case K_SHIFT: kbShift = !kbShift; break;
        case K_BKSP:
          if (!kbText.empty()) kbText.pop_back();
          break;
        case K_LAYER:
          kbSymbols = !kbSymbols;
          kbShift = false;
          break;
        case K_SHOW: kbShow = !kbShow; break;
        case K_OK: kbSubmit(); break;
      }
      if (kbSearch && page == WKEY && k.id != K_OK) {
        std::string key = titlesearch::key(kbText);
        kbFound = key.empty() ? 0 : findCount(key, kbFindAll);
      }
      dirty = true;
      return true;
    }
    return false;
  }

  if (backHit().hit(x, y)) {
    if (firstRun) {  // first-run WiFi step: back to the start (the Pico keeps its name)
      page = FIRST;
      scroll = 0;
    } else if (page == WIFI) {
      page = MACHINE;
      scroll = 0;
    } else wifiOpen(WIFI);  // from the scan list back to the saved networks
    dirty = true;
    return true;
  }

  PicoWifi w = picoWifiSnapshot();
  Rect a = barRect(0), b = barRect(1), c = barRect(2);
  bool inUse = w.haveStatus && w.status.connected && wsel == w.status.ssid;
  if (a.hit(x, y) || b.hit(x, y) || c.hit(x, y)) {
    dirty = true;
    if (page == WIFI) {
      if (a.hit(x, y)) {
        if (!wsel.empty())
          wifiOp("wifi connect " + q(wsel), "Connect " + wsel, "Connecting...", "Connected", "Could not connect");
        else wifiOp("wifi connect", "Connect the strongest saved network", "Connecting...", "Connected", "Could not connect");
      } else if (b.hit(x, y)) {
        if (wsel.empty()) return true;
        if (inUse) return showToast("That network is in use"), true;
        if (forgetArmedAt && nowMs() - forgetArmedAt < 4000) {
          forgetArmedAt = 0;
          wifiOp("wifi forget " + q(wsel), "Forget " + wsel, "Forgetting...", "Forgotten", "Could not forget");
        } else {
          forgetArmedAt = nowMs();
          showToast("Tap Forget again to remove it");
        }
      } else wifiOpen(WSCAN);
    } else {  // WSCAN
      if (a.hit(x, y)) {
        wsel.clear();
        scroll = 0;
        wifiRefresh(true);
      } else if (b.hit(x, y)) {
        if (wsel.empty()) return true;
        const wifiparse::Found *hit = nullptr;
        for (const wifiparse::Found &f : w.found)
          if (wsel == f.ssid) hit = &f;
        if (!hit) return true;
        if (firstRun && !wifiparse::clearlyNotWpa2(hit->security)) kbOpen(wsel, WSCAN);  // the screen needs it too
        else if (hit->saved)
          wifiOp("wifi connect " + q(wsel), "Connect " + wsel, "Connecting...", "Connected", "Could not connect");
        else if (wifiparse::clearlyNotWpa2(hit->security)) showToast("Not a WPA2 network");
        else kbOpen(wsel, WSCAN);
      } else if (firstRun) frSkipWifi();
      else kbOpen("", WSCAN);
    }
    return true;
  }

  int n = wifiCount();
  if (y > wTop() && y < H - BAR) {  // list rows select on release (they share the touch with scrolling)
    if (!release) return false;
    int i = (int)((y - wTop() + scroll) / WROW);
    if (i >= 0 && i < n) {
      wsel = page == WIFI ? w.saved[i].ssid : w.found[i].ssid;
      forgetArmedAt = 0;
      dirty = true;
      return true;
    }
  }
  return false;
}

// ---------- first-run setup ----------
// No /launcher/wifi.json on the card (docs/first-run-setup-design-2026-11-18.md), as on the S3 screens (esp32/src/ui.cpp):
// a new or an existing system, its Pico picked from a Bluetooth scan (unnamed ones for new, named ones for existing),
// a name for a new one, the WiFi step (Skip allowed), then wifi.json is written and the screen restarts with it.
constexpr int FR_MAX = 16;
bool frNew = false;
volatile bool frScanning = false;
ble_pico_ad_t frScan[FR_MAX];  // written by the scan task while frScanning
volatile int frScanN = 0;
std::vector<ble_pico_ad_t> frList;  // the Picos of the chosen group
std::string frSel;                  // the address picked
ble_pico_ad_t frPico;               // the Pico being set up
volatile FetchState frInfo = FETCH_IDLE;  // what the Pico says (a task): name, host, WiFi
std::string frInfoName, frInfoHost, frInfoSsid, frInfoIp, frInfoErr;
std::string frSsid, frPass;  // the screen's network from the WiFi step ("" = skipped)
bool frSaving = false;       // FDONE: waiting for frInfo, then wifi.json is written
std::string frSaveErr;
int64_t frRestartAt = 0;     // written: restart shortly, once "Ready" has been seen

Rect frNewBtn() { return {80, H / 2 - 150, W - 160, 130}; }
Rect frOldBtn() { return {80, H / 2 + 20, W - 160, 130}; }
Rect frKeepBtn() { return {80, H / 2 + 190, W - 160, 90}; }  // when moving to another system: stay
Rect frBarA() { return {12, H - BAR + 12, (W - 36) / 2, BAR - 24}; }
Rect frBarB() { return {24 + (W - 36) / 2, H - BAR + 12, (W - 36) / 2, BAR - 24}; }

bool frMoved = false;  // read at start
bool frMoving() { return frMoved; }

bool frNameOk(const std::string &s) {  // the Pico's rule: 1-20 letters, digits, spaces and -, one letter or digit
  bool any = false;
  if (s.empty() || s.size() > 20) return false;
  for (char c : s) {
    if (isalnum((unsigned char)c)) any = true;
    else if (c != ' ' && c != '-') return false;
  }
  return any;
}

std::string frSlug(const std::string &s) {  // as the Pico makes it; used only if the Pico did not say
  std::string h;
  for (char c : s) {
    if (isalnum((unsigned char)c)) h += (char)tolower((unsigned char)c);
    else if (!h.empty() && h.back() != '-') h += '-';
  }
  while (!h.empty() && h.back() == '-') h.pop_back();
  return h;
}

void frScanTask(void *) {
  frScanN = ble_scan_picos(frScan, FR_MAX, 4);
  frScanning = false;
  vTaskDelete(nullptr);
}

void frStartScan() {
  if (frScanning) return;
  frSel.clear();
  frList.clear();
  frScanning = true;
  if (xTaskCreate(frScanTask, "frscan", 6144, nullptr, 2, nullptr) != pdPASS) frScanning = false;
  dirty = true;
}

void frInfoTask(void *) {
  std::vector<std::string> l;
  std::string err, name, host, ssid, ip;
  bool ok = picoCmd("name", l, err);
  if (ok)
    for (const std::string &s : l) {
      if (startsWith(s, "name: ")) name = s.substr(6);
      else if (startsWith(s, "host: ")) host = s.substr(6);
    }
  if (ok) ok = picoCmd("wifi status", l, err);
  if (ok) {
    wifiparse::Status st = wifiparse::parseStatus(l);
    if (st.connected) ssid = st.ssid, ip = st.ip;
  }
  picoClose();
  if (name == "(none)") name.clear();
  frInfoName = name, frInfoHost = host, frInfoSsid = ssid, frInfoIp = ip, frInfoErr = err;
  frInfo = ok ? FETCH_DONE : FETCH_FAILED;
  vTaskDelete(nullptr);
}

void frStartInfo() {
  if (frInfo == FETCH_BUSY) return;
  frInfo = FETCH_BUSY;
  if (xTaskCreate(frInfoTask, "frinfo", 8192, nullptr, 2, nullptr) != pdPASS) frInfo = FETCH_FAILED;
  dirty = true;
}

void frUse() {
  bool found = false;
  for (const ble_pico_ad_t &a : frList)
    if (frSel == a.address) frPico = a, found = true;
  if (!found) return;
  ble_set_target(frPico.address);  // this Pico and no other from now on
  pico_set_link(PICO_LINK_BLE, frPico.address);  // not over the network: that could be another board
  ESP_LOGI(TAG, "setup: %s system, Pico %s '%s'", frNew ? "new" : "existing", frPico.address, frPico.name);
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

void frNameSubmit(const std::string &name) {
  if (!frNameOk(name)) return showToast("Letters, digits, spaces, -");
  if (!opStart({"name \"" + name + "\""}, "Name: " + name, name, "Naming...", "Named", "Could not name"))
    return showToast("Busy, try again");
  frOpActive = true;
}

void frFinish(const std::string &ssid, const std::string &pass) {
  frSsid = ssid;
  frPass = pass;
  frSaving = true;
  frSaveErr.clear();
  page = FDONE;
  frStartInfo();  // the Pico's name, host and address as they are now
  dirty = true;
}

void frSkipWifi() { frFinish("", ""); }

void frSave() {
  net_setup_t s = {};
  std::string name = frInfoName.empty() ? std::string(frPico.name) : frInfoName;
  std::string host = frInfoHost.empty() ? frSlug(name) : frInfoHost;
  strlcpy(s.ble, frPico.address, sizeof s.ble);
  strlcpy(s.name, name.c_str(), sizeof s.name);
  strlcpy(s.host, host.c_str(), sizeof s.host);
  strlcpy(s.pico, frInfoIp.c_str(), sizeof s.pico);
  strlcpy(s.ssid, frSsid.c_str(), sizeof s.ssid);
  strlcpy(s.pass, frPass.c_str(), sizeof s.pass);
  char err[96];
  bool ok = net_save_setup(&s, err, sizeof err);
  memset(s.pass, 0, sizeof s.pass);
  frPass.clear();
  if (!ok) {
    frSaveErr = err;
    dirty = true;
    return;
  }
  showToast("Ready: " + name + " - restarting");
  frRestartAt = nowMs() + 2500;
}

// from tick(): the scan, the name command and the Pico's answers as they finish
void frTick(PlayState ps) {
  static bool wasScanning;
  if (wasScanning && !frScanning) {
    frList.clear();
    for (int i = 0; i < frScanN; i++)
      if (frScan[i].named != frNew) frList.push_back(frScan[i]);
    ESP_LOGI(TAG, "setup: %d Pico(s) seen, %u %s", frScanN, (unsigned)frList.size(), frNew ? "unnamed" : "named");
    dirty = true;
  }
  wasScanning = frScanning;
  static PlayState lastPs = PLAY_IDLE;
  if (frOpActive && lastPs != PLAY_IDLE && ps == PLAY_IDLE) {
    frOpActive = false;
    if (lastPs == PLAY_DONE) {  // named: the WiFi step
      kbName = false;
      kbText.clear();
      wifiOpen(WSCAN);
    }
    dirty = true;
  }
  lastPs = ps;
  static FetchState lastInfo = FETCH_IDLE;
  if (frInfo != lastInfo) {
    lastInfo = frInfo;
    if (page == FEXIST || page == FDONE) dirty = true;
    if (frSaving && page == FDONE && frInfo == FETCH_DONE) {
      frSaving = false;
      frSave();
    } else if (frSaving && page == FDONE && frInfo == FETCH_FAILED) {
      frSaving = false;
      frSaveErr = "the Pico did not answer: " + frInfoErr;
    }
  }
  if (frRestartAt && nowMs() > frRestartAt) esp_restart();
}

void drawFirst() {
  fill(0, 0, W, H, C_BG);
  text(30, 30, frMoving() ? "ANOTHER SYSTEM FOR THIS SCREEN" : "SET UP THIS SCREEN", F3, C_ACCENT);
  if (frMoving()) {
    std::string was = net_former_name();
    wrapText(30, 110, "This screen belongs to " + (was.empty() ? std::string("a system") : was) + ". Which one shall it use from now on? "
                      "Its WiFi passwords stay, and the title lists are compared with the new system's.", FB, C_TEXT, W - 60);
    button(frKeepBtn(), "Stay with " + (was.empty() ? std::string("the old one") : was), F2);
  } else
    wrapText(30, 110, "This screen is not set up yet. Is it for a new system (its Pico has no name yet), "
                      "or for one that is already set up?", FB, C_TEXT, W - 60);
  button(frNewBtn(), "Set up a new system", F3, true);
  button(frOldBtn(), "Connect to an existing system", F3);
  text(30, H - 50, "The Pico must be on, and near the screen (Bluetooth).", F1, C_DIM);
}

void drawFscan() {
  fill(0, 0, W, H, C_BG);
  drawWifiRows(frList.size(), [&](int i, const Rect &r) {
    const ble_pico_ad_t &a = frList[i];
    bool sel = frSel == a.address;
    fill(r.x, r.y, r.w, r.h - 2, sel ? C_BTN_DOWN : (i % 2 ? C_ROW_B : C_ROW_A));
    textFit(20, r.y + (WROW - lineH(F2)) / 2, a.name, F2, C_TEXT, W - 700);
    if (!frNew && newSystemKept(a.address)) text(W - 660, r.y + (WROW - lineH(F1)) / 2, "titles on this screen", F1, C_ACCENT);
    text(W - 420, r.y + (WROW - lineH(F1)) / 2, std::string(a.address) + "   " + std::to_string(a.rssi) + " dBm", F1, C_DIM);
  });
  fill(0, HEADER, W, wTop() - HEADER, C_BG);
  if (frScanning) text(20, HEADER + 30, "Looking for Picos...", F2, C_DIM);
  else if (frList.empty()) {
    text(20, HEADER + 14, frNew ? "No new Pico found" : "No system found", F2, C_WARN);
    text(20, HEADER + 62, frNew ? "Is it on? An already named one is under 'existing'." : "Is its Pico on, and in range?",
         F1, C_DIM);
  } else {
    text(20, HEADER + 14, std::to_string(frList.size()) + " found", F2, C_TEXT);
    text(20, HEADER + 62, frNew ? "Tap the new Pico, then Use." : "Tap your system, then Use.", F1, C_DIM);
  }
  header(frNew ? "New system: its Pico" : "Existing system", frScanning ? "searching..." : "");
  fill(0, H - BAR, W, BAR, C_HEAD);
  button(frBarA(), "Scan again", F2);
  if (!frSel.empty()) button(frBarB(), "Use", F2, true);
  else {
    Rect b = frBarB();
    fill(b.x, b.y, b.w, b.h, C_BG, 12);
    frame(b.x, b.y, b.w, b.h, C_DIM, 12);
    text(b.x + (b.w - textW("Use", F2)) / 2, b.y + (b.h - lineH(F2)) / 2, "Use", F2, C_DIM);
  }
}

void drawFexist() {
  fill(0, 0, W, H, C_BG);
  header(std::string("Join ") + frPico.name, "");
  fill(0, H - BAR, W, BAR, C_HEAD);
  if (frInfo == FETCH_BUSY || frInfo == FETCH_IDLE) return text(30, HEADER + 50, "Asking the Pico...", F2, C_DIM);
  if (frInfo == FETCH_FAILED) {
    text(30, HEADER + 50, "The Pico did not answer", F2, C_WARN);
    wrapText(30, HEADER + 110, frInfoErr, FB, C_DIM, W - 60);
    button(frBarA(), "Try again", F2, true);
    return;
  }
  if (net_knows(frInfoSsid.c_str())) {
    text(30, HEADER + 40, "The Pico is on the WiFi network", FB, C_DIM);
    textFit(30, HEADER + 84, frInfoSsid, F3, C_ACCENT, W - 60);
    text(30, HEADER + 170, "This screen knows its password already.", FB, C_TEXT);
    button(frBarA(), "Use " + (frInfoName.empty() ? std::string(frPico.name) : frInfoName), F2, true);
  } else if (!frInfoSsid.empty()) {
    text(30, HEADER + 40, "The Pico is on the WiFi network", FB, C_DIM);
    textFit(30, HEADER + 84, frInfoSsid, F3, C_ACCENT, W - 60);
    wrapText(30, HEADER + 170, "This screen needs its password too, so new games added on the PC can reach it. "
                               "Skip: Bluetooth only (no new games on this screen).", FB, C_TEXT, W - 60);
    button(frBarA(), "Enter password", F2, true);
    button(frBarB(), "Skip", F2);
  } else {
    wrapText(30, HEADER + 50, "The Pico has no WiFi at the moment. This screen will use Bluetooth; its WiFi can be added "
                              "later.", FB, C_TEXT, W - 60);
    button(frBarA(), "Finish", F2, true);
  }
}

void drawFdone() {
  fill(0, 0, W, H, C_BG);
  header("Setting up", "");
  fill(0, H - BAR, W, BAR, C_HEAD);
  if (!frSaveErr.empty()) {
    text(30, HEADER + 50, "Could not finish", F2, C_WARN);
    wrapText(30, HEADER + 110, frSaveErr, FB, C_DIM, W - 60);
    button(frBarA(), "Try again", F2, true);
  } else text(30, HEADER + 50, frRestartAt ? "Saved. Restarting..." : "Saving...", F2, C_DIM);
}

bool frTap(int x, int y, bool release) {
  switch (page) {
    case FIRST:
      if (frNewBtn().hit(x, y)) return frNew = true, page = FSCAN, frStartScan(), true;
      if (frOldBtn().hit(x, y)) return frNew = false, page = FSCAN, frStartScan(), true;
      if (!release && frKeepBtn().hit(x, y) && frMoving()) return newSystemCancel(), frRestartAt = nowMs() + 300, true;
      return false;
    case FSCAN:
      if (backHit().hit(x, y)) {
        if (!frScanning) page = FIRST;
        dirty = true;
        return true;
      }
      if (frBarA().hit(x, y)) return frStartScan(), true;
      if (frBarB().hit(x, y)) {
        if (!frSel.empty() && !frScanning) frUse();
        return true;
      }
      if (y > wTop() && y < H - BAR) {
        if (!release) return false;
        int i = (y - wTop()) / WROW;
        if (i >= 0 && i < (int)frList.size()) {
          frSel = frList[i].address;
          dirty = true;
          return true;
        }
      }
      return false;
    case FEXIST:
      if (backHit().hit(x, y)) return page = FSCAN, frStartScan(), true;
      if (frInfo == FETCH_FAILED && frBarA().hit(x, y)) return frStartInfo(), true;
      if (frInfo != FETCH_DONE) return false;
      if (frBarA().hit(x, y)) {
        if (!frInfoSsid.empty() && !net_knows(frInfoSsid.c_str())) {
          kbOpen(frInfoSsid, FEXIST);
          kbAskSsid = false;
          kbFirstPass = true;
        } else frSkipWifi();
        dirty = true;
        return true;
      }
      if (!frInfoSsid.empty() && frBarB().hit(x, y)) return frSkipWifi(), true;
      return false;
    case FDONE:
      if (!frSaveErr.empty() && frBarA().hit(x, y)) {
        frSaving = true;
        frSaveErr.clear();
        frStartInfo();
        return true;
      }
      return false;
    default: return false;
  }
}

// ---------- the System page: this screen's system, and Rename ----------
bool sysOpActive = false;  // the rename ('name') is running or its overlay is showing
Rect sysRenameBtn() { return frBarA(); }
Rect sysOtherBtn() { return frBarB(); }

void sysRenameSubmit(const std::string &name) {
  if (!frNameOk(name)) return showToast("Letters, digits, spaces, -");
  if (!picoAvailable()) return showToast("No link to the Pico");
  if (!opStart({"name \"" + name + "\""}, "Rename: " + name, name, "Renaming...", "Renamed", "Could not rename"))
    return showToast("Busy, try again");
  sysOpActive = true;
}

void sysTick(PlayState ps) {
  static PlayState lastPs = PLAY_IDLE;
  if (sysOpActive && lastPs != PLAY_IDLE && ps == PLAY_IDLE) {
    sysOpActive = false;
    if (lastPs == PLAY_DONE) {  // renamed: back to the page, and read the Pico again so wifi.json follows it
      kbName = false;
      kbText.clear();
      page = SYSTEM;
      picoWifiFetch(false);
    }
    dirty = true;
  }
  lastPs = ps;
  static std::string lastName, lastBle;  // the fetch noted a new name or Pico: show it
  if (page == SYSTEM) {
    std::string n = netSystemName(), b = netSystemBle();
    if (n != lastName || b != lastBle) lastName = n, lastBle = b, dirty = true;
  }
}

void drawSystem() {
  fill(0, 0, W, H, C_BG);
  header("System", "");
  std::string name = netSystemName(), host = netSystemHost(), ble = netSystemBle();
  int y = HEADER + 30;
  if (!name.empty()) textFit(30, y, name, F3, C_ACCENT, W - 60);
  else text(30, y, "Not named yet", F3, C_DIM);
  y += 90;
  auto row = [&](const char *label, const std::string &v) {
    text(30, y, label, FB, C_DIM);
    textFit(360, y, v, FB, C_TEXT, W - 390);
    y += 44;
  };
  row("Pico (Bluetooth)", ble.empty() ? std::string("not known yet (it is taken on the first contact)") : ble);
  row("Pico on the network", (host.empty() ? std::string("amiga-pico") : host) + ".local");
  row("This screen", (host.empty() ? std::string("amiga") : host) + "-screen-10.local");
  const char *link = pico_link_used();
  row("Link to the Pico", *link ? std::string(link) : std::string("none yet"));
  wrapText(30, y + 20, "Rename changes the name on the Pico; every screen of this system takes it the next time it reads "
                       "the Pico. Other system: connects this screen to another board (it restarts, and asks which one). Each system's titles, pictures and "
                       "favourites are kept on this screen.", FB, C_DIM, W - 60);
  fill(0, H - BAR, W, BAR, C_HEAD);
  button(sysRenameBtn(), "Rename", F2, true);
  button(sysOtherBtn(), "Other system", F2);
}

bool sysTap(int x, int y, bool release) {
  (void)release;
  if (backHit().hit(x, y)) return page = MACHINE, dirty = true, true;
  if (sysOtherBtn().hit(x, y)) {
    if (!newSystemAsk()) return showToast("Cannot write to the card"), true;
    showToast("Restarting...");
    frRestartAt = nowMs() + 500;
    return true;
  }
  if (sysRenameBtn().hit(x, y)) {
    if (!picoAvailable()) return showToast("No link to the Pico"), true;
    kbOpen("", SYSTEM);
    kbAskSsid = false;
    kbName = true;
    kbText = netSystemName();
    dirty = true;
    return true;
  }
  return false;
}

// ---------- controllers: what the Pico has connected (Bluetooth and USB), battery, scan, disconnect ----------
// Read with `bt list` in the background, every few seconds while the page is open; scan and disconnect go through the
// progress overlay like the WiFi changes.
// ---------- My disks: named floppies on the Pico's card (Saved/<name>.adf), to save to while a game runs ----------
// The Pico's folder is the list (`ls Saved` each time the page opens and after every change) and `drives` says what is
// in each drive, so both screens and the Pico always agree; nothing is kept on this screen. DF0/DF1 at the top, tap a
// disk to put it in that drive with writing enabled, New disk makes a formatted, empty one and puts it in. From a game's
// Disks page, back returns there, where tapping the game's disk puts it back and write-protects the drives again.
constexpr int MROW = 84;
constexpr int MCAP = 64;  // the "DF0 now:" line above the bottom bar
int mTop() { return HEADER + 70; }
float mdScroll = 0;
Page mdBack = LANDING;
bool mdOpActive = false;  // a My disks change is running or its overlay is showing

float mdMax() {
  return std::max(0.0f, (float)picoDisksSnapshot().list.names.size() * MROW - (H - BAR - MCAP - mTop()));
}

// What the Pico says is in the drives wins over what this screen remembers (a restart, the other screen, the OSD).
void syncDrives(const diskparse::Drives &d) {
  for (int i = 0; i < 4; i++) {
    std::string p = i < (int)d.paths.size() ? d.paths[i] : "";
    if (p == drives[i].path && drives[i].desc != "unknown") continue;
    DriveState fresh;
    fresh.path = p;
    if (p.empty()) {
      fresh.desc = "empty";
    } else {
      std::string n = diskparse::savedName(p);
      fresh.disk = -3;
      fresh.desc = n.empty() ? p.substr(p.rfind('/') + 1) : "my disk \"" + n + "\"";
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
  picoDisksFetch();
}

bool mdBusy() {
  if (!picoAvailable()) return showToast("No link to the Pico"), true;
  if (picoDisksState() == FETCH_BUSY || picoWifiState() == FETCH_BUSY || picoPadsState() == FETCH_BUSY)
    return showToast("Busy, try again"), true;
  return false;
}

// Put a saved disk (made first if create) into drive d with writing enabled.
bool mdInsert(int d, const std::string &name, bool create) {
  if (mdBusy()) return false;
  if (!savedDiskStart(d, name, create)) return showToast("Already busy"), false;
  DriveState fresh;
  fresh.path = diskparse::path(name);
  fresh.disk = -3;
  fresh.desc = "my disk \"" + name + "\"";
  drives[d] = fresh;
  writeEnabled = true;
  mdOpActive = true;
  return true;
}

void mdCreate(const std::string &name) {
  std::string why = diskparse::nameProblem(name);
  if (!why.empty()) return showToast(why);
  for (const std::string &n : picoDisksSnapshot().list.names)
    if (strcasecmp(n.c_str(), name.c_str()) == 0) return showToast("There is already a disk called that");
  mdInsert(dfSel, name, true);
}

void drawMyDisks() {
  fill(0, 0, W, H, C_BG);
  PicoDisks p = picoDisksSnapshot();
  FetchState fs = picoDisksState();
  const std::vector<std::string> &names = p.list.names;
  int nd = dfCount();
  if (dfSel >= nd) dfSel = 0;
  std::vector<Slot> plan = mdPlan ? planNow() : std::vector<Slot>();
  for (int i = 0; i < (int)names.size(); i++) {
    int y = mTop() + i * MROW - (int)mdScroll;
    if (y + MROW <= mTop() || y >= H - BAR - MCAP) continue;
    std::string path = diskparse::path(names[i]);
    int at = -1;  // the drive it is in (or planned for)
    for (int d = 0; d < nd; d++)
      if (mdPlan ? plan[d].disk == -2 && plan[d].my == names[i] : drives[d].path == path)
        if (at < 0 || d == dfSel) at = d;
    bool here = at == dfSel;
    fill(0, y, W, MROW - 2, here ? C_BTN_DOWN : (i % 2 ? C_ROW_B : C_ROW_A));
    textFit(20, y + (MROW - lineH(F2)) / 2, names[i], F2, C_TEXT, W - 300);
    if (at >= 0) text(W - 220, y + (MROW - lineH(F1)) / 2, "in DF" + std::to_string(at), F1, C_ACCENT);
  }
  fill(0, HEADER, W, mTop() - HEADER, C_BG);
  int ty = HEADER + (mTop() - HEADER - lineH(F1)) / 2;
  std::string df = "DF" + std::to_string(dfSel);
  if (!p.have)
    textFit(20, ty, fs == FETCH_FAILED ? "Cannot read: " + p.error : std::string("Reading the disks..."), F1,
            fs == FETCH_FAILED ? C_WARN : C_DIM, W - 40);
  else if (names.empty())
    text(20, ty, mdPlan ? std::string("No disks yet: make one from Disks on the main screen.")
                        : "No disks yet. New disk makes a formatted, empty one and puts it in " + df + ".", F1, C_DIM);
  else
    textFit(20, ty, (mdPlan ? "Tap a disk: Play puts it in " + df + " (writing on)"
                            : "Tap a disk to put it in " + df + " (writing is turned on)") +
                        (p.list.more ? ". There are more on the card than shown." : ""), F1, C_DIM, W - 40);
  fill(0, H - BAR - MCAP, W, MCAP, C_BG);
  if (mdPlan)
    textFit(20, H - BAR - MCAP + (MCAP - lineH(F1)) / 2, "Play puts in " + df + ": " + slotDesc(plan[dfSel]), F1, C_DIM, W - 40);
  else
    textFit(20, H - BAR - MCAP + (MCAP - lineH(F1)) / 2,
            df + " now: " + drives[dfSel].desc + (writeEnabled ? "      writing enabled" : "      write-protected"), F1,
            C_DIM, W - 40);
  fill(0, H - BAR, W, BAR, C_HEAD);
  button(ejectRect(), (mdPlan ? "Empty " : "Eject ") + df, F2);
  if (!mdPlan) button(blankRect(), "New disk in " + df + "...", F2);
  header(fs == FETCH_BUSY ? "My disks  (reading...)" : "My disks", "");
  for (int d = 0; d < nd; d++) button(dfRect(d), "DF" + std::to_string(d), F1, d == dfSel);
}

bool mdTap(int x, int y, bool release) {
  if (backHit().hit(x, y)) {
    page = mdBack;
    dirty = true;
    return true;
  }
  for (int d = 0; d < dfCount(); d++)
    if (dfHit(d).hit(x, y)) {
      dfSel = d;
      dirty = true;
      return true;
    }
  if (mdPlan) {  // planning: nothing goes in now
    if (ejectRect().hit(x, y)) {
      planSet(-1, "");
      dirty = true;
      return true;
    }
    if (y > mTop() && y < H - BAR - MCAP) {
      if (!release) return false;
      PicoDisks p = picoDisksSnapshot();
      int i = (int)((y - mTop() + mdScroll) / MROW);
      if (i < 0 || i >= (int)p.list.names.size()) return false;
      planSet(-2, p.list.names[i]);
      page = mdBack;  // back to the Disks page, the plan shown
      dirty = true;
      return true;
    }
    return false;
  }
  if (ejectRect().hit(x, y)) {
    if (!mdBusy() && ejectStart(dfSel)) {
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
  if (y > mTop() && y < H - BAR - MCAP) {  // rows act on release (they share the touch with scrolling)
    if (!release) return false;
    PicoDisks p = picoDisksSnapshot();
    int i = (int)((y - mTop() + mdScroll) / MROW);
    if (i < 0 || i >= (int)p.list.names.size()) return false;
    const std::string &n = p.list.names[i];
    std::string path = diskparse::path(n);
    int other = -1;
    for (int d = 0; d < 4; d++)
      if (d != dfSel && drives[d].path == path) other = d;
    if (other >= 0)  // never one image in two drives
      showToast("\"" + n + "\" is in DF" + std::to_string(other) + ": eject it there first");
    else if (drives[dfSel].path == path && writeEnabled)
      showToast("\"" + n + "\" is already in DF" + std::to_string(dfSel));
    else
      mdInsert(dfSel, n, false);
    dirty = true;
    return true;
  }
  return false;
}

constexpr int PROW = 104;  // two lines a controller
int pTop() { return HEADER + 70; }
std::string psel;          // the selected controller's id ("b0", "u3")
int64_t discArmedAt = 0;   // Disconnect needs a second tap within a few seconds
bool padsOpActive = false;
int64_t padsNextFetch = 0;

void padsRefresh() {
  PicoPads p = picoPadsSnapshot();
  if (picoPadsFetch()) padsNextFetch = nowMs() + (p.list.scanning ? 1500 : 3000);
}

void padsOpen() {
  page = PADS;
  scroll = flingV = 0;
  psel.clear();
  discArmedAt = 0;
  dirty = true;
  padsRefresh();
}

bool padsOp(const std::string &cmd, const std::string &subject, const char *run, const char *ok, const char *fail) {
  if (!picoAvailable()) return showToast("No link to the Pico"), false;
  if (picoPadsState() == FETCH_BUSY || picoWifiState() == FETCH_BUSY) return showToast("Busy, try again"), false;
  if (!opStart({cmd}, subject, subject, run, ok, fail, 8000)) return showToast("Already busy"), false;
  padsOpActive = true;
  return true;
}

void drawBattery(int x, int y, int pct, int power) {
  const int w = 120, h = 34;
  frame(x, y, w, h, C_TEXT, 4, 3);
  fill(x + w, y + 9, 6, h - 18, C_TEXT);  // the battery's knob
  lv_color_t c = pct > 50 ? C_BTN_DOWN : pct > 20 ? C_ACCENT : C_WARN;
  int fw = (w - 10) * std::clamp(pct, 0, 100) / 100;
  if (fw > 0) fill(x + 5, y + 5, fw, h - 10, c);
  text(x + w + 16, y + (h - lineH(F1)) / 2, std::to_string(pct) + "%", F1, C_TEXT);
  if (power) text(x, y + h + 8, power == 1 ? "charging" : "full, on the cable", F1, C_ACCENT);
}

float pMax() { return std::max(0.0f, (float)picoPadsSnapshot().list.pads.size() * PROW - (H - BAR - pTop())); }

void drawPads() {
  fill(0, 0, W, H, C_BG);
  PicoPads p = picoPadsSnapshot();
  FetchState fs = picoPadsState();
  const std::vector<padparse::Pad> &v = p.list.pads;
  for (int i = 0; i < (int)v.size(); i++) {
    int y = pTop() + i * PROW - (int)scroll;
    if (y + PROW <= pTop() || y >= H - BAR) continue;
    const padparse::Pad &d = v[i];
    bool sel = psel == d.id;
    fill(0, y, W, PROW - 2, sel ? C_BTN_DOWN : (i % 2 ? C_ROW_B : C_ROW_A));
    textFit(20, y + 12, d.name, F2, C_TEXT, W - 440);
    std::string sub =
        std::string(d.bluetooth ? "Bluetooth   " : "USB cable   ") + d.address + (d.connected ? "" : "   connecting...");
    text(20, y + 60, sub, F1, d.connected ? C_DIM : C_ACCENT);
    if (d.battery >= 0) drawBattery(W - 380, y + 16, d.battery, d.power);
  }
  fill(0, HEADER, W, pTop() - HEADER, C_BG);
  int ty = HEADER + (pTop() - HEADER - lineH(F1)) / 2;
  if (!p.have)
    textFit(20, ty, fs == FETCH_FAILED ? "Cannot read: " + p.error : std::string("Reading the controllers..."), F1,
            fs == FETCH_FAILED ? C_WARN : C_DIM, W - 40);
  else if (p.list.scanning) text(20, ty, "Searching: put the controller in pairing mode", F1, C_ACCENT);
  else if (v.empty()) text(20, ty, "Nothing connected. Pairing: hold Share + PS, then Scan", F1, C_DIM);
  else text(20, ty, "Pair a new one: hold Share + PS (double flash), then Scan", F1, C_DIM);
  header("Controllers", fs == FETCH_BUSY ? "reading..." : std::to_string(v.size()) + " connected");
  drawWifiBar("Scan", "Disconnect", "Refresh", !psel.empty() && psel[0] == 'b');
}

bool padsTap(int x, int y, bool release) {
  if (backHit().hit(x, y)) {
    page = MACHINE;
    scroll = 0;
    dirty = true;
    return true;
  }
  if (barRect(0).hit(x, y)) {
    padsOp("bt scan", "Scan for a controller", "Starting the search...", "Searching for 10 s", "Could not start the search");
    dirty = true;
    return true;
  }
  if (barRect(1).hit(x, y)) {
    dirty = true;
    if (psel.empty()) return true;
    if (psel[0] == 'u') return showToast("A USB controller: unplug its cable"), true;
    if (discArmedAt && nowMs() - discArmedAt < 4000) {
      discArmedAt = 0;
      padsOp("bt disconnect " + psel, "Disconnect the controller", "Disconnecting...", "Disconnected", "Could not disconnect");
    } else {
      discArmedAt = nowMs();
      showToast("Tap Disconnect again");
    }
    return true;
  }
  if (barRect(2).hit(x, y)) {
    padsRefresh();
    dirty = true;
    return true;
  }
  PicoPads p = picoPadsSnapshot();
  if (y > pTop() && y < H - BAR) {  // rows select on release (they share the touch with scrolling)
    if (!release) return false;
    int i = (int)((y - pTop() + scroll) / PROW);
    if (i >= 0 && i < (int)p.list.pads.size()) {
      psel = p.list.pads[i].id;
      discArmedAt = 0;
      dirty = true;
      return true;
    }
  }
  return false;
}

// ---------- the Amiga keyboard: keys for trainers and games, sent to the Pico as they are pressed and released ----------
// An A500/A1200 layout: Esc and F1-F10, the main block with both Amiga keys, Help over a keypad and the cursor keys.
// A key goes down on touch and up on release (holding one repeats on the Amiga as usual). Shift, Ctrl, Alt and the
// Amiga keys latch (one finger: no holding two keys): tap one, the next key gets it, then it lets go (tap it again to let
// go sooner). Caps Lock is a lock as on a real Amiga keyboard: one tap sends it down and it stays lit, the next sends it
// up; it stays on when the page is left.
// Usage codes as a USB keyboard sends them; the core's amiga_keymap.v: End = Help, 0xe0-0xe7 = the modifiers.
struct AKey {
  Rect r;
  uint8_t usage;
  std::string label;
  bool pad;  // keypad: drawn darker so it is not mistaken for the number row
};
Page akBack = LANDING;  // where the keyboard page returns to
int akDown = -1;        // index of the key held down now (-1 none)
uint8_t akLatched = 0;  // modifiers latched, bit n = usage 0xe0 + n
bool akCaps = false;    // Caps Lock is on (held down on the Amiga)
constexpr uint8_t AK_CAPS = 0x39;

bool akIsMod(uint8_t u) { return u >= 0xe0 && u <= 0xe7; }

// The keys with their top edge at `top`: the keyboard page, and the Controls page's picker below its joystick row.
std::vector<AKey> akLayout(int top) {
  std::vector<AKey> ks;
  const int gap = 8, rows = 6;
  const int rh = (H - top - 12) / rows, kh = rh - gap;
  const float unit = (W - 24) / 18.5f;  // main block 15 units, a gap, then 3 for Help, the keypad and cursors
  float x = 0;
  int row = 0;
  auto at = [&](int r, float x0) { row = r, x = x0; };
  auto add = [&](float units, uint8_t usage, const std::string &label, bool pad = false, int tall = 1) {
    ks.push_back({{12 + (int)(x * unit), top + row * rh, (int)(units * unit) - gap, kh + (tall - 1) * rh}, usage, label, pad});
    x += units;
  };
  auto chars = [&](const char *labels, const uint8_t *usages) {
    for (int i = 0; labels[i]; i++) add(1, usages[i], std::string(1, labels[i]));
  };
  at(0, 0);
  add(1.5f, 0x29, "Esc");
  for (int i = 0; i < 10; i++) add(1.2f, 0x3a + i, "F" + std::to_string(i + 1));
  add(1.5f, 0x4c, "Del");
  at(1, 0);
  static const uint8_t r1[] = {0x35, 0x1e, 0x1f, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x2d, 0x2e, 0x31};
  chars("`1234567890-=\\", r1);
  add(1, 0x2a, "Bksp");
  at(2, 0);
  add(1.5f, 0x2b, "Tab");
  static const uint8_t r2[] = {0x14, 0x1a, 0x08, 0x15, 0x17, 0x1c, 0x18, 0x0c, 0x12, 0x13, 0x2f, 0x30};
  chars("QWERTYUIOP[]", r2);
  add(1.5f, 0x28, "Return", false, 2);  // one tall Return over this row and the next, as on the Amiga
  at(3, 0);
  add(1.25f, 0xe0, "Ctrl");
  add(1.25f, AK_CAPS, "Caps");
  static const uint8_t r3[] = {0x04, 0x16, 0x07, 0x09, 0x0a, 0x0b, 0x0d, 0x0e, 0x0f, 0x33, 0x34};
  chars("ASDFGHJKL;'", r3);
  at(4, 0);
  add(2, 0xe1, "Shift");
  static const uint8_t r4[] = {0x1d, 0x1b, 0x06, 0x19, 0x05, 0x11, 0x10, 0x36, 0x37, 0x38};
  chars("ZXCVBNM,./", r4);
  add(3, 0xe5, "Shift");
  at(5, 0);
  add(1.5f, 0xe2, "Alt");
  add(1.5f, 0xe3, "Amiga");
  add(9, 0x2c, "");
  add(1.5f, 0xe7, "Amiga");
  add(1.5f, 0xe6, "Alt");
  // Help, the keypad and the cursor keys
  at(0, 15.5f);
  add(3, 0x4d, "Help");
  static const uint8_t kp[3][3] = {{0x5f, 0x60, 0x61}, {0x5c, 0x5d, 0x5e}, {0x59, 0x5a, 0x5b}};
  static const char *kpl[3] = {"789", "456", "123"};
  for (int r = 0; r < 3; r++) {
    at(1 + r, 15.5f);
    for (int c = 0; c < 3; c++) add(1, kp[r][c], std::string(1, kpl[r][c]), true);
  }
  at(4, 15.5f);
  add(1, 0x62, "0", true);
  add(1, 0x52, LV_SYMBOL_UP);
  add(1, 0x58, "Enter", true);
  at(5, 15.5f);
  add(1, 0x50, LV_SYMBOL_LEFT);
  add(1, 0x51, LV_SYMBOL_DOWN);
  add(1, 0x4f, LV_SYMBOL_RIGHT);
  return ks;
}

const std::vector<AKey> &akKeys() {
  static std::vector<AKey> ks = akLayout(HEADER + 12);
  return ks;
}

void akOpen(Page back) {
  if (!picoAvailable()) return showToast("No link to the Pico");
  akBack = back;
  akDown = -1;
  akLatched = 0;
  page = AKEYS;
  dirty = true;
}

void akLeave() {
  if (!akCaps) akeysReleaseAll();  // nothing stays held on the Amiga (Caps Lock on is meant to stay held)
  else
    for (int b = 0; b < 8; b++)  // just the latched modifiers
      if (akLatched & (1 << b)) akeysSend(0xe0 + b, false);
  akeysClose();
  akDown = -1;
  akLatched = 0;
  page = akBack;
  dirty = true;
}

void drawAKeys() {
  fill(0, 0, W, H, C_BG);
  const std::vector<AKey> &ks = akKeys();
  for (int i = 0; i < (int)ks.size(); i++) {
    const AKey &k = ks[i];
    bool lit = i == akDown || (k.usage == AK_CAPS && akCaps) ||
               (akIsMod(k.usage) && (akLatched & (1 << (k.usage - 0xe0))));
    if (lit) fill(k.r.x, k.r.y, k.r.w, k.r.h, C_ACCENT, 10);
    else fill(k.r.x, k.r.y, k.r.w, k.r.h, k.pad ? C_ROW_A : C_BTN, 10);
    frame(k.r.x, k.r.y, k.r.w, k.r.h, C_TEXT, 10);
    const lv_font_t *f = k.label.size() <= 1 || k.label.rfind("\xEF", 0) == 0 ? F2 : F1;  // one character, or a symbol
    int tw = textW(k.label, f);
    text(k.r.x + (k.r.w - tw) / 2, k.r.y + (k.r.h - lineH(f)) / 2, k.label, f, lit ? C_BG : C_TEXT);
  }
  // the header is drawn last, over nothing: the keys start below it
  fill(0, 0, W, HEADER, C_HEAD);
  button(backRect(), "<", F2);
  text(160, (HEADER - lineH(F2)) / 2, "Amiga keyboard", F2, C_TEXT);
  const char *hint = akCaps ? "Caps Lock is on" : "Shift, Ctrl, Alt, Amiga: tap, then the key";
  text(W - 20 - textW(hint, F1), (HEADER - lineH(F1)) / 2, hint, F1, akCaps ? C_ACCENT : C_DIM);
}

// A press on the keyboard page (release = false) or the finger lifting (akRelease below).
bool akTap(int x, int y) {
  if (backHit().hit(x, y)) {
    akLeave();
    return true;
  }
  const std::vector<AKey> &ks = akKeys();
  for (int i = 0; i < (int)ks.size(); i++) {
    if (!ks[i].r.hit(x, y)) continue;
    uint8_t u = ks[i].usage;
    if (u == AK_CAPS) {  // a lock: down when it goes on, up when it goes off
      akCaps = !akCaps;
      if (!akeysSend(u, akCaps)) showToast("Too many keys at once");
    } else if (akIsMod(u)) {  // latch or let go
      uint8_t bit = 1 << (u - 0xe0);
      akLatched ^= bit;
      if (!akeysSend(u, akLatched & bit)) showToast("Too many keys at once");
    } else {
      akDown = i;
      if (!akeysSend(u, true)) showToast("Too many keys at once");
    }
    dirty = true;
    return true;
  }
  return true;  // the gaps between keys: nothing, and no scrolling either
}

void akRelease() {
  if (akDown < 0) return;
  akeysSend(akKeys()[akDown].usage, false);
  akDown = -1;
  for (int b = 0; b < 8; b++)  // latched modifiers let go after the key they were for
    if (akLatched & (1 << b)) akeysSend(0xe0 + b, false);
  akLatched = 0;
  dirty = true;
}

// ---------- Controls: a title's pad mapping (docs/pad-key-mapping-design-2026-11-28.md) ----------
// Same page as the web launcher's: Port 2 / Port 1 tabs, the 15 mappable pad inputs (19 with the left stick's own, on
// a Pico that has them: ble2b38+) with what each does; tap one, then
// a joystick action or a key. Each choice goes straight to the Pico (`padmap set|clear <title> ...`), which keeps the
// mapping on its card and makes it live at once when the title is the running game; the page then reads it back.
struct PadInput {
  const char *id, *label, *def;  // padmap.c name, PS4 label, what it does unmapped
  const char *stickLabel = nullptr;  // the label when the left stick's own inputs are shown (null: the same)
};
const PadInput PAD_INPUTS[] = {
    {"up", "Up", "joystick up", "D-pad up"},       {"down", "Down", "joystick down", "D-pad down"},
    {"left", "Left", "joystick left", "D-pad left"}, {"right", "Right", "joystick right", "D-pad right"},
    {"lup", "Stick up", "joystick up"},   {"ldown", "Stick down", "joystick down"},
    {"lleft", "Stick left", "joystick left"}, {"lright", "Stick right", "joystick right"},
    {"cross", "Cross (X)", "fire"}, {"circle", "Circle (O)", "fire 2"},
    {"square", "Square", "nothing"},   {"triangle", "Triangle", "nothing"}, {"l1", "L1", "mouse left button"},
    {"r1", "R1", "mouse right button"}, {"l2", "L2", "nothing"},          {"r2", "R2", "nothing"},
    {"l3", "L3 (stick)", "nothing"},   {"r3", "R3 (stick)", "nothing"},    {"share", "Share", "nothing"}};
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

std::string ctlTitle, ctlGame;  // "games/1583" and the game's name
int ctlPort = 2, ctlSel = -1;   // the tab, and the input being picked for (index into PAD_INPUTS)
int64_t ctlClearArmedAt = 0;

bool ctlAcorn = false;   // the Controls page shows an Acorn title's: in its record, per controller; Play sends them
std::string ctlMachine;  // and the machine whose keys it offers
template <int N> void addKeys(std::vector<PKey> &v, const PKey (&k)[N]) { v.insert(v.end(), k, k + N); }
std::vector<PKey> acornKeySet() {  // beside the letters and digits
  std::vector<PKey> v;
  if (ctlMachine == "beeb" || ctlMachine == "master") {
    addKeys(v, KEYS_BBC);
    addKeys(v, KEYS_BBC_F);
  } else if (ctlMachine == "atom") addKeys(v, KEYS_ATOM);
  else addKeys(v, KEYS_ELECTRON);
  return v;
}

// A target as the page shows it: a joystick action, or the key's name (the web launcher's names).
std::string keyName(const std::string &v) {
  for (int i = 0; i < 6; i++)
    if (v == JOY_IDS[i]) return JOY_NAMES[i];
  unsigned u = strtoul(v.c_str(), nullptr, 16);
  if (ctlAcorn) {
    std::vector<PKey> ks = acornKeySet();
    addKeys(ks, KEYS_AZ);
    for (const PKey &k : ks)
      if (k.usage == u) return std::string("key ") + k.label;
    return "key " + v + ", not on this machine";
  }
  if (u >= 0x04 && u <= 0x1d) return std::string("key ") + (char)('A' + u - 0x04);
  if (u >= 0x1e && u <= 0x27) return std::string("key ") + "1234567890"[u - 0x1e];
  if (u >= 0x3a && u <= 0x43) return "key F" + std::to_string(u - 0x39);
  if (u >= 0x59 && u <= 0x61) return "key Pad " + std::to_string(u - 0x58);
  static const std::pair<unsigned, const char *> names[] = {
      {0x29, "Esc"}, {0x4c, "Del"}, {0x4d, "Help"}, {0x35, "`"}, {0x2d, "-"}, {0x2e, "="}, {0x31, "\\"},
      {0x2a, "Backspace"}, {0x2b, "Tab"}, {0x2f, "["}, {0x30, "]"}, {0x28, "Return"}, {0xe0, "Ctrl"},
      {0x39, "Caps Lock"}, {0x33, ";"}, {0x34, "'"}, {0xe1, "Shift (left)"}, {0x36, ","}, {0x37, "."}, {0x38, "/"},
      {0xe5, "Shift (right)"}, {0xe2, "Alt (left)"}, {0xe3, "Amiga (left)"}, {0x2c, "Space"},
      {0xe7, "Amiga (right)"}, {0xe6, "Alt (right)"}, {0x52, "Up"}, {0x51, "Down"}, {0x50, "Left"},
      {0x4f, "Right"}, {0x4a, "Pad ("}, {0x4b, "Pad )"}, {0x54, "Pad /"}, {0x55, "Pad *"}, {0x56, "Pad -"},
      {0x57, "Pad +"}, {0x58, "Enter"}, {0x63, "Pad ."}, {0x62, "Pad 0"}};
  for (const auto &n : names)
    if (n.first == u) return std::string("key ") + n.second;
  return "key " + v;
}

// What the snapshot has for one input on the current tab ("" = unmapped).
std::string ctlTarget(const PicoPadmap &m, int i) {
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
      for (auto &i : p.second) m.map[p.first[0] - '1'].push_back({i.first, i.second});
  return m;
}
FetchState ctlState() { return ctlAcorn ? FETCH_DONE : picoPadmapState(); }
// What an input does when nothing is mapped to it.
std::string ctlDefault(const PicoPadmap &m, int i) {
  if (!ctlAcorn) return PAD_INPUTS[i].def;
  if (isStickInput(i)) {
    bool any = false;
    for (int k = 4; k < 8; k++) any |= k != i && !ctlTarget(m, k).empty();
    return any ? PAD_INPUTS[i].def : "as the D-pad";
  }
  return i < 4 || !strcmp(PAD_INPUTS[i].id, "cross") ? PAD_INPUTS[i].def : "nothing";
}
void ctlSetAcorn(const char *input, const std::string &target);  // "" = unmapped; input nullptr: everything
void ctlSendAcorn();
void ctlOpenAcorn();

void ctlOpen() {
  ctlAcorn = false;
  if (!picoAvailable()) return showToast("No link to the Pico");
  ctlTitle = std::string(secs[cur].dir) + "/" + std::to_string(secs[cur].entries[det.entry].id);  // e.g. games/1583
  ctlGame = det.title;
  ctlPort = 2;
  ctlSel = -1;
  ctlClearArmedAt = 0;
  if (!picoPadmapFetch(ctlTitle)) showToast("Busy, try again");
  page = CONTROLS;
  dirty = true;
}

// One change: the Pico edits the title's file (and the live mapping if it is running), then the page reads it back.
void ctlEdit(const std::string &cmd) {
  if (!picoPadmapFetch(ctlTitle, cmd)) showToast("Busy, try again");
  dirty = true;
}

constexpr int CTL_TOP = HEADER + 76;  // below the tabs
Rect ctlTab(int port) { return {(port == 2) != ctlAcorn ? 20 : 340, HEADER + 12, 300, 52}; }
// pin n of count: three rows of 128 px for 15, four of 108 px for 19
Rect ctlPin(int n, int count) {
  const int cols = 5, gap = 16, pw = (W - 40 - (cols - 1) * gap) / cols, ph = count > 15 ? 108 : 128,
            vgap = count > 15 ? 12 : 16;
  return {20 + (n % cols) * (pw + gap), CTL_TOP + 56 + (n / cols) * (ph + vgap), pw, ph};
}
Rect ctlSend() { return {20, H - BAR + 12, 300, BAR - 24}; }  // an Acorn title's: without a Play
Rect ctlClearAll() { return {W - 380, H - BAR + 12, 360, BAR - 24}; }

void drawControls() {
  fill(0, 0, W, H, C_BG);
  header("Controls: " + ctlGame, "");
  for (int p : {2, 1}) {
    Rect r = ctlTab(p);
    bool on = p == ctlPort;
    fill(r.x, r.y, r.w, r.h, on ? C_ACCENT : C_BTN, 12);
    frame(r.x, r.y, r.w, r.h, C_TEXT, 12);
    std::string l = ctlAcorn ? (p == 1 ? "Controller 1" : "Controller 2") : p == 2 ? "Port 2 (joystick)" : "Port 1 (mouse port)";
    text(r.x + (r.w - textW(l, F1)) / 2, r.y + (r.h - lineH(F1)) / 2, l, F1, on ? C_BG : C_TEXT);
  }
  PicoPadmap m = ctlMap();
  FetchState fs = ctlState();
  bool mine = m.title == ctlTitle;
  if (fs == FETCH_BUSY) text(W - 20 - textW("reading...", F1), HEADER + 26, "reading...", F1, C_DIM);
  if (mine && !m.supported) {
    wrapText(20, CTL_TOP + 20, "This Pico has no pad mappings yet: it needs firmware ble2b36 or later.", F2, C_WARN, W - 40);
    return;
  }
  if (!mine || !m.have) {
    std::string s = fs == FETCH_FAILED && mine ? "Cannot read: " + m.error : std::string("Reading the mapping...");
    textFit(20, CTL_TOP + 20, s, F2, fs == FETCH_FAILED ? C_WARN : C_DIM, W - 40);
    return;
  }
  textFit(20, CTL_TOP + 8,
          m.live ? "This game is the one running: changes work straight away."
                 : "Saved for this game on the Amiga's card: they work the next time you Play it.",
          F1, m.live ? C_ACCENT : C_DIM, W - 40);
  int n = 0;
  std::vector<int> ins = ctlInputs(m);
  bool small = ins.size() > 15;
  for (size_t k = 0; k < ins.size(); k++) {
    int i = ins[k];
    Rect r = ctlPin((int)k, (int)ins.size());
    std::string v = ctlTarget(m, i);
    fill(r.x, r.y, r.w, r.h, v.empty() ? C_ROW_A : C_BTN_DOWN, 12);
    frame(r.x, r.y, r.w, r.h, v.empty() ? C_DIM : C_TEXT, 12);
    textFit(r.x + 14, r.y + (small ? 10 : 16), padLabel(m, i), F2, C_TEXT, r.w - 28);
    textFit(r.x + 14, r.y + (small ? 62 : 74), v.empty() ? ctlDefault(m, i) : keyName(v), F1, v.empty() ? C_DIM : C_TEXT,
            r.w - 28);
  }
  n = m.map[0].size() + m.map[1].size();
  fill(0, H - BAR, W, BAR, C_HEAD);
  if (ctlAcorn) button(ctlSend(), "Send to it now", F1);
  else textFit(20, H - BAR + (BAR - lineH(F1)) / 2, "Tap a button to change it. Options opens the menu and the right stick is the mouse.",
          F1, C_DIM, W - 440);
  if (n) button(ctlClearAll(), "Clear all (both ports)", F1);
}

bool ctlTap(int x, int y, bool release) {
  if (release) return false;
  if (backHit().hit(x, y)) {
    page = ctlAcorn ? ACT : DETAIL;
    dirty = true;
    return true;
  }
  if (ctlAcorn && ctlSend().hit(x, y)) {
    ctlSendAcorn();
    dirty = true;
    return true;
  }
  for (int p : {2, 1})
    if (ctlTab(p).hit(x, y)) {
      ctlPort = p;
      dirty = true;
      return true;
    }
  PicoPadmap m = ctlMap();
  if (m.title != ctlTitle || !m.have || !m.supported) return true;
  if (ctlState() == FETCH_BUSY) return showToast("Busy, try again"), true;
  std::vector<int> ins = ctlInputs(m);
  for (size_t k = 0; k < ins.size(); k++)
    if (ctlPin((int)k, (int)ins.size()).hit(x, y)) {
      ctlSel = ins[k];
      page = CPICK;
      dirty = true;
      return true;
    }
  if (m.map[0].size() + m.map[1].size() && ctlClearAll().hit(x, y)) {
    if (ctlClearArmedAt && nowMs() - ctlClearArmedAt < 4000) {
      ctlClearArmedAt = 0;
      if (ctlAcorn) ctlSetAcorn(nullptr, "");
      else ctlEdit("padmap clear " + ctlTitle);
    } else {
      ctlClearArmedAt = nowMs();
      showToast("Tap Clear all again");
    }
    return true;
  }
  return true;
}

// The picker: the joystick actions and Clear on one row, the Amiga keyboard below.
constexpr int CPICK_KEYS = HEADER + 96;
Rect cpickJoy(int i) { return {12 + i * 156, HEADER + 14, 146, 68}; }
Rect cpickClear() { return {12 + 6 * 156, HEADER + 14, W - 24 - 6 * 156, 68}; }
const std::vector<AKey> &cpickKeys() {
  static std::vector<AKey> amiga = akLayout(CPICK_KEYS), acorn;
  static std::string acornFor;
  if (!ctlAcorn) return amiga;
  if (acornFor == ctlMachine) return acorn;
  acornFor = ctlMachine;  // that machine's keys: letters and digits as on a keyboard, the others below
  acorn.clear();
  const int rh = 76, cw = (W - 24) / 10;
  int y = CPICK_KEYS, k = 0;
  for (int n : AZ_ROWS) {
    int x = 12 + (W - 24 - n * cw) / 2;
    for (int i = 0; i < n; i++, k++) acorn.push_back({{x + i * cw, y, cw - 8, rh - 8}, KEYS_AZ[k].usage, KEYS_AZ[k].label, false});
    y += rh;
  }
  std::vector<PKey> more = acornKeySet();
  for (size_t i = 0; i < more.size(); i++)
    acorn.push_back({{12 + (int)(i % 10) * cw, y + (int)(i / 10) * rh, cw - 8, rh - 8}, more[i].usage, more[i].label, true});
  return acorn;
}

void drawCpick() {
  fill(0, 0, W, H, C_BG);
  PicoPadmap m = ctlMap();
  std::string curv = ctlSel >= 0 ? ctlTarget(m, ctlSel) : "";
  for (int i = 0; i < (ctlAcorn ? 5 : 6); i++) {
    Rect r = cpickJoy(i);
    bool on = curv == JOY_IDS[i];
    fill(r.x, r.y, r.w, r.h, on ? C_ACCENT : C_BTN_DOWN, 10);
    frame(r.x, r.y, r.w, r.h, C_TEXT, 10);
    text(r.x + (r.w - textW(JOY_NAMES[i], F1)) / 2, r.y + (r.h - lineH(F1)) / 2, JOY_NAMES[i], F1, on ? C_BG : C_TEXT);
  }
  if (ctlSel >= 0) {
    Rect r = cpickClear();
    std::string l = "Clear (back to " + ctlDefault(m, ctlSel) + ")";
    fill(r.x, r.y, r.w, r.h, curv.empty() ? C_ROW_A : C_BTN, 10);
    frame(r.x, r.y, r.w, r.h, curv.empty() ? C_DIM : C_TEXT, 10);
    textFit(r.x + 12, r.y + (r.h - lineH(F1)) / 2, l, F1, curv.empty() ? C_DIM : C_TEXT, r.w - 24);
  }
  unsigned curKey = curv.size() == 2 && isxdigit((unsigned char)curv[0]) ? strtoul(curv.c_str(), nullptr, 16) : 0x100;
  for (const AKey &k : cpickKeys()) {
    bool on = k.usage == curKey;
    fill(k.r.x, k.r.y, k.r.w, k.r.h, on ? C_ACCENT : (k.pad ? C_ROW_A : C_BTN), 10);
    frame(k.r.x, k.r.y, k.r.w, k.r.h, C_TEXT, 10);
    const lv_font_t *f = k.label.size() <= 1 || k.label.rfind("\xEF", 0) == 0 ? F2 : F1;
    int tw = textW(k.label, f);
    text(k.r.x + (k.r.w - tw) / 2, k.r.y + (k.r.h - lineH(f)) / 2, k.label, f, on ? C_BG : C_TEXT);
  }
  fill(0, 0, W, HEADER, C_HEAD);
  button(backRect(), "<", F2);
  if (ctlSel >= 0)
    textFit(160, (HEADER - lineH(F2)) / 2,
            std::string(padLabel(m, ctlSel)) + (ctlAcorn ? " of controller " : " on port ") + std::to_string(ctlPort) + ": pick a key or action", F2,
            C_TEXT, W - 180);
}

bool cpickTap(int x, int y, bool release) {
  if (release) return false;
  auto done = [&](const std::string &cmd) {
    if (!cmd.empty()) ctlEdit(cmd);
    page = CONTROLS;
    ctlSel = -1;
    dirty = true;
    return true;
  };
  if (backHit().hit(x, y) || ctlSel < 0) return done("");
  if (ctlState() == FETCH_BUSY) return showToast("Busy, try again"), true;
  if (ctlAcorn) {
    const char *input = PAD_INPUTS[ctlSel].id;
    std::string to;
    bool hit = cpickClear().hit(x, y);
    for (int i = 0; i < 5; i++)
      if (cpickJoy(i).hit(x, y)) hit = true, to = JOY_IDS[i];
    for (const AKey &k : cpickKeys())
      if (k.r.hit(x, y)) {
        char hx[3];
        snprintf(hx, sizeof hx, "%02x", k.usage);
        hit = true;
        to = hx;
      }
    if (!hit) return true;
    ctlSetAcorn(input, to);
    return done("");
  }
  std::string base = ctlTitle + " " + std::to_string(ctlPort) + " " + PAD_INPUTS[ctlSel].id;
  for (int i = 0; i < (ctlAcorn ? 5 : 6); i++)
    if (cpickJoy(i).hit(x, y)) return done("padmap set " + base + " " + JOY_IDS[i]);
  if (cpickClear().hit(x, y)) {
    PicoPadmap m = ctlMap();
    return done(ctlTarget(m, ctlSel).empty() ? "" : "padmap clear " + base);
  }
  for (const AKey &k : cpickKeys())
    if (k.r.hit(x, y)) {
      char hx[3];
      snprintf(hx, sizeof hx, "%02x", k.usage);
      return done("padmap set " + base + " " + hx);
    }
  return true;  // the gaps between keys
}

// ---------- actions ----------
// Per-game machine picks live in /launcher/overrides.json on the card; only real exceptions are kept.
void saveOverrides() {
  std::string out;
  serializeJson(overrides, out);
  const char *tmp = SD_ROOT "/launcher/overrides.tmp", *dst = SD_ROOT "/launcher/overrides.json";
  remove(tmp);
  FILE *f = fopen(tmp, "wb");
  if (!f) return;
  fwrite(out.data(), 1, out.size(), f);
  fclose(f);
  remove(dst);
  rename(tmp, dst);
}

void cycleProfile() {
  int n;
  const char *const *names = profileNames(n);
  if (!n) {
    showToast("No machines defined in the title list");
    return;
  }
  int idx = 0;
  for (int i = 0; i < n; i++)
    if (det.profile == names[i]) idx = i;
  det.profile = names[(idx + 1) % n];
  if (det.profile == det.defProfile) overrides.remove(det.key);
  else overrides[det.key] = det.profile;
  saveOverrides();
  if (libsyncActive()) {  // into the title list on the Pico, for every device (libsync.cpp)
    const Entry &e = secs[cur].entries[det.entry];
    libsyncSetMachine(secs[cur].dir, e.id, e.folder, det.profile == det.defProfile ? std::string() : det.profile);
  }
}

void startPlay() {
  if (!det.unsupported.empty()) return;
  if (!canPlay()) return showToast(det.whdCmds.empty() ? "No disks to play" : "Use Play WHDLoad");
  if (!picoAvailable()) return showToast("No link to the Pico yet");
  PlayRequest r;
  r.title = det.title;
  r.profile = det.profile;
  r.disks = toStrings(det.diskPaths);
  r.hdd = toStrings(det.hdd);
  r.options = det.options;
  r.padmap = std::string(secs[cur].dir) + "/" + std::to_string(secs[cur].entries[det.entry].id);  // e.g. games/1583
  // the drives and what goes in each: the title's plan (its own, else disk k in DF(k)); one of My disks: writing on
  std::vector<Slot> plan = planNow();
  r.drives = plan.size();
  for (const Slot &sl : plan) {
    r.mounts.push_back(sl.disk == -2 ? diskparse::path(sl.my) : sl.disk >= 0 ? det.diskPaths[sl.disk] : std::string());
    if (sl.disk == -2) r.writable = true;
  }
  if (!playStart(r)) return showToast("Already starting something");
  for (int d = 0; d < 4; d++) {  // so a refresh from the Pico keeps this
    Slot sl = d < (int)plan.size() ? plan[d] : Slot();
    drives[d].sec = sl.disk >= 0 ? cur : -1;
    drives[d].entry = sl.disk >= 0 ? det.entry : -1;
    drives[d].disk = sl.disk >= 0 ? sl.disk : sl.disk == -2 ? -3 : -1;
    drives[d].path = d < (int)r.mounts.size() ? r.mounts[d] : std::string();
    drives[d].desc = sl.disk >= 0 ? det.title + ": disk " + det.diskLabels[sl.disk] : slotDesc(sl);
  }
  writeEnabled = r.writable;  // a launch restores write protection (not for one of My disks)
}

// A newer WHDLoad slave: the hard-disk Workbench with the game's update floppy in DF0 (made on the PC,
// tools/build_whdupdate_disks.py). User-Startup runs it (volume WHDLAUNCH): it keeps the old slave as .old, copies the new
// one into the game's drawer and starts the game. Only commands every Pico has.
void startWhdUpdate() {
  if (det.whdUpdAdf.empty()) return;
  if (!picoAvailable()) return showToast("No link to the Pico yet");
  PlayRequest r;
  r.title = det.title + " (slave update)";
  r.profile = det.whdProfile;
  r.options = det.whdOptions;
  r.hdd = toStrings(det.whdHdd);
  r.disks = {det.whdUpdAdf};
  // writable (P 0): the Amiga writes "done" on the floppy when the copy worked (docs/whdupdate-done-2026-12-03.md)
  r.options.push_back({'P', 0});
  r.padmap = std::string(secs[cur].dir) + "/" + std::to_string(secs[cur].entries[det.entry].id);
  r.save = false;  // a one-off job: a power-on must not run it again
  if (!playStart(r)) return showToast("Already starting something");
  for (int d = 0; d < 4; d++) {
    drives[d].sec = drives[d].entry = drives[d].disk = -1;
    drives[d].path = d ? "" : det.whdUpdAdf;
    drives[d].desc = d ? "empty" : "WHDLoad update disk";
  }
  writeEnabled = false;
  if (!det.whdUpdDone) markWhdUpdated(det.key);
  det.whdUpdDone = true;  // the button stays ("Update again"): pressing Play before the update has run would lose it
  det.whdUpdJust = true;
  det.whdUpdState = 0;
  det.whdWatchUntil = nowMs() + 180000;  // look at the floppy every 5 s for 3 minutes, until the Amiga marks it done
  det.whdCheckAt = nowMs() + 5000;
  dirty = true;
}

// The game's WHDLoad version: the hard-disk Workbench's machine and disks, the launch floppy in DF0 with this game's
// start line, written by the Pico (whd) while the Amiga is held in reset and before the floppy is mounted. A Pico
// without the whd command answers "unknown command" and the launch stops before anything changes.
void startPlayWhd() {
  if (det.whdCmds.empty()) return;
  if (!picoAvailable()) return showToast("No link to the Pico yet");
  PlayRequest r;
  r.title = det.title + " (WHDLoad)";
  r.profile = det.whdProfile;
  r.options = det.whdOptions;
  r.hdd = toStrings(det.whdHdd);
  r.disks = {det.whdAdf};
  r.prep = {"eject 0", det.whdCmds[det.whdSel]};
  r.padmap = std::string(secs[cur].dir) + "/" + std::to_string(secs[cur].entries[det.entry].id);  // the game's own
  if (!playStart(r)) return showToast("Already starting something");
  for (int d = 0; d < 4; d++) {
    drives[d].sec = drives[d].entry = drives[d].disk = -1;
    drives[d].path = d ? "" : det.whdAdf;
    drives[d].desc = d ? "empty" : "WHDLoad launch disk";
  }
  writeEnabled = false;
}

#include "ui_multi.inl"

// Returns true if the touch hit something. List rows only act on release (they share the touch with scrolling);
// everything else acts on press so it feels immediate.
bool onTap(int x, int y, bool release) {
  bool hit = true;
  if (playState() != PLAY_IDLE) {  // a launch is showing: it takes every touch
    if (playState() != PLAY_RUNNING) {
      playClear();
      dirty = true;
    }
    return true;
  }
  switch (page) {
    case LANDING:
      if (backHit().hit(x, y)) {
        machOpen();
        return true;
      }
      if (keysBtn().hit(x, y)) {
        akOpen(LANDING);
        return true;
      }
      if (findAllBtn().hit(x, y)) {
        cur = 0;
        findOpen(true, false);
        return true;
      }
      if (myDisksBtn().hit(x, y)) {
        if (!picoAvailable()) showToast("No link to the Pico");
        else mdOpen(LANDING);
        dirty = true;
        return true;
      }
      for (int i = 0; i < AMIGA_SECS; i++)
        if (tileRect(i).hit(x, y)) {
          cur = i;
          favOnly = testedOnly = false;
          scroll = flingV = 0;
          page = LIST;
          dirty = true;
          findClear();  // a section opens with no search
          rebuildVis();
          if (picoAvailable()) favsFetch();  // the shared list may have changed elsewhere
          if (picoAvailable() && playState() != PLAY_RUNNING) libsyncRequest();  // and the title list
          return true;
        }
      return false;
    case LIST: {
      if (backHit().hit(x, y)) {
        if (findAll) findClear();
        if (homePage() == MACHINE) machOpen();
        else page = homePage();
      } else if (cur >= ACORN0 && cur < C64S && testedRect().hit(x, y)) {
        testedOnly = !testedOnly;
        rebuildVis();
        scroll = flingV = 0;
      } else if (findRect().hit(x, y)) {
        findOpen(findAll, true);
        return true;
      } else if (upRect().hit(x, y)) scroll = std::max(0.0f, scroll - (H - HEADER - ROW));
      else if (downRect().hit(x, y)) scroll = std::min(maxScroll(), scroll + (H - HEADER - ROW));
      else if (azRect().hit(x, y)) page = LETTERS;
      else if (cur != C64S && favRect().hit(x, y)) {
        favOnly = !favOnly;
        rebuildVis();
        scroll = flingV = 0;
        if (!favsLoaded() && picoAvailable()) favsFetch();
      } else if (x < W - STRIP && y >= HEADER) {
        if (!release) return false;
        int i = (int)((y - HEADER + scroll) / ROW);
        if (i >= 0 && i < (int)vis.size()) {
          cur = visSec(i);  // a search over all: its section
          if (cur == C64S) openC64(visIdx(i));
          else if (cur >= ACORN0) openAcorn(cur, visIdx(i));
          else openDetail(visIdx(i));
        }
      } else hit = false;
      dirty = true;
      return hit;
    }
    case LETTERS:
      if (backHit().hit(x, y)) page = LIST;
      else {
        hit = false;
        for (int i = 0; i < 27; i++)
          if (letterRect(i).hit(x, y)) {
            jumpTo(letterOf(i));
            page = LIST;
            hit = true;
          }
      }
      dirty = true;
      return hit;
    case DETAIL:
      if (backHit().hit(x, y)) {
        freeDetail();
        page = LIST;
      } else if (keysDetailBtn().hit(x, y)) akOpen(DETAIL);
      else if (favDetailRect().hit(x, y)) {  // shown at once, saved on the Pico in the background
        bool on = !isFav(favKey(det.entry));
        favSet(favKey(det.entry), on);
        showToast(on ? "Added to favourites" : "Taken out of favourites");
      }
      else if (controlsDetailBtn().hit(x, y)) ctlOpen();
      else if (canPlay() && playRect().hit(x, y)) startPlay();
      else if (whdStrip() && whdPlayRect().hit(x, y)) startPlayWhd();
      else if (whdStrip() && !det.whdUpdAdf.empty() && whdUpdRect().hit(x, y)) startWhdUpdate();
      else if (whdStrip() && det.whdCmds.size() > 1 && whdPickRect().hit(x, y))
        det.whdSel = (det.whdSel + 1) % det.whdCmds.size();
      else {
        hit = false;
        for (const BarItem &b : barButtons())
          if (b.r.hit(x, y)) {
            hit = true;
            if (b.id == B_MACH) cycleProfile();
            else if (b.id == B_DISKS) {
              page = DISKS;
              picoDisksFetch();  // what is really in the drives
            }
            else if (b.id == B_MAN) {
              manLoad(manPage > 0 && manPage <= det.manualPages && manPic.ok() ? manPage : 1);
              page = MANUAL;
            } else {
              int id = secs[cur].entries[det.entry].id;
              if (!loadJpeg(entryPath(secs[cur], id, ".sch"), 1, shot)) loadJpeg(entryPath(secs[cur], id, ".scr"), 4, shot);
              page = SHOT;
            }
            break;
          }
      }
      dirty = true;
      return hit;
    case DISKS: {
      if (backHit().hit(x, y)) {
        page = DETAIL;
        dirty = true;
        return true;
      }
      for (int d = 0; d < drivesNow(); d++)
        if (dfHit(d).hit(x, y)) {
          dfSel = d;
          dirty = true;
          return true;
        }
      if (countRow())  // the title's own number of drives
        for (int i = 0; i < 4; i++)
          if (countRect(i).hit(x, y)) {
            if (i + 1 != drivesNow()) saveDrives(i + 1, det.planOwn.empty() ? std::vector<Slot>() : planNow());
            return true;
          }
      bool live = disksLive();
      for (const auto &b : myButtons())  // My Disks: More..., or one of them into the plan / the drive
        if (b.first.hit(x, y)) {
          if (b.second.empty()) {
            if (!picoAvailable()) showToast("No link to the Pico");
            else mdOpen(DISKS, !live);
          } else if (!live) planSet(-2, b.second);
          else {
            std::string path = diskparse::path(b.second);
            int other = -1;
            for (int d = 0; d < 4; d++)
              if (d != dfSel && drives[d].path == path) other = d;
            if (other >= 0) showToast("\"" + b.second + "\" is in DF" + std::to_string(other) + ": eject it there");
            else if (drives[dfSel].path == path && writeEnabled)
              showToast("\"" + b.second + "\" is already in DF" + std::to_string(dfSel));
            else mdInsert(dfSel, b.second, false);
          }
          dirty = true;
          return true;
        }
      if (!live) {  // before Play: the plan
        int nn = det.diskPaths.size(), cells = nn ? nn + 1 : 0;
        if (ejectRect().hit(x, y) && !det.planOwn.empty()) {
          saveDrives(det.drivesOwn, {});
          return true;
        }
        if (blankRect().hit(x, y)) {
          if (!picoAvailable()) showToast("No link to the Pico");
          else mdOpen(DISKS, true);
          dirty = true;
          return true;
        }
        for (int i = 0; i < cells; i++)
          if (diskCell(i, cells).hit(x, y)) {
            planSet(i == nn ? -1 : i, "");
            return true;
          }
        return false;
      }
      if (writeRect().hit(x, y)) {  // toggle floppy write protection (all drives)
        if (!picoAvailable()) {
          showToast("No link to the Pico yet");
          return true;
        }
        std::vector<std::string> inserted;
        for (int d = 0; d < 4; d++) inserted.push_back(drives[d].path);
        if (writeProtectStart(writeEnabled, inserted)) writeEnabled = !writeEnabled;
        dirty = true;
        return true;
      }
      int n = det.diskPaths.size(), op = -3;  // op: which disk index, -1 eject, -2 blank
      if (ejectRect().hit(x, y)) op = -1;
      else if (blankRect().hit(x, y)) {
        if (!picoAvailable()) showToast("No link to the Pico");
        else mdOpen(DISKS);
        dirty = true;
        return true;
      } else
        for (int i = 0; i < n; i++)
          if (diskCell(i, n).hit(x, y)) op = i;
      if (op == -3) return false;
      int other = op >= 0 ? otherDrive(op) : -1;
      if (other >= 0) {  // never the same image in two drives
        showToast(diskName(det.diskLabels[op]) + " is in DF" + std::to_string(other) + ": eject it there first");
        return true;
      }
      if (!picoAvailable()) {
        showToast("No link to the Pico yet");
        return true;
      }
      // a game disk going back after saving to one of My disks: protect the drives again, unless a saved disk stays in
      // the other drive (protection is one setting for both)
      bool savedElsewhere = false;
      for (int d = 0; d < 4; d++)
        if (d != dfSel && !diskparse::savedName(drives[d].path).empty()) savedElsewhere = true;
      bool protect = op >= 0 && writeEnabled && !savedElsewhere;
      bool started = op >= 0    ? swapStart(dfSel, det.diskPaths[op], "disk " + det.diskLabels[op], protect)
                     : op == -1 ? ejectStart(dfSel)
                                : blankStart(dfSel);
      if (started && protect) writeEnabled = false;
      if (started) {
        DriveState &dr = drives[dfSel];
        dr.sec = op >= 0 ? cur : -1;
        dr.entry = op >= 0 ? det.entry : -1;
        dr.disk = op;
        dr.path = op >= 0 ? det.diskPaths[op] : op == -1 ? "" : BLANK_ADF[dfSel];
        dr.desc = op >= 0 ? det.title + ": disk " + det.diskLabels[op] : op == -1 ? "empty" : "blank disk";
        if (op == -2) writeEnabled = true;  // a blank disk is there to be written to
      }
      dirty = true;
      return true;
    }
    case SHOT:
      shot.release();
      page = DETAIL;
      dirty = true;
      return true;
    case MANUAL:
      if (backHit().hit(x, y)) {
        manPic.release();  // the page (up to 1200x2400) is not kept while the detail page shows
        manPage = 1;
        page = DETAIL;
      } else if (manPage > 1 && manPrevRect().hit(x, y)) manLoad(manPage - 1);
      else if (manPage < det.manualPages && manNextRect().hit(x, y)) manLoad(manPage + 1);
      else return false;  // the page itself: drag to scroll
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
    case AKEYS:
      return release ? true : akTap(x, y);  // keys act on press; the lift is akRelease()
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
    case MACHINE: return !release && machineTap(x, y);
    case ACORN: return !release && acornTap(x, y);
    case ACT: return acornTitleTap(x, y, release);
    case C64T: return !release && c64Tap(x, y);
  }
  return hit;
}

// ---------- touch: press, drag, fling (as on the S3 screens) ----------
struct Pointer {
  bool down = false, moved = false, consumed = false, stoppedFling = false;
  int sx = 0, sy = 0;
  float scroll0 = 0;
  int histN = 0;
  int64_t histMs[8];
  int histY[8];
} ptr;

void dragTo(int y) {  // the content moves by exactly how far the finger is from where it began
  float target = ptr.scroll0 - (y - ptr.sy);
  if (page == LIST) scroll = std::clamp(target, 0.0f, maxScroll());
  else if (page == DETAIL) det.scroll = std::clamp(target, 0.0f, detailMax());
  else if (page == WIFI || page == WSCAN) scroll = std::clamp(target, 0.0f, wMax(wifiCount()));
  else if (page == PADS) scroll = std::clamp(target, 0.0f, pMax());
  else if (page == MANUAL) manScroll = std::clamp(target, 0.0f, manMax());
  else if (page == MYDISKS) mdScroll = std::clamp(target, 0.0f, mdMax());
  else if (page == ACT) ac.scroll = std::clamp(target, 0.0f, acornMax());
  else return;
  dirty = true;
}

void pushHist(int y) {
  if (ptr.histN == 8) {
    memmove(ptr.histMs, ptr.histMs + 1, 7 * sizeof ptr.histMs[0]);
    memmove(ptr.histY, ptr.histY + 1, 7 * sizeof ptr.histY[0]);
    ptr.histN = 7;
  }
  ptr.histMs[ptr.histN] = nowMs();
  ptr.histY[ptr.histN++] = y;
}

void touchEvent(lv_event_t *e) {
  lv_point_t p;
  lv_indev_get_point(lv_indev_active(), &p);
  switch (lv_event_get_code(e)) {
    case LV_EVENT_PRESSED:
      ptr = Pointer();
      ptr.down = true;
      ptr.sx = p.x;
      ptr.sy = p.y;
      ptr.scroll0 = page == DETAIL ? det.scroll : page == MANUAL ? manScroll : page == MYDISKS ? mdScroll : page == ACT ? ac.scroll : scroll;
      ptr.stoppedFling = fabsf(flingV) > 0.05f;
      flingV = 0;  // a new touch stops a fling at once
      pushHist(p.y);
      if (onTap(p.x, p.y, false)) ptr.consumed = true;  // buttons act on press
      break;
    case LV_EVENT_PRESSING:
      if (!ptr.down) break;
      if (!ptr.consumed) {
        if (!ptr.moved && abs(p.y - ptr.sy) > DRAG_SLOP) ptr.moved = true;
        if (ptr.moved) dragTo(p.y);
      }
      pushHist(p.y);
      break;
    case LV_EVENT_RELEASED:
      if (!ptr.down) break;
      if (page == AKEYS) akRelease();  // the key goes up with the finger
      if (!ptr.moved && !ptr.consumed && !ptr.stoppedFling) onTap(ptr.sx, ptr.sy, true);
      if (ptr.moved && ptr.histN >= 2 && page == LIST) {  // fling at the finger's last speed
        int last = ptr.histN - 1, first = last;
        while (first > 0 && ptr.histMs[last] - ptr.histMs[first - 1] <= 100) first--;
        int64_t dt = ptr.histMs[last] - ptr.histMs[first];
        if (dt >= 8) flingV = -(float)(ptr.histY[last] - ptr.histY[first]) / dt;
        if (fabsf(flingV) < 0.15f) flingV = 0;
      }
      ptr.down = false;
      break;
    default:
      break;
  }
}

void drawEvent(lv_event_t *e) {
  int64_t t0 = esp_timer_get_time();
  L = lv_event_get_layer(e);
  switch (page) {
    case LANDING: drawLanding(); break;
    case LIST: drawList(); break;
    case LETTERS: drawLetters(); break;
    case DETAIL: drawDetail(); break;
    case SHOT: drawShot(); break;
    case MANUAL: drawManual(); break;
    case DISKS: drawDisks(); break;
    case MYDISKS: drawMyDisks(); break;
    case WIFI: drawWifi(); break;
    case WSCAN: drawWscan(); break;
    case WKEY: drawKeyboard(); break;
    case PADS: drawPads(); break;
    case AKEYS: drawAKeys(); break;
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
  if (!toast.empty()) {
    int w = textW(toast, F2) + 60, h = 90;
    fill((W - w) / 2, H / 2 - h / 2, w, h, C_ACCENT, 16);
    text((W - w) / 2 + 30, H / 2 - lineH(F2) / 2, toast, F2, C_BG);
  }
  L = nullptr;
  drawUsSum += esp_timer_get_time() - t0;
  drewPage = true;
}

// ---------- measuring (temporary): frame times, and a self-scroll of the Games list 10 s after start ----------
void refrEvent(lv_event_t *e) {
  if (lv_event_get_code(e) == LV_EVENT_REFR_START) refrStart = esp_timer_get_time();
  else if (refrStart && drewPage) {
    drewPage = false;
    uint32_t us = esp_timer_get_time() - refrStart;
    frames++;
    frameUsSum += us;
    if (us > frameUsMax) frameUsMax = us;
    refrStart = 0;
  }
}
void report(const char *what) {
  uint32_t rot, bmp, fl;
  lvgl_port_take_stats(&rot, &bmp, &fl);
  if (frames)
    ESP_LOGI(TAG, "%s: %u frames, avg %u ms (max %u), of which draw code %u ms, rotate %u ms, to panel %u ms (%u bands)",
             what, (unsigned)frames, (unsigned)(frameUsSum / frames / 1000), (unsigned)(frameUsMax / 1000),
             (unsigned)(drawUsSum / frames / 1000), (unsigned)(rot / frames / 1000), (unsigned)(bmp / frames / 1000),
             (unsigned)(fl / frames));
  if (frames)
    ESP_LOGI(TAG, "  list parts per frame (ms): background %u, row fills %u, icons %u, texts %u, header+strip %u",
             (unsigned)(partUs[0] / frames / 1000), (unsigned)(partUs[1] / frames / 1000),
             (unsigned)(partUs[2] / frames / 1000), (unsigned)(partUs[3] / frames / 1000),
             (unsigned)(partUs[4] / frames / 1000));
  memset(partUs, 0, sizeof partUs);
  frames = frameUsSum = frameUsMax = drawUsSum = 0;
}

// Every frame: fling, toast, the launch overlay, icons arriving, the footer; redraw when anything changed.
volatile uint32_t reloadMask;  // sections whose files were replaced (uiReloadSection), handled by tick()

void reloadSections() {
  uint32_t m = __atomic_exchange_n(&reloadMask, 0u, __ATOMIC_SEQ_CST);
  for (int s = 0; s < nsecs; s++) {
    if (!(m & (1u << s))) continue;
    // the pages of that section point into its index: the open title is found again by its number after the index is
    // read again (its page stays, showing the new details); the list stays; a title that went: back to the list
    bool here = cur == s && !firstRun;
    bool onList = (here || (findAll && !firstRun && s >= groupFrom() && s <= groupTo())) && (page == LIST || page == LETTERS);
    bool onTitle = here && s < ACORN0 && (page == DETAIL || page == SHOT || page == DISKS || page == MANUAL || page == CONTROLS ||
                            page == CPICK || (page == MYDISKS && mdBack == DETAIL));
    int keepId = onTitle && det.entry >= 0 && det.entry < (int)secs[s].entries.size() ? secs[s].entries[det.entry].id : -1;
    Page was = page;
    if (here && page == MYDISKS && keepId < 0) mdBack = LANDING;
    bool ok = loadSection(secs[s]);
    if (here || onList || onTitle || findAll) {  // (a search over all sections holds entries of this one)
      rebuildVis();
      scroll = std::clamp(scroll, 0.0f, maxScroll());
    }
    if (onTitle) {
      int ni = -1;
      for (int i = 0; i < (int)secs[s].entries.size(); i++)
        if (secs[s].entries[i].id == keepId) {
          ni = i;
          break;
        }
      if (ni < 0) {
        freeDetail();
        page = LIST;
        if (was == MYDISKS) {
          page = MYDISKS;
          mdBack = LIST;
        }
      } else if (was == DETAIL)
        openDetail(ni);  // the title's page again, with its new details
      else
        det.entry = ni;  // its screenshot, disks, manual, controls: the same title
    }
    int msg = -1 - s;
    xQueueSend(iconQueue, &msg, portMAX_DELAY);
    ESP_LOGI(TAG, "%s reloaded: %u entries%s", secs[s].dir, (unsigned)secs[s].entries.size(), ok ? "" : " (index missing!)");
    showToast(std::string(secs[s].name) + " updated");
    dirty = true;
  }
}

void tick(lv_timer_t *) {
  static int64_t last, doneAt, lastPlayDraw, benchAt;
  int64_t now = nowMs(), dt = last ? now - last : 0;
  last = now;
  if (reloadMask) reloadSections();
  if (!benchAt) benchAt = UI_BENCH ? now + 10000 : -1;
  if (benchAt > 0 && now >= benchAt) {  // the self-scroll: 3 s at ~1 row a frame, as a quick drag would
    if (page != LIST) {
      cur = 1;
      scroll = 0;
      page = LIST;
      report("idle");
    }
    scroll = std::min(maxScroll(), scroll + 25.0f);
    dirty = true;
    if (now >= benchAt + 3000) {
      report("scrolling the Games list");
      benchAt = -1;
    }
  }
  if (!ptr.down && flingV != 0 && page == LIST) {
    scroll += flingV * dt;
    if (scroll <= 0 || scroll >= maxScroll()) {
      scroll = std::clamp(scroll, 0.0f, maxScroll());
      flingV = 0;
    }
    flingV *= expf(-(float)dt / 350.0f);
    if (fabsf(flingV) < 0.02f) flingV = 0;
    dirty = true;
  }
  if (!toast.empty() && now > toastUntil) {
    toast.clear();
    dirty = true;
  }
  PlayState ps = playState();
  if (ps == PLAY_RUNNING && now - lastPlayDraw > 150) {
    lastPlayDraw = now;
    dirty = true;
  }
  if (ps == PLAY_DONE) {
    if (!doneAt) {
      doneAt = now;
      dirty = true;
    } else if (now - doneAt > 2500) {
      playClear();
      doneAt = 0;
      dirty = true;
    }
  } else {
    if (doneAt) dirty = true;
    doneAt = 0;
  }
  {  // the WiFi pages: redraw as the background read progresses and finishes
    static FetchState lastFs = FETCH_IDLE;
    static int64_t lastFsDraw;
    FetchState fs = picoWifiState();
    bool onWifi = page == WIFI || page == WSCAN;
    if (fs != lastFs) {
      lastFs = fs;
      if (onWifi) dirty = true;
    }
    if (onWifi && fs == FETCH_BUSY && now - lastFsDraw > 250) {
      lastFsDraw = now;
      dirty = true;
    }
    // a WiFi change finished and its overlay is gone: back to the list after a join, and read the new state
    static PlayState lastPs = PLAY_IDLE;
    if (wifiOpActive && lastPs != PLAY_IDLE && ps == PLAY_IDLE) {
      wifiOpActive = false;
      if (firstRun && lastPs == PLAY_DONE && page == WKEY) {  // joined: the screen saves the same network
        std::string p = kbText;
        kbText.clear();
        frFinish(kbSsid, p);
      } else if (lastPs == PLAY_DONE && page == WKEY) {
        page = WIFI;
        scroll = 0;
        kbText.clear();
      }
      wsel.clear();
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
  {  // Controls: redraw when the mapping (or an edit's result) arrives; say why an edit failed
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
  {  // My disks: take the Pico's word for the drives and write protection; read again after each change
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
      if (lastPs == PLAY_DONE && page == WKEY && kbDisk) {  // the new disk is made and in the drive
        page = MYDISKS;
        kbText.clear();
      }
      if (page == MYDISKS) picoDisksFetch();
      dirty = true;
    }
    lastPs = ps;
  }
  {  // the Controllers page: read again every few seconds (more often while a search runs), redraw on news
    static FetchState lastFs = FETCH_IDLE;
    static PlayState lastPs = PLAY_IDLE;
    FetchState fs = picoPadsState();
    if (fs != lastFs) {
      lastFs = fs;
      if (page == PADS) dirty = true;
    }
    if (padsOpActive && lastPs != PLAY_IDLE && ps == PLAY_IDLE) {
      padsOpActive = false;
      psel.clear();
      padsNextFetch = 0;
    }
    lastPs = ps;
    if (page == PADS && ps == PLAY_IDLE && fs != FETCH_BUSY && now >= padsNextFetch) padsRefresh();
  }
  if (page == AKEYS) {  // a key that could not be sent
    std::string e = akeysTakeError();
    if (!e.empty()) showToast(e);
  }
  if (iconArrived) {
    iconArrived = false;
    if (page == LIST || page == DETAIL) dirty = true;
  }
  if (favsChanged()) {
    if (page == LIST || page == LETTERS) {
      rebuildVis();
      scroll = std::clamp(scroll, 0.0f, maxScroll());
    }
    if (page == LIST || page == DETAIL) dirty = true;
  }
  {
    std::string m = favsTakeMessage();
    if (!m.empty()) showToast(m);
  }
  for (uint32_t k : libsyncTakeTitles()) {  // a title's page file written: its open page shows it again
    static const char *const dirs2[4] = {"workbench", "games", "demos", "utils"};
    if ((page != DETAIL && page != DISKS) || (k >> 16) > 3 || strcmp(secs[cur].dir, dirs2[k >> 16]) != 0) continue;
    if (det.entry < 0 || det.entry >= (int)secs[cur].entries.size() || secs[cur].entries[det.entry].id != (k & 0xffff)) continue;
    float sc = det.scroll;
    openDetail(det.entry);  // its new details (a slave update recorded, a note, a manual)
    det.scroll = sc;
    dirty = true;
  }
  if (libsyncTakeSystem()) {  // system.json changed: the machines
    loadMachines();
    dirty = true;
  }
  if (libsyncTakeMachines()) {  // the machine choices changed (the title list): the open title's button follows
    size_t len;
    if (char *j = slurp(SD_ROOT "/launcher/overrides.json", len)) {
      overrides.clear();
      deserializeJson(overrides, j, len);
      free(j);
    }
    if (page == DETAIL && det.machineEditable && !det.key.empty()) {
      const char *ov = overrides[det.key] | (const char *)nullptr;
      std::string now = ov ? std::string(ov) : det.defProfile;
      if (now != det.profile) {
        det.profile = now;
        dirty = true;
      }
    }
  }
  {
    std::string m = libsyncTakeMessage();
    if (!m.empty()) showToast(m);
  }
  if (footerChanged) {
    xSemaphoreTake(footerMu, portMAX_DELAY);
    footer = footerNext;
    footerChanged = false;
    xSemaphoreGive(footerMu);
    if (page == LANDING || page == MACHINE || page == ACORN) dirty = true;
  }
  if (dirty) {
    dirty = false;
    lv_obj_invalidate(root);
  }
}
// the machines, from the title list's copy on this card (libsync.cpp keeps it; play.cpp has none of its own)
void loadMachines() {
  size_t len;
  if (char *j = slurp(SD_ROOT "/launcher/lib/system.json", len)) {
    playSetMachines(j, len);
    free(j);
  }
}
}  // namespace

void uiStart(Section *sections, int count) {
  secs = sections;
  nsecs = count;
  C_BG = lv_color_make(0, 24, 56);
  C_ROW_A = lv_color_make(0, 36, 80);
  C_ROW_B = lv_color_make(0, 46, 98);
  C_HEAD = lv_color_make(0, 85, 170);
  C_TEXT = lv_color_make(255, 255, 255);
  C_DIM = lv_color_make(150, 170, 200);
  C_ACCENT = lv_color_make(255, 136, 0);
  C_WARN = lv_color_make(255, 90, 90);
  C_BTN = lv_color_make(0, 60, 130);
  C_BTN_DOWN = lv_color_make(0, 120, 60);
  if (!footerMu) footerMu = xSemaphoreCreateMutex();

  size_t len;
  if (char *j = slurp(SD_ROOT "/launcher/overrides.json", len)) {
    deserializeJson(overrides, j, len);
    free(j);
  }
  loadMachines();
  iconQueue = xQueueCreate(48, sizeof(int));
  xTaskCreate(iconTask, "icons", 8192, nullptr, 1, nullptr);
  akeysStart();  // the Amiga keyboard's sender
  firstRun = !net_has_config();
  frMoved = newSystemAsked();
  if (firstRun) {
    page = FIRST;
    ESP_LOGI(TAG, "setup: no wifi.json on the card: first-run setup");
  }

  lv_obj_t *scr = lv_screen_active();
  lv_obj_clean(scr);
  lv_obj_set_style_bg_color(scr, C_BG, 0);
  root = lv_obj_create(scr);
  lv_obj_remove_style_all(root);
  lv_obj_set_size(root, W, H);
  lv_obj_set_pos(root, 0, 0);
  lv_obj_remove_flag(root, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(root, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(root, drawEvent, LV_EVENT_DRAW_MAIN, nullptr);
  lv_obj_add_event_cb(root, touchEvent, LV_EVENT_PRESSED, nullptr);
  lv_obj_add_event_cb(root, touchEvent, LV_EVENT_PRESSING, nullptr);
  lv_obj_add_event_cb(root, touchEvent, LV_EVENT_RELEASED, nullptr);
  lv_timer_create(tick, 16, nullptr);
  lv_display_add_event_cb(lv_display_get_default(), refrEvent, LV_EVENT_REFR_START, nullptr);
  lv_display_add_event_cb(lv_display_get_default(), refrEvent, LV_EVENT_REFR_READY, nullptr);
  ESP_LOGI(TAG, "pages up");
}

bool uiFirstRun() { return firstRun; }

bool uiReloadSection(const char *dir) {
  for (int s = 0; s < nsecs && s < 32; s++)
    if (strcmp(secs[s].dir, dir) == 0) {
      __atomic_or_fetch(&reloadMask, 1u << s, __ATOMIC_SEQ_CST);
      return true;
    }
  return false;
}

void uiStatus(const std::string &s) {
  if (!footerMu) footerMu = xSemaphoreCreateMutex();
  xSemaphoreTake(footerMu, portMAX_DELAY);
  if (s != footerNext) {
    footerNext = s;
    footerChanged = true;
  }
  xSemaphoreGive(footerMu);
}
