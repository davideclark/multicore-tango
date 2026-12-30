// The pages of a multicore board at 1280x800, as the small screens' (screen/src/ui_multi.inl: keep the behaviour in step) and
// the Android app's: the first page (which machine), the Acorns' home and title page, the C64's title page. Included by
// ui.cpp inside its namespace: it draws with that file's helpers.

}  // namespace (the logos are the linker's)
extern "C" {
extern const uint8_t logoAmiga[] asm("_binary_amiga_565_start");
extern const uint8_t logoAcorn[] asm("_binary_acorn_565_start");
extern const uint8_t logoC64[] asm("_binary_c64_565_start");
}
namespace {
constexpr int LOGO_W = 352, LOGO_H = 144;  // logos/make_logos.py

const lv_image_dsc_t *logo(int i) {
  static lv_image_dsc_t d[3];
  static const uint8_t *const px[3] = {logoAmiga, logoAcorn, logoC64};
  if (!d[i].data) {
    d[i].header.magic = LV_IMAGE_HEADER_MAGIC;
    d[i].header.cf = LV_COLOR_FORMAT_RGB565;
    d[i].header.w = LOGO_W;
    d[i].header.h = LOGO_H;
    d[i].header.stride = LOGO_W * 2;
    d[i].data_size = LOGO_W * LOGO_H * 2;
    d[i].data = px[i];
  }
  return &d[i];
}

std::string todayText() {  // "" until the screen has the time (WiFi)
  time_t t = time(nullptr);
  if (t < 1700000000) return "";
  char b[12];
  strftime(b, sizeof b, "%Y-%m-%d", localtime(&t));
  return b;
}
bool noLink() {
  if (picoAvailable()) return false;
  showToast("No link to the Pico");
  return true;
}
void textMid(const Rect &r, int y, const std::string &s, const lv_font_t *f, lv_color_t c) { text(r.x + (r.w - textW(s, f)) / 2, y, s, f, c); }

// ---------- first page: the machines ----------
int64_t machNextFetch = 0, updArmedAt = 0;
Rect machTile(int i) {
  int w = (W - 4 * 20) / 3;
  return {20 + i * (w + 20), 156, w, 400};
}
Rect updBtn() { return {W - 380, 590, 360, 72}; }

void machOpen() {
  page = MACHINE;
  machNextFetch = updArmedAt = 0;
  dirty = true;
}

std::string runningText() {
  rules::Now n = machinesNow();
  if (n.running.size()) return "Running now: " + std::string(rules::coreName(n.running));
  if (n.error.size()) return n.error;
  return machinesState() == FETCH_FAILED ? "The board doesn't answer. Is it on?" : "Asking which machine runs...";
}

void drawMachine() {
  fill(0, 0, W, H, C_BG);
  Rect r = systemBtn();
  std::string t = netSystemName();
  frame(r.x, r.y, r.w, r.h, C_BTN, 12);
  textFit(r.x + 10, r.y + (r.h - lineH(F2)) / 2, t.empty() ? std::string("RETRO NANO") : t, F2, C_ACCENT, r.w - 20);
  button(wifiBtn(), "WiFi", F2);
  button(padsBtn(), "Controllers", F1);
  rules::Now n = machinesNow();
  textFit(24, 104, runningText(), FB, n.running.empty() && n.error.size() ? C_WARN : C_TEXT, W - 48);
  static const struct { uint8_t c[3]; const char *name, *l1, *l2; } T[3] = {
      {{0x00, 0x55, 0xAA}, "Amiga", "Games, demos, Workbench", "and utilities"},
      {{0x1F, 0x8F, 0x50}, "Acorn", "BBC Micro, Master,", "Electron and Atom"},
      {{0x6A, 0x45, 0xC0}, "Commodore 64", "Cartridges and disks", ""}};
  for (int i = 0; i < (n.onlyAmiga ? 1 : 3); i++) {
    Rect k = machTile(i);
    fill(k.x, k.y, k.w, k.h, lv_color_make(T[i].c[0], T[i].c[1], T[i].c[2]), 20);
    bool on = i == 0 ? rules::isAmiga(n.running) : i == 1 ? rules::isAcorn(n.running) : n.running == "c64";
    frame(k.x, k.y, k.w, k.h, on ? C_ACCENT : C_TEXT, 20, on ? 8 : 3);
    image(logo(i), k.x + (k.w - LOGO_W) / 2, k.y + 40);
    textMid(k, k.y + 220, T[i].name, textW(T[i].name, F3) > k.w - 40 ? F2 : F3, C_TEXT);
    textMid(k, k.y + 296, T[i].l1, FB, C_TEXT);
    textMid(k, k.y + 330, T[i].l2, FB, C_TEXT);
  }
  if (!n.onlyAmiga) {
    rules::Update u = machinesUpdate();
    wrapText(24, 590, u.known ? u.text : std::string("Updates come on a USB stick in the board."), FB, C_TEXT, u.offered ? W - 440 : W - 48);
    if (u.offered) button(updBtn(), "Start update " + std::to_string(u.offered), FB, true);
  }
  textFit(20, H - 40, footer, F1, C_DIM, W - 40);
}

bool machineTap(int x, int y) {
  dirty = true;
  if (wifiBtn().hit(x, y)) return noLink() || (wifiOpen(WIFI), true);
  if (padsBtn().hit(x, y)) return noLink() || (padsOpen(), true);
  if (systemBtn().hit(x, y)) return page = SYSTEM, true;
  rules::Now n = machinesNow();
  for (int i = 0; i < (n.onlyAmiga ? 1 : 3); i++) {
    if (!machTile(i).hit(x, y)) continue;
    findClear();
    favOnly = testedOnly = false;
    cur = i == 0 ? 0 : i == 1 ? ACORN0 : C64S;
    scroll = flingV = 0;
    page = i == 0 ? LANDING : i == 1 ? ACORN : LIST;
    if (i == 2) {
      rebuildVis();
      multisyncC64();
    } else if (picoAvailable()) {
      favsFetch();
      libsyncRequest();
    }
    return true;
  }
  rules::Update u = machinesUpdate();
  if (u.offered && updBtn().hit(x, y)) {
    if (noLink()) return true;
    std::string nr = std::to_string(u.offered);
    if (!updArmedAt || nowMs() - updArmedAt > 5000) {
      updArmedAt = nowMs();
      showToast("Tap again to install update " + nr + ". Leave the board on until it is done.");
      return true;
    }
    updArmedAt = 0;
    if (!opStart({"update start " + nr}, "Update " + nr, "The board installs it by itself", "Starting the update...",
                 "See the board's own picture", "Could not start it"))
      showToast("Busy, try again");
    return true;
  }
  return false;
}

void machineTick(PlayState ps) {
  if ((page != MACHINE && page != ACORN) || firstRun || ps != PLAY_IDLE || nowMs() < machNextFetch) return;
  rules::Now n = machinesNow();
  if (machinesFetch(page == MACHINE)) machNextFetch = nowMs() + (n.running.empty() || n.running == "rescue" ? 5000 : 30000);
}

// ---------- the Acorns' home ----------
const char *const ACORN_IDS[4] = {"beeb", "master", "electron", "atom"};
Rect acTile(int i) { return {20 + (i % 2) * 630, HEADER + 20 + (i / 2) * 176, 610, 160}; }
Rect acRowAt(int i, int y) {
  int w = (W - 40 - 3 * 16) / 4;
  return {20 + i * (w + 16), y, w, 76};
}
Rect acMach(int i) { return acRowAt(i, 508); }
Rect acRow(int i) { return acRowAt(i, 600); }
Rect acSave() { return {W - 340, 690, 320, 56}; }

std::string unsavedText() {
  int n = acornPending();
  if (!n) return "";
  std::string why = acornWhy(), s = std::to_string(n) + (n == 1 ? " change" : " changes") + " not on the card yet: ";
  if (why == "atom" || why == "acorn")
    return s + "saving restarts the " + std::string(rules::coreName(machinesNow().running)) + ", so it is done with the next Play.";
  return s + (why.size() ? why + ". It is tried again." : std::string("being saved."));
}
bool savingHeld() {
  std::string w = acornWhy();
  return acornPending() && (w == "atom" || w == "acorn");
}

void drawAcorn() {
  fill(0, 0, W, H, C_BG);
  static const uint8_t c[4][3] = {{0x1F, 0x8F, 0x50}, {0x00, 0x6E, 0x8C}, {0xB0, 0x5A, 0x10}, {0x70, 0x40, 0x90}};
  for (int i = 0; i < 4; i++) {
    Rect r = acTile(i);
    fill(r.x, r.y, r.w, r.h, lv_color_make(c[i][0], c[i][1], c[i][2]), 20);
    frame(r.x, r.y, r.w, r.h, C_TEXT, 20, 3);
    const Section &s = secs[ACORN0 + i];
    textFit(r.x + 30, r.y + 32, s.name, textW(s.name, F3) > r.w - 60 ? F2 : F3, C_TEXT, r.w - 60);
    size_t n = s.entries.size();
    text(r.x + 30, r.y + 104, n ? std::to_string(n) + " titles" : std::string("not copied yet"), FB, C_TEXT);
  }
  rules::Now n = machinesNow();
  textFit(24, 464, runningText(), FB, n.running.empty() && n.error.size() ? C_WARN : C_TEXT, W - 48);
  for (int i = 0; i < 4; i++) button(acMach(i), rules::coreName(ACORN_IDS[i]), FB, n.running == ACORN_IDS[i]);
  static const char *const row[4] = {"Break", "Reset", "Test joystick", "Check the list"};
  for (int i = 0; i < 4; i++) button(acRow(i), row[i], FB);
  std::string u = unsavedText();
  if (u.size()) {
    wrapText(24, 692, u, F1, starGold(), savingHeld() ? W - 400 : W - 48);
    if (savingHeld()) button(acSave(), "Save now (restarts it)", F1);
  }
  textFit(20, H - 40, footer, F1, C_DIM, W - 40);
  header("Acorn", "");
  button(headerBtn(), "Search", F2);
}

bool acornBusy() {
  showToast("Busy, try again");
  return true;
}

// Keys to the Acorn that runs: Break, or to a fresh BASIC prompt.
void acornKeys(bool full) {
  std::string run = machinesNow().running;
  rules::System sys;
  if (noLink()) return;
  if (!rules::isAcorn(run)) return showToast("No Acorn is running");
  if (!acornSystem(sys) || !sys.machines.count(run)) return showToast("The Acorn list isn't on this screen yet");
  rules::Lines l = full ? rules::resetCommands(sys, sys.machines[run], false) : rules::breakKey();
  if (full) l.pop_back();  // nothing follows: no need to wait for its prompt
  if (!opStart(std::vector<std::string>(l.begin(), l.end()), rules::coreName(run), full ? "Reset" : "Break", full ? "Reset..." : "Break...",
               full ? "Reset" : "Break sent", "Could not send it", 8000, run.c_str()))
    acornBusy();
}

void acornPlay(const std::string &title, const std::string &id, const std::string &machine, const rules::Start &s,
               const rules::Controls &c) {
  if (noLink()) return;
  AcornRequest r;
  r.title = title;
  r.id = id;
  r.machine = machine;
  r.start = s;
  r.controls = c;
  if (!acornStart(pico, r)) acornBusy();
}

bool acornTap(int x, int y) {
  dirty = true;
  if (backHit().hit(x, y)) return machOpen(), true;
  if (headerBtn().hit(x, y)) {
    cur = ACORN0;
    findOpen(true, false);
    return true;
  }
  for (int i = 0; i < 4; i++) {
    if (acTile(i).hit(x, y)) {
      cur = ACORN0 + i;
      scroll = flingV = 0;
      page = LIST;
      favOnly = testedOnly = false;
      findClear();
      rebuildVis();
      if (picoAvailable()) {
        favsFetch();
        libsyncRequest();
      }
      return true;
    }
    if (acMach(i).hit(x, y)) {
      if (noLink()) return true;
      if (machinesNow().running == ACORN_IDS[i]) showToast("The " + std::string(rules::coreName(ACORN_IDS[i])) + " is running already");
      else if (!machineStart(pico, ACORN_IDS[i])) acornBusy();
      return true;
    }
    if (acRow(i).hit(x, y)) {
      if (i < 2) acornKeys(i == 1);
      else if (i == 2)
        acornPlay("Joystick test", "", machinesNow().running == "master" ? "master" : "beeb", rules::joystickTest(), {});
      else if (!noLink()) {
        libsyncRequest();
        showToast("Looking for changes");
      }
      return true;
    }
  }
  if (savingHeld() && acSave().hit(x, y)) {
    if (!noLink() && !saveStart(pico)) acornBusy();
    return true;
  }
  return false;
}

// ---------- an Acorn title ----------
enum AcWhat { AC_DISKMENU, AC_FILE, AC_OTHER, AC_TEXT };
struct AcBtn { Rect r; std::string label; AcWhat what; int arg; };
struct AcornPage {
  int sec = -1;  // index into secs
  uint16_t id = 0;
  char letter = 0;
  bool there = false, asked = false, allText = false;
  JsonDocument rec, disk;
  std::string machine;
  rules::Start start, diskStart;
  std::vector<rules::DiskFile> files;
  std::vector<uint32_t> others;  // titles on the same disk: section << 16 | entry
  Pic shot;
  float scroll = 0;
  int height = 0;
} ac;
std::string acId() { return std::string(secs[ac.sec].dir) + "/" + std::to_string(ac.id); }
std::string acStr(const char *k) { return ascii(ac.rec[k] | ""); }

void acornShot() {
  ac.shot.release();
  std::string p = entryPath(secs[ac.sec], ac.id, ART_SHOT);
  if (fileExists(p)) {
    if (loadJpeg(p, 1, ac.shot) && ac.shot.w > 480) halve(ac.shot);  // up to 960x600 on the card
  } else if (!ac.asked && ac.rec["media"]["screen"].size()) {
    ac.asked = true;
    multisyncPicture(ac.sec - ACORN0, ac.id);
  }
}

// The record again: after a change here, or when the list brought a new one.
void acornReload() {
  const char *dir = secs[ac.sec].dir;
  ac.rec.clear();
  ac.disk.clear();
  ac.files.clear();
  ac.others.clear();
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
    for (const rules::DiskFile &f : rules::filesOf(d))
      if (f.runs()) ac.files.push_back(f);
    for (int s = ACORN0; s < ACORN0 + 2; s++)
      for (int i = 0; i < (int)secs[s].entries.size(); i++)
        if (secs[s].entries[i].disks == number && !(s == ac.sec && secs[s].entries[i].id == ac.id)) ac.others.push_back((uint32_t)s << 16 | i);
  }
  dirty = true;
}

void openAcorn(int sec, int i) {
  const Entry &e = secs[sec].entries[i];
  ac.sec = cur = sec;
  ac.id = e.id;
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
  static const int w[6] = {264, 200, 220, 160, 140, 140};
  int x = W - 16;
  for (int k = 0; k <= i; k++) x -= w[k] + (k ? 12 : 0);
  return {x, H - BAR + 12, w[i], BAR - 24};
}

// The page from the header down: drawn, or (draw false) only measured, for the taps and the scroll limit. Drawing goes band
// by band (LVGL), so nothing of the page's state is changed in it.
int acornBody(bool draw, std::vector<AcBtn> *btns) {
  const int top = HEADER, bottom = H - BAR;
  const int y0 = HEADER + 16 - (int)ac.scroll;
  int y = y0, x = 24, w = W - 48;
  if (ac.shot.ok()) {
    if (draw) image(&ac.shot.dsc, 24, y0);
    x = 24 + ac.shot.w + 28;
    w = W - x - 24;
  }
  auto on = [&](int yy, int h) { return draw && yy + h > top && yy < bottom; };
  auto wrap = [&](int xx, const std::string &s, const lv_font_t *f, lv_color_t c, int ww) {
    int h = wrapHeight(s, f, ww);
    if (h && on(y, h)) wrapText(xx, y, s, f, c, ww);
    return h;
  };
  y += wrap(x, acStr("title"), F3, C_TEXT, w) + 12;
  auto line = [&](const char *label, const std::string &v) {
    if (v.empty()) return;
    if (on(y, 32)) text(x, y, label, F1, C_DIM);
    y += std::max(32, wrap(x + 170, v, F1, C_TEXT, w - 170) + 6);
  };
  if (!ac.there) y += wrap(x, "This title has been removed from the list (on another launcher).", FB, C_WARN, w) + 12;
  bool isDisk = !strcmp(secs[ac.sec].dir, "disks");
  if (!isDisk) line("Publisher", acStr("publisher"));
  line("Kind", acStr("genre"));
  std::string coll;
  for (JsonVariantConst c : ac.rec["collections"].as<JsonArrayConst>()) coll += std::string(coll.empty() ? "" : ", ") + ascii(c | "").c_str();
  line("Collection", coll);
  if (acHasDisk()) {
    line("Disk", std::to_string((int)(ac.disk["entry"] | 0)) + " (" + ascii(ac.disk["name"] | "") + ")");
    if (!ac.disk["second"].isNull()) line("Second side", "disk " + std::to_string((int)(ac.disk["second"] | 0)) + ", in drive 2");
    if (!ac.disk["first"].isNull()) line("First side", "disk " + std::to_string((int)(ac.disk["first"] | 0)) + ", in drive 0");
  }
  line("Machine", rules::coreName(ac.machine));
  line("Tested", acStr("tested"));
  if (ac.shot.ok()) y = std::max(y, y0 + ac.shot.h);
  y += 20;
  // from here over the whole width
  auto heading = [&](const char *head) {
    if (on(y, 34)) text(24, y, head, FB, C_ACCENT);
    y += 34;
  };
  auto para = [&](const char *head, const std::string &s) {
    if (s.empty()) return;
    heading(head);
    y += wrap(24, s, FB, C_TEXT, W - 48) + 20;
  };
  int bx = 24;
  auto flow = [&](const std::string &label, AcWhat what, int arg) {
    int bw = std::min(W - 48, textW(label, F1) + 40);
    if (bx + bw > W - 24 && bx > 24) {
      bx = 24;
      y += 68;
    }
    Rect r = {bx, y, bw, 56};
    if (on(y, 56)) button(r, label, F1);
    if (btns) btns->push_back({r, label, what, arg});
    bx += bw + 12;
  };
  auto endFlow = [&]() {
    if (bx > 24) {
      bx = 24;
      y += 76;
    }
  };
  if (acLists()) y += wrap(24, "This disk doesn't start by itself: pick a program below.", FB, C_ACCENT, W - 48) + 14;
  if (ac.diskStart.ok && !(ac.diskStart == ac.start) && !rules::onlyLists(ac.diskStart)) {
    flow("Disk's own menu", AC_DISKMENU, 0);
    endFlow();
  }
  std::string unsaved = unsavedText();
  if (unsaved.size()) y += wrap(24, unsaved, F1, starGold(), W - 48) + 16;
  para("How to start and play", acStr("notes"));
  std::string about = acStr("about");
  if (about.empty()) {
    about = ascii(ac.rec["wiki"]["text"] | "");
    if (about.size()) about += "\n(From \"" + ascii(ac.rec["wiki"]["title"] | "") + "\" on Wikipedia, CC BY-SA 4.0)";
  }
  para("About", about);
  if (ac.files.size()) {
    heading("Programs on the disk");
    for (size_t i = 0; i < ac.files.size(); i++) {
      const std::string &n = ac.files[i].name;
      flow(ascii(n.compare(0, 2, "$.") ? n.c_str() : n.c_str() + 2), AC_FILE, i);
    }
    endFlow();
  }
  if (ac.others.size()) {
    heading("Also on this disk");
    for (size_t i = 0; i < ac.others.size(); i++) flow(secs[ac.others[i] >> 16].entries[ac.others[i] & 0xffff].title, AC_OTHER, i);
    endFlow();
  }
  std::string ins = acStr("instructions");
  if (ins.size()) {
    bool longer = ins.size() > 900;
    para("Instructions from the disk", longer && !ac.allText ? ins.substr(0, 900) + "..." : ins);
    if (longer) {
      flow(ac.allText ? "Less" : "Read all", AC_TEXT, 0);
      endFlow();
    }
  }
  return y - y0;
}

void drawAcornTitle() {
  fill(0, 0, W, H, C_BG);
  acornBody(true, nullptr);
  header(secs[ac.sec].name, "");
  Rect f = favRect();
  fill(f.x, f.y, f.w, f.h, C_BTN, 12);
  frame(f.x, f.y, f.w, f.h, C_TEXT, 12);
  drawStar(f.x + f.w / 2, f.y + f.h / 2 + 2, 24, acornIsFav(acId()), C_BTN);
  fill(0, H - BAR, W, BAR, C_HEAD);
  if (!ac.there) return;
  bool can = ac.start.ok;
  button(acBar(0), !can ? "Can't play" : acLists() ? "INSERT AND LIST" : "PLAY", can && !acLists() ? F2 : F1, can);
  int mapped = 0;
  for (auto &p : rules::controlsOf(ac.rec.as<JsonObjectConst>())) mapped += p.second.size();
  button(acBar(1), mapped ? "Controls: " + std::to_string(mapped) + " set" : std::string("Controls"), F1);
  if (acHasDisk()) button(acBar(2), rules::coreName(ac.machine), F1);
  bool tested = acStr("tested").size();
  button(acBar(3), tested ? "Tested" : "Tested?", F1, tested);
  button(acBar(4), "Reset", F1);
  button(acBar(5), "Break", F1);
}
float acornMax() { return std::max(0.0f, (float)ac.height - (H - HEADER - BAR - 20)); }

void acornSetField(const char *field, const std::string &value) {
  acornChange(secs[ac.sec].dir, ac.id, ac.letter, field, value);
  acornReload();
}

bool acornTitleTap(int x, int y, bool release) {
  dirty = true;
  if (backHit().hit(x, y)) {
    ac.shot.release();
    page = LIST;
    return true;
  }
  if (favRect().hit(x, y)) {
    bool on = !acornIsFav(acId());
    acornSetFav(acId(), on);
    showToast(on ? "Added to favourites" : "Taken out of favourites");
    return true;
  }
  rules::Controls c = rules::controlsOf(ac.rec.as<JsonObjectConst>());
  std::string title = acStr("title");
  if (y >= H - BAR) {
    if (!ac.there) return true;
    if (acBar(0).hit(x, y)) {
      if (ac.start.ok) acornPlay(title, acId(), ac.machine, ac.start, c);
    } else if (acBar(1).hit(x, y)) ctlOpenAcorn();
    else if (acHasDisk() && acBar(2).hit(x, y)) {  // its own machine is no choice: nothing is kept for it
      const char *const ids[3] = {"beeb", "master", "electron"};
      int k = 0;
      for (int i = 0; i < 3; i++)
        if (ac.machine == ids[i]) k = i;
      std::string next = ids[(k + 1) % 3];
      acornSetField("machine", next == std::string(ac.rec["profile"] | "beeb") ? "" : rules::quoted(next));
    } else if (acBar(3).hit(x, y)) {
      if (acStr("tested").size()) {
        acornSetField("tested", "");
        showToast("No longer marked as tested");
      } else if (todayText().empty()) showToast("This screen doesn't have the date yet: it needs WiFi");
      else {
        acornSetField("tested", rules::quoted(todayText()));
        showToast("Marked as tested");
      }
    } else if (acBar(4).hit(x, y)) acornKeys(true);
    else if (acBar(5).hit(x, y)) acornKeys(false);
    return true;
  }
  if (!release || y < HEADER) return false;  // the page's own buttons share the touch with scrolling
  std::vector<AcBtn> btns;
  acornBody(false, &btns);
  for (const AcBtn &b : btns) {
    if (!b.r.hit(x, y)) continue;
    if (b.what == AC_DISKMENU) acornPlay(title, acId(), ac.machine, ac.diskStart, c);
    else if (b.what == AC_FILE) {
      rules::Start s;
      s.ok = true;
      s.lines = {rules::fileLine(ac.disk.as<JsonObjectConst>(), ac.files[b.arg])};
      acornPlay(title, acId(), ac.machine, s, c);
    } else if (b.what == AC_TEXT) ac.allText = !ac.allText;
    else {
      uint32_t o = ac.others[b.arg];
      openAcorn(o >> 16, o & 0xffff);
    }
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
  if (!rules::isAcorn(run)) return showToast("No Acorn is running: Play sends them");
  if (!acornSystem(sys)) return;
  std::vector<std::string> c = {"padmap clear"};
  for (auto &x : rules::controlCommands(sys, acornControls())) c.push_back(x);
  if (!opStart(c, ctlGame, "The controller has them", "Sending the controls...", "Sent", "Could not send them", 8000, run.c_str())) acornBusy();
}

void ctlSetAcorn(const char *input, const std::string &target) {
  rules::Controls c = acornControls();
  std::string player = std::to_string(ctlPort);
  if (!input) c.clear();
  else if (target.size()) c[player][input] = target;
  else c[player].erase(input);
  JsonDocument d;
  JsonObject o = d.to<JsonObject>();
  for (auto &p : c)
    for (auto &i : p.second) o[p.first][i.first] = i.second;
  acornSetField("controls", rules::norm(d.as<JsonVariantConst>()));
  if (playLive() == ctlTitle && playState() == PLAY_IDLE) ctlSendAcorn();
}

// ---------- a C64 game ----------
struct C64Page { C64Entry e; std::string title; Pic shot; bool there = false; } c6;

void c64Load() {
  c6.shot.release();
  c6.there = c64Entry(c6.e.id, c6.e);
  size_t len;
  if (char *p = slurp(entryPath(secs[C64S], c6.e.id, ".565").c_str(), len)) {
    uint16_t w = len >= 4 ? ((uint16_t *)p)[0] : 0, h = len >= 4 ? ((uint16_t *)p)[1] : 0;
    if (w && h && len == 4 + (size_t)w * h * 2) {
      memmove(p, p + 4, len - 4);
      c6.shot.set((uint16_t *)p, w, h);
    } else free(p);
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
Rect c6Btn(int i) { return {560, 260 + i * 92, W - 584, 76}; }
Rect c6Start() { return {560, H - 100, W - 584, 76}; }

void drawC64Title() {
  fill(0, 0, W, H, C_BG);
  if (c6.shot.ok()) image(&c6.shot.dsc, 24 + (ART_C64_W - c6.shot.w) / 2, HEADER + 24);
  else {
    fill(24, HEADER + 24, ART_C64_W, 300, lv_color_make(0x6A, 0x45, 0xC0), 16);
    image(logo(2), 24 + (ART_C64_W - LOGO_W) / 2, HEADER + 24 + (300 - LOGO_H) / 2);
  }
  wrapText(560, HEADER + 24, c6.title, F3, C_TEXT, W - 584);
  if (!c6.there) wrapText(560, 260, "This game has been removed (on another launcher).", FB, C_WARN, W - 584);
  for (int i = 0; i < std::min(4, (int)c6.e.files.size()) && c6.there; i++) {
    std::string k = rules::kindOf(c6.e.files[i]);
    for (char &ch : k) ch = tolower((unsigned char)ch);
    button(c6Btn(i), i ? "Play the " + k : std::string("PLAY"), F2, i == 0);
  }
  int y = HEADER + 24 + ART_C64_H + 24;
  for (const String &f : c6.e.files) {
    textFit(24, y, ascii(f.c_str()), F1, C_DIM, 510);
    y += 30;
  }
  button(c6Start(), machinesNow().running == "c64" ? "Restart the C64" : "Start the C64", F2);
  header("Commodore 64", "");
}

bool c64Tap(int x, int y) {
  dirty = true;
  if (backHit().hit(x, y)) {
    c6.shot.release();
    page = LIST;
    return true;
  }
  auto go = [&](const std::string &title, const std::string &file) {
    if (!noLink() && !c64Start(pico, title, file)) acornBusy();
    return true;
  };
  for (int i = 0; i < std::min(4, (int)c6.e.files.size()) && c6.there; i++)
    if (c6Btn(i).hit(x, y)) return go(c6.title, c6.e.files[i]);
  if (c6Start().hit(x, y)) return go("Commodore 64", "");
  return false;
}

// ---------- what the libsync task brought ----------
void multiTick() {
  uint8_t m = multisyncTakeChanged();
  for (int i = 0; i < 4; i++) {
    if (m & 1 << i) uiReloadSection(ACORN_DIRS[i]);
    else if (i < 3 && m & 0x20 << i) {
      int msg = -1 - (ACORN0 + i);
      xQueueSend(iconQueue, &msg, 0);
      if (page == LIST) dirty = true;
    }
  }
  if (m & 0x10) {
    uiReloadSection("c64");
    if (page == C64T) c64Load();
  }
  for (uint32_t t : multisyncTakeTitles())
    if (page == ACT && (int)(t >> 16) == ac.sec - ACORN0 && (t & 0xffff) == ac.id) {
      acornReload();
      acornShot();
    }
  std::string s = multisyncTakeMessage();
  if (s.size()) showToast(s);
  static int had = 0;  // "not saved yet" comes and goes
  static std::string why;
  int now = acornPending();
  std::string w = acornWhy();
  if (now != had || w != why) {
    had = now;
    why = w;
    if (page == ACORN || page == ACT) dirty = true;
  }
  if (machinesChanged() && (page == MACHINE || page == ACORN || page == C64T || page == LIST)) dirty = true;
  if (dirty && page == ACT) {  // its height, for the scroll limit
    ac.height = acornBody(false, nullptr);
    ac.scroll = std::min(ac.scroll, acornMax());
  }
}
