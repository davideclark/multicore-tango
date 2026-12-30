// Runs the 10" screen's pages, link and lists on this PC against the small screen's pretended board (screen/test/sim): every
// page drawn by the real LVGL (build/sim/*.png). Run: python screen10/test/run.py. ui.cpp is included, so the test taps its
// own buttons. The checks follow screen/test/sim/sim.cpp.
#include <Arduino.h>
#include "lvgl.h"
void simText(int x, int y, int w, const std::string &s, const lv_font_t *f);
#include "../../main/ui.cpp"
#undef rename
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include "../../../screen/test/sim/sim.h"
#include <mbedtls/base64.h>
extern int simRestarts;
extern net_setup_t simSaved;
#include <esp_rom_crc.h>
namespace fs = std::filesystem;

Board simBoard;
static int checks, bad;
#define CHECK(c, what) do { checks++; if (!(c)) { bad++; std::cout << "FAILED sim.cpp:" << __LINE__ << ": " << what << "\n"; } } while (0)
#include "../../../screen/test/sim/board.inl"

// ---------------------------------------------------------------- the finger and the eye
void simText(int x, int y, int w, const std::string &s, const lv_font_t *f) {
  if (y > H || y + lineH(f) < 0) return;
  if (x + w > W + 1 || x < 0) problem("text runs off the screen: " + s);
  for (size_t i = 0; i < s.size(); i++) {
    unsigned char c = s[i];
    lv_font_glyph_dsc_t g;
    if (c == '\n') continue;
    if (c < 0x80 && (!lv_font_get_glyph_dsc(f, &g, c, 0) || g.is_placeholder)) problem("a character the font doesn't have: " + s);
    if (c >= 0x80 && c != 0xEF && (c & 0xC0) == 0xC0) problem("not plain text: " + s);
  }
}
static uint16_t fb[W * H];
struct Touch { uint32_t ms; int x, y; bool down; };
static std::deque<Touch> touches;
static void setupScreen() {
  lv_init();
  lv_tick_set_cb([]() -> uint32_t { return simNow; });
  lv_display_t *d = lv_display_create(W, H);
  static uint16_t band[W * 100];
  lv_display_set_buffers(d, band, nullptr, sizeof band, LV_DISPLAY_RENDER_MODE_PARTIAL);  // in bands, as on the screen
  lv_display_set_flush_cb(d, [](lv_display_t *disp, const lv_area_t *a, uint8_t *px) {
    int w = a->x2 - a->x1 + 1;
    for (int y = a->y1; y <= a->y2; y++) memcpy(fb + y * W + a->x1, px + (y - a->y1) * w * 2, w * 2);
    lv_display_flush_ready(disp);
  });
  lv_indev_t *in = lv_indev_create();
  lv_indev_set_type(in, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(in, [](lv_indev_t *, lv_indev_data_t *t) {
    static Touch last{0, 0, 0, false};
    if (!touches.empty()) { last = touches.front(); touches.pop_front(); }
    t->point.x = last.x; t->point.y = last.y;
    t->state = last.down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
  });
}
static void frames_(int n) { for (int i = 0; i < n; i++) { simNow += 35; lv_timer_handler(); } }
static void turn(int n = 3) { for (int i = 0; i < n; i++) { frames_(2); simTask("favs", 0); simTask("icons", 0); simTask("akeys", 0); } }
static void work(int rounds = 3) { simTask("libsync", rounds); turn(); }
static void touch(int x, int y0, int y1) {
  for (int i = 0; i < 9; i++) touches.push_back({0, x, i < 2 ? y0 : y0 + (y1 - y0) * (i - 1) / 7, true});
  touches.push_back({0, x, y1, false});
  frames_(12);
}
static void tap(const Rect &r) { touch(r.x + r.w / 2, r.y + r.h / 2, r.y + r.h / 2); turn(); }
static void drag(int dy) { touch(400, 500, 500 + dy); flingV = 0; turn(); }
static void settle() { simNow += 9000; turn(4); simNow += 3000; turn(4); }  // the overlay and the toast go away
static void look() { toast.clear(); dirty = true; frames_(3); }
static void snap(const char *name) {
  look();
  std::ofstream f(std::string(name) + ".ppm", std::ios::binary);
  f << "P6 1280 800 255\n";
  std::string o;
  for (uint16_t p : fb) { o += (char)(p >> 8 & 0xf8); o += (char)(p >> 3 & 0xfc); o += (char)(p << 3 & 0xf8); }
  f << o;
}
static Rect row(int k = 0) { return {200, HEADER + k * ROW + 4, 400, ROW - 8}; }
static void open(int sec, const char *title) {
  cur = sec; findClear(); favOnly = testedOnly = false; rebuildVis(); page = LIST;
  for (size_t i = 0; i < vis.size(); i++)
    if (!strcmp(secs[sec].entries[visIdx(i)].title, title)) {
      float want = i * ROW;
      scroll = std::min(want, maxScroll()); dirty = true; turn();
      Rect r = row(); r.y += (int)(want - scroll);
      tap(r); return;
    }
  CHECK(false, "no title " << title);
}
// tasks run here inside a tap, so a start's "done" may be gone from the screen already
static bool started() { return playState() == PLAY_DONE || (playState() == PLAY_IDLE && startsWith(playStatus(), "Started")); }
static std::string typed() {                            // what the keys sent spell, by the Beeb's table
    std::string s;
    rules::System sys;
    acornSystem(sys);
    bool shift = false;
    for (auto &c : simBoard.log) {
        if (c.compare(0, 4, "key ")) continue;
        if (c == "key e1 down") shift = true;
        else if (c == "key e1 up" || c == "key release") shift = false;
        else if (c == "key 28 tap") s += "|";
        else for (auto &k : sys.machines["beeb"].keys)
            if (c == "key " + rules::hex2(k.second.first) + " tap" && (k.second.second == rules::SHIFT) == shift) { s += k.first; break; }
    }
    return s;
}

static Section sections[] = {{"Workbench", "workbench"}, {"Games", "games"}, {"Demos", "demos"}, {"Utilities", "utils"}, {"Beeb games", "beeb"},
                             {"Electron games", "electron"}, {"Atom", "atom"}, {"Demos, magazines and more", "disks"}, {"Commodore 64", "c64"}};
static void setup() {  // main.cpp's
  setupScreen();
  pico_init();
  for (Section &x : sections) loadSection(x);
  sharedBegin();
  uiStart(sections, 9);
  libsyncBegin();
  uiStatus("Multicore-1      Screen WiFi: home      Pico WiFi: home      Screen to Pico: Bluetooth");
  libsyncRequest();
}

int main(int argc, char **argv) {
    std::string root = argv[1], tmp = argv[2];
    fs::current_path(tmp);              // the screen's card is ./card (SD_ROOT), the pictures go beside it
    _set_fmode(0x8000);                 // files as they are
    simVerbose = getenv("SIM_VERBOSE");
    const std::string real = root + "/launcher/data/acorn/card/Launcher/acorn";
    if (!fs::exists(real + "/version.txt")) { std::cout << "no Acorn list on this PC: not run\n"; return 0; }
    simBoard.card = tmp + "/board";
    const std::string simCard = tmp + "/card";
    for (const char *s : {"beeb", "electron", "atom", "disks"}) fs::copy(real + "/" + s, simBoard.card + "/Launcher/acorn/" + s, (fs::create_directories(simBoard.card + "/Launcher/acorn"), fs::copy_options::recursive));
    for (const char *s : {"version.txt", "system.json", "changes.log"}) fs::copy(real + "/" + s, simBoard.card + "/Launcher/acorn/" + s);
    fs::copy(real + "/media/beeb/00", simBoard.card + "/Launcher/acorn/media/beeb/00", (fs::create_directories(simBoard.card + "/Launcher/acorn/media/beeb"), fs::copy_options::recursive));
    for (const char *n : {"Ouch! Run.d64", "Ouch! Run.crt", "Honey Bee.prg", "adding.tmp"}) spit(simBoard.card + "/C64/" + n, "x");
    spit(simBoard.card + "/Launcher/c64/pictures/ouch! run.12345678.webp", slurpFile(real + "/media/beeb/00/1/shot.webp"));
    spit(simCard + "/launcher/games.idx", "17\tAlien Breed\t\t2\tA\tTeam 17\n");
    spit(simCard + "/launcher/games/00/0017.json", "{\"title\":\"Alien Breed\",\"key\":\"A/Alien Breed\",\"folder\":\"A\",\"disks\":[{\"l\":\"1\",\"p\":\"Games/A/ab1.adf\"},{\"l\":\"2\",\"p\":\"Games/A/ab2.adf\"}]}");
    spit(simCard + "/launcher/lib/system.json", "{\"profiles\":[\"A500\"],\"machines\":{\"A500\":{\"T\":0,\"K\":1}}}");

    // a new card: everything but the Amiga's one game is still to be copied
    setup();
    turn(5);
    snap("01-machines");
    CHECK(page == MACHINE && machinesNow().running == "beeb" && machinesUpdate().offered == 29, "first page");
    tap(machTile(1));
    CHECK(page == ACORN, "Acorn's tile");
    snap("02-acorn-empty");
    work(1);
    for (int i = 0; i < 4; i++) std::cout << secs[ACORN0 + i].name << ": " << secs[ACORN0 + i].entries.size() << "\n";
    CHECK(secs[4].entries.size() == 1217 && secs[5].entries.size() == 603 && secs[6].entries.size() == 1105 && secs[7].entries.size() == 172, "titles copied");
    work(3);
    snap("03-acorn");
    CHECK(simBoard.restarts == 0, "copying must not restart anything");
    tap(acTile(0));
    turn(6);
    snap("04-beeb-list");
    CHECK(page == LIST && vis.size() == 1217, "Beeb list");
    tap(azRect()); snap("05-letters"); tap(letterRect(26));
    CHECK(secs[4].entries[visIdx((int)(scroll / ROW))].title[0] == 'Z', "jump to Z");

    // a title: its page, Play on the machine that runs already
    open(4, "Zalaga");
    CHECK(page == ACT && ac.there && ac.start.ok, "Zalaga's page");
    snap("06-zalaga");
    drag(-350); snap("07-zalaga-down"); CHECK(ac.scroll > 0 || ac.height < H - HEADER - BAR, "the page scrolls");
    simBoard.log.clear();
    tap(acBar(0));
    CHECK(started(), "Play: " << playStatus().c_str());
    {
        std::string want;
        for (auto &l : ac.start.lines) want += l + "|";
        CHECK(typed() == want, "typed " << typed() << " for " << want);
        CHECK(simBoard.position("set C 0") > simBoard.position("padmap clear") && simBoard.position("reset") > simBoard.position("set C 0"), "order of a play");
        CHECK(playLive() == acId(), "live");
    }
    snap("08-started");
    settle();
    // favourite, tested, controls: shown at once, saved by the task, nothing restarted
    std::string id = acId();
    tap(favRect());
    CHECK(acornIsFav(id), "favourite shown");
    tap(acBar(3)); settle(); tap(acBar(3));             // tested before: taken away, then today
    CHECK(acornPending() >= 1, "tested waits");
    simBoard.log.clear();
    tap(acBar(1));
    CHECK(page == CONTROLS, "Controls");
    snap("09-controls");
    tap(ctlPin(8, NPAD));                               // Cross
    CHECK(page == CPICK, "picker");
    snap("10-keys");
    for (auto &k : cpickKeys()) if (k.label == "1") { tap(k.r); break; }
    CHECK(page == CONTROLS && ac.rec["controls"]["1"]["cross"] == "1e", "mapped");
    CHECK(simBoard.said("padmap set 2 cross 1e"), "a running title's change goes to the controller");
    snap("13-mapped");
    settle();
    simNow += 5000;
    work(4);
    CHECK(acornPending() == 0, "saved: " << acornWhy().c_str());
    CHECK(simBoard.favs[std::string("acorn ") + id.c_str()], "favourite on the card");
    {
        std::string z = slurpFile(simBoard.card + "/Launcher/acorn/beeb/Z.txt");
        CHECK(z.find("\"cross\":\"1e\"") != std::string::npos && z.find("\"tested\":\"" + std::string(todayText().c_str())) != std::string::npos, "record on the card");
        CHECK(slurpFile(simCard + "/launcher/acorn/beeb/Z.txt") == z, "and copied back");
    }
    tap(backHit()); tap(backHit());
    CHECK(page == LIST, "back to the list");
    tap(testedRect()); snap("14-tested"); CHECK(!vis.empty() && vis.size() < 100, "tested filter");
    tap(testedRect()); tap(favRect()); snap("15-favourites"); CHECK(vis.size() == 1, "favourites filter " << vis.size());

    // another launcher changes the same field: theirs stays, this one is told
    open(4, "Zalaga");
    tap(acBar(3));                                      // no longer tested, here
    simBoard.log.clear();
    {
        std::string p = simBoard.card + "/Launcher/acorn/beeb/Z.txt", z = slurpFile(p), t = todayText().c_str();
        for (size_t a; (a = z.find(t)) != std::string::npos;) z.replace(a, t.size(), "2020-01-01");
        spit(p, z);
        simNow += 6000;
        simTask("libsync", 3);
        CHECK(acornPending() == 0 && slurpFile(p).find("2020-01-01") != std::string::npos, "the other launcher's change stays");
    }
    turn(); settle();

    openAcorn(4, 0);                                    // the pictures come on demand
    { int i = 0; while (secs[4].entries[i].id != 1) i++; openAcorn(4, i); }
    work(3); turn(4); snap("16a-with-picture");
    page = LIST; cur = 4; rebuildVis(); dirty = true; turn(6); snap("16b-icons");
    page = LIST; cur = 7; rebuildVis(); scroll = 0; snap("16c-demos"); cur = 5; rebuildVis(); snap("16d-electron");

    // the disk's page parts, another machine
    std::string longest; size_t most = 0;
    for (auto &e : secs[4].entries) if (strlen(e.title) > most) { most = strlen(e.title); longest = e.title; }
    open(4, longest.c_str()); snap("16-longest-title");
    for (int s = 4; s < 8; s++) {                       // every page once: nothing runs off the screen
        for (int i = 0; i < (int)secs[s].entries.size(); i++) {
            openAcorn(s, i);
            if (i % 25 == 0) { look(); for (; ac.scroll < acornMax(); ) { ac.scroll = std::min(ac.scroll + 560, acornMax()); look(); } }
            if (!ac.there || !ac.start.ok) { CHECK(false, "page of " << secs[s].entries[i].title); }
        }
    }
    openAcorn(7, 0); snap("17-disk");
    simBoard.log.clear();
    std::vector<AcBtn> btns; acornBody(false, &btns);
    if (btns.size()) { ac.scroll = std::min(acornMax(), (float)std::max(0, btns.back().r.y - 300)); btns.clear(); acornBody(false, &btns); Rect r = btns.back().r; tap(r); CHECK(simBoard.position("key ") >= 0 && started(), "a program of the disk starts"); settle(); }
    open(5, secs[5].entries[0].title);
    simBoard.log.clear();
    tap(acBar(0));
    CHECK(started() && simBoard.machine == "electron" && simBoard.position("machine electron") < simBoard.position("key "), "Play changes to the Electron");
    CHECK(simBoard.position("reset") < 0, "a core just loaded needs no full reset");
    settle();

    // the Atom: a change waits (saving would restart it) and goes with the next Play
    open(6, secs[6].entries[5].title);
    tap(acBar(0));
    CHECK(simBoard.machine == "atom" && started(), "Atom");
    settle();
    simBoard.restarts = 0;
    tap(favRect());
    simNow += 6000;
    work(4);
    CHECK(acornPending() == 1 && acornWhy() == "atom" && simBoard.restarts == 0, "the change waits: " << acornWhy().c_str());
    snap("18-atom-waits");
    tap(backHit()); tap(backHit()); snap("19-acorn-atom");
    CHECK(page == ACORN, "Acorn home");
    tap(acSave());
    CHECK(acornPending() == 0 && simBoard.restarts == 1, "Save now");
    settle();
    tap(backHit());                                     // a star, then Play on the same Atom: it is saved first, and nothing typed too soon
    tap(machTile(1)); open(6, secs[6].entries[9].title);
    tap(favRect()); CHECK(acornPending() == 1, "a star waits");
    simBoard.log.clear();
    tap(acBar(0));
    CHECK(acornPending() == 0 && started() && simBoard.position("fav acorn add") < simBoard.position("key "), "saved, then played");
    settle();
    tap(backHit()); tap(backHit());
    tap(acRow(0)); CHECK(playState() == PLAY_DONE && simBoard.said("key 45 tap"), "Break"); settle();
    simBoard.log.clear();
    tap(acRow(2)); CHECK(simBoard.machine == "beeb" && typed().find("10 CLS:PRINT TAB(0,4)\"FIRE") == 0, "Test joystick: " << typed()); settle();

    // search over the Acorns only
    tap(headerBtn()); kbText = "elite"; snap("20-search"); findSubmit(); turn();
    CHECK(vis.size() >= 2, "Elite found"); for (size_t i = 0; i < vis.size(); i++) CHECK(visSec(i) >= 4 && visSec(i) < 8, "only Acorn titles");
    snap("21-found"); tap(backHit()); CHECK(page == ACORN, "back to the Acorn");

    // the C64
    tap(backHit()); CHECK(page == MACHINE, "first page"); tap(machTile(2));
    CHECK(page == LIST && cur == C64S, "C64's list");
    snap("22-c64-empty"); work(2);
    CHECK(vis.size() == 2, "C64 games " << vis.size());
    turn(6); snap("23-c64-list");
    open(C64S, "Ouch! Run"); CHECK(page == C64T && c6.shot.ok() && c6.e.files.size() == 2, "its page and picture"); snap("24-c64-game");
    simBoard.log.clear(); tap(c6Btn(0));
    CHECK(simBoard.machine == "c64" && simBoard.said("mount 1 C64/Ouch! Run.crt"), "cartridge"); settle();
    simBoard.log.clear(); tap(c6Btn(1));
    CHECK(simBoard.position("mount 0 C64/Ouch! Run.d64") < simBoard.position("eject 1") && simBoard.position("eject 1") < simBoard.position("key "), "disk"); settle();
    simBoard.log.clear(); tap(c6Start()); CHECK(simBoard.said("eject 1"), "Restart"); settle();

    // the Amiga while the C64 runs: its commands are held back, Play changes the machine
    tap(backHit()); tap(backHit()); tap(machTile(0));
    CHECK(page == LANDING, "Amiga"); snap("25-amiga");
    tap(tileRect(1)); CHECK(vis.size() == 1 && page == LIST, "Games"); snap("26-games");
    tap(row()); CHECK(page == DETAIL, "Alien Breed"); snap("27-amiga-title");
    simBoard.log.clear();
    tap(controlsDetailBtn()); turn(); snap("28-amiga-controls"); CHECK(!ctlAcorn, "the Amiga's controls"); tap(backHit());
    tap(playRect());
    CHECK(simBoard.machine == "amiga" && simBoard.said("mount 0 Games/A/ab1.adf") && started(), "Amiga Play: " << playStatus().c_str());
    settle();
    // its machine on the exact-68000 core: Play goes there; with Kickstart 3.1 it doesn't
    for (int k = 0; k < 2; k++) {
        std::string js = std::string("{\"kickstarts\":{\"0\":\"1.3\",\"1\":\"3.1\"},\"cores\":{\"A500\":\"a500\"},\"machines\":{\"A500\":{\"T\":0,\"K\":") + (k ? "1" : "0") + "}}}";
        playSetMachines(js.c_str(), js.size());
        simBoard.log.clear(); tap(playRect());
        CHECK(started() && simBoard.machine == (k ? "amiga" : "a500") && simBoard.position(k ? "machine amiga" : "machine a500") < simBoard.position("mount 0 Games/A/ab1.adf") &&
              simBoard.position("reset hold") < simBoard.position("mount 0 Games/A/ab1.adf") && simBoard.said("reset release"), "the exact core: " << simBoard.machine << ", " << playStatus().c_str());
        settle();
    }
    tap(backHit()); tap(backHit()); tap(backHit()); CHECK(page == MACHINE, "home again");
    tap(padsBtn()); turn(); snap("29-pads"); tap(backHit()); tap(systemBtn()); snap("30-system"); tap(backHit());
    simBoard.log.clear();
    tap(updBtn()); CHECK(!simBoard.said("update start 29"), "one tap isn't enough"); tap(updBtn()); CHECK(simBoard.said("update start 29"), "update"); snap("31-update"); settle();

    // a demo's WHDLoad version (Jesus on E's): copied from the board's Amiga list, started from demos.hdf, updated
    spit(simBoard.card + "/Launcher/library/version.txt", "7\nsystem 1\ndemos/J 7\n");
    spit(simBoard.card + "/Launcher/library/system.json", "{\"whd\":{\"profile\":\"A500\",\"options\":{\"I\":1,\"Q\":2,\"N\":1},\"hdd\":[\"HDD/system.hdf\",\"HDD/games.hdf\"],\"adf\":\"Launcher/whdlaunch.adf\"},\"machines\":{\"A500\":{\"T\":0,\"K\":1}}}");
    spit(simBoard.card + "/Launcher/library/demos/J.txt", slurpFile(root + "/screen/test/demo_whd.txt"));
    simNow += 20000; work(3); turn(6);
    CHECK(secs[2].entries.size() == 1, "the demo is on the screen's list: " << secs[2].entries.size());
    tap(machTile(0));
    if (secs[2].entries.size()) {
        open(2, "Jesus on E's");
        CHECK(page == DETAIL && det.whdCmds.size() == 1, "its page has Play WHDLoad"); snap("32-demo-whdload");
        simBoard.log.clear();
        startPlayWhd(); turn();
        CHECK(started() && simBoard.said("whd \"DH1:J/JesusOnEs\" \"JesusOnEs.slave\" PRELOAD") && simBoard.said("mount 5 HDD/demos.hdf") && !simBoard.said("mount 5 HDD/games.hdf") &&
              simBoard.said("mount 0 Launcher/whdlaunch.adf") && simBoard.said("set Q 3"), "started from demos.hdf: " << playStatus().c_str());
        settle();
        simBoard.log.clear();
        startWhdUpdate(); turn();
        CHECK(started() && simBoard.said("mount 0 Launcher/whdupdate/demos-1052.adf") && simBoard.said("mount 5 HDD/demos.hdf"), "its slave update starts");
        settle();
    }

    // moving to another system: asked for on the System page, picked, and at the next start the lists are compared
    page = MACHINE; dirty = true; turn();
    tap(systemBtn()); snap("33-system"); tap(sysOtherBtn()); simNow += 1000; turn();
    CHECK(simRestarts && newSystemAsked(), "Other system restarts into the set-up"); frRestartAt = simRestarts = 0;
    firstRun = frMoved = true; page = FIRST; snap("34-other-system");
    tap(frKeepBtn()); simNow += 1000; turn(); CHECK(simRestarts && !newSystemAsked(), "Stay"); frRestartAt = simRestarts = 0;
    newSystemAsk(); simBoard.log.clear(); page = FIRST; turn();
    tap(frOldBtn()); frScanning = true; turn(1); frScanning = false; turn(1); snap("35-pick");    // here the scan takes no time
    CHECK(page == FSCAN && frList.size() == 2, "named Picos: " << frList.size());
    tap({200, wTop() + WROW + 10, 300, WROW - 20}); CHECK(frSel == "2C:CF:67:00:00:01", "picked " << frSel);
    tap(frBarB()); snap("36-join"); CHECK(page == FEXIST && frInfo == FETCH_DONE && frInfoName == "Multicore-1", "the Pico's answer");
    CHECK(simBoard.log.size() == 2 && simBoard.said("name") && simBoard.said("wifi status"), "nothing else was asked");
    tap(frBarA()); frInfo = FETCH_BUSY; turn(1); frInfo = FETCH_DONE; turn(1); simNow += 3000; turn();     // nor does the Pico's answer
    CHECK(!strcmp(simSaved.name, "Multicore-1") && !strcmp(simSaved.ble, "2C:CF:67:00:00:01") && !strcmp(simSaved.pico, "192.168.1.2") && !simSaved.ssid[0], "saved");
    CHECK(simRestarts && !newSystemAsked(), "and restarts"); frRestartAt = 0; firstRun = frMoved = false; page = MACHINE;
    {
        const std::string L = simCard + "/launcher/", S = simCard + "/systems/", OLD = S + "2CCF67000009/", NEW = S + "2CCF67000001/", b = simBoard.card + "/Launcher/";
        const std::string z = slurpFile(b + "acorn/beeb/Z.txt"), j = slurpFile(b + "library/demos/J.txt"), shown = slurpFile(L + "demos/10/1052.json");
        auto say = [](const char *) {};
        auto wifi = [&](const char *ble) { spit(L + "wifi.json", std::string("{\"ble\":\"") + ble + "\"}"); };
        auto files = [](const std::string &d) {              // name -> contents, all below d
            std::map<std::string, std::string> m;
            if (fs::exists(d)) for (auto &e : fs::recursive_directory_iterator(d)) if (e.is_regular_file()) m[fs::relative(e.path(), d).generic_string()] = slurpFile(e.path().string());
            for (const char *n : {"wifi.json", "complete.txt", "moved.txt"}) m.erase(n);
            return m;
        };
        // as at a start: no icon file is open (Windows doesn't rename open files)
        auto closeAll = [&] { for (int s = 0; s < SECS; s++) { int k = -1 - s; xQueueSend(iconQueue, &k, 0); } simTask("icons", 0); CHECK(simOpen == 0, simOpen << " files still open"); };
        closeAll();
        // the old system's copy: made different from the new board's, with choices of its own
        std::string other = z; other.replace(other.find("Zalaga"), 6, "Zalogo");         // the same versions, other contents
        spit(L + "acorn/beeb/Z.txt", other);
        spit(L + "demos/10/1052.json", "{}");
        spit(L + "lib/demos/Q.txt", "77\t3\t{\"title\":\"Only there\",\"key\":\"Q/x\",\"folder\":\"Q\"}\n");
        spit(L + "overrides.json", "{\"J/Jesus on E's\":\"A500\"}");
        spit(L + "acorn-changes.json", "[[\"beeb/1\",\"notes\",\"x\",\"\"]]");
        const auto before = files(L);
        // wifi.json not written before the cut: nothing changes over
        wifi("2C:CF:67:00:00:09");
        CHECK(newSystemPrepare(say) && files(L) == before && !fs::exists(L + "moved.txt") && !fs::exists(S), "cut off before wifi.json: the old system stays");
        // the first time with the new one, the power cut at every renaming in turn
        newSystemMoved("2C:CF:67:00:00:09", "2C:CF:67:00:00:01"); wifi("2C:CF:67:00:00:01");
        int cuts = 0; bool done = false;
        for (int n = 1; !done && cuts < 200000; n += n < 40 ? 1 : n / 8) {      // each start gets a little further
            simCutAt = n;
            try { done = newSystemPrepare(say); CHECK(done, "changing over"); if (!done) break; } catch (SimCut) { cuts++; }
        }
        simCutAt = 0;
        std::cout << "first change: " << cuts << " power cuts\n";
        CHECK(files(OLD) == before, "the old system's files wait unchanged: " << files(OLD).size() << " of " << before.size());
        CHECK(newSystemKept("2C:CF:67:00:00:09") && !newSystemKept("2C:CF:67:00:00:01") && !fs::exists(NEW) && !fs::exists(L + "moved.txt") && !fs::exists(L + "moved-in.txt"), "the old one is kept, nothing is left over");
        CHECK(!fs::exists(L + "acorn-changes.json") && !fs::exists(L + "overrides.json") && !fs::exists(L + "beeb.idx") && fs::exists(L + "games.idx"), "the old system's choices don't come along");
        for (int s = 0; s < SECS; s++) loadSection(secs[s]);
        CHECK(secs[4].entries.empty(), "no Acorn titles before the new board says so");
        simBoard.log.clear(); simNow += 20000; libsyncRequest(); work(6); turn(6);
        CHECK(slurpFile(L + "acorn/beeb/Z.txt") == z, "Acorn titles as the new board has them");
        CHECK(slurpFile(L + "lib/demos/J.txt") == j && slurpFile(L + "demos/10/1052.json") == shown && shown.size() > 10, "Amiga titles too");
        CHECK(!fs::exists(L + "lib/demos/Q.txt") && secs[2].entries.size() == 1, "titles the new board lacks are gone: " << secs[2].entries.size());
        CHECK(simBoard.position("lib acorn put") < 0 && simBoard.position("lib put") < 0 && simBoard.position("fav acorn ") < 0, "nothing was sent to the new board");
        CHECK(secs[4].entries.size() == 1217, "Beeb titles");
        // back to the old one and to the new one again: each as it was left, again with cuts, and nothing copied
        closeAll();
        const auto mine = files(L);
        for (int way = 0; way < 2; way++) {
            const char *ble[] = {"2C:CF:67:00:00:09", "2C:CF:67:00:00:01"};
            newSystemMoved(ble[1 - way], ble[way]); wifi(ble[way]);
            cuts = 0; done = false;
            for (int n = 1; !done && cuts < 500; n = n % 3 + 1) {
                simCutAt = n;
                try { done = newSystemPrepare([](const char *t) { if (strstr(t, "copying")) simProblems.push_back("copied again"); }); if (!done) break; } catch (SimCut) { cuts++; }
            }
            simCutAt = 0;
            auto differs = [](std::map<std::string, std::string> a, const std::map<std::string, std::string> &b) {
                std::string o;
                for (auto &f : b) { if (!a.count(f.first)) o += " -" + f.first; else if (a[f.first] != f.second) o += " *" + f.first; a.erase(f.first); }
                for (auto &f : a) o += " +" + f.first;
                return o.substr(0, 300);
            };
            std::cout << "way " << way << ": " << cuts << " cuts;" << differs(files(L), way ? mine : before) << " |" << differs(files(way ? OLD : NEW), way ? before : mine) << "\n";
            CHECK(done && cuts > 10 && files(L) == (way ? mine : before) && files(way ? OLD : NEW) == (way ? before : mine), "system " << way << " as it was left, " << cuts << " cuts");
        }
        for (int s = 0; s < SECS; s++) loadSection(secs[s]);
        simBoard.log.clear(); simNow += 20000; libsyncRequest(); work(3); turn(3);
        CHECK(secs[4].entries.size() == 1217 && simBoard.position("lib put") < 0, "the new system's titles are there at once");
        // the same system picked again: nothing moves
        newSystemMoved("2C:CF:67:00:00:01", "2c:cf:67:00:00:01"); CHECK(!fs::exists(L + "moved.txt"), "the same system");
    }

    // without WiFi: the list over Bluetooth
    simFtp = false;
    fs::remove_all(simCard + "/launcher/acorn");
    simNow += 20000; turn(); libsyncRequest(); work(1);     // main.cpp asks every 15 s
   
    CHECK(slurpFile(simCard + "/launcher/acorn/beeb/S.txt") == slurpFile(simBoard.card + "/Launcher/acorn/beeb/S.txt"), "the same list over Bluetooth");

    // every section's icons looked at: only the latest three keep their files open
    for (int s = 0; s < SECS; s++) {
        std::string ich = simCard + "/launcher/" + secs[s].dir + ".ich";
        if (!fs::exists(ich)) spit(ich, "");
        fs::resize_file(ich, 13824 * 60);
    }
    for (int s = 0; s < SECS; s++) { int k = -1 - s; xQueueSend(iconQueue, &k, 0); }
    simTask("icons", 0);
    for (int s = 0; s < SECS; s++) for (int id : {41, 42, 9999}) { iconFor(s, id); simTask("icons", 0); }      // 9999: not in it, so the other kind of file is tried too
    CHECK(simOpen >= 3 && simOpen <= 6 && simOpenMost <= 9, "open files: " << simOpen << " now, " << simOpenMost << " at most");
    std::cout << "open files: " << simOpen << " now, " << simOpenMost << " at most\n";
    CHECK(simProblems.empty(), simProblems.size() << " problems");
    std::cout << checks << " checks, " << bad << " failed\n";
    return bad != 0;
}
