// Runs the screen's firmware on this PC against a pretended board: every page drawn (<out>/*.ppm), the Acorn list copied,
// titles started, changes saved. Run: python screen/test/run.py. ui.cpp is included, so the test taps its own buttons.
#include "sim.h"
#include "../../src/ui.cpp"
#include <filesystem>
#include <iostream>
#include <sstream>
#include "../../src/ftpget.h"
namespace fs = std::filesystem;
void setup();
void loop();

Board simBoard;
static int checks, bad;
#define CHECK(c, what) do { checks++; if (!(c)) { bad++; std::cout << "FAILED sim.cpp:" << __LINE__ << ": " << what << "\n"; } } while (0)

static std::string slurpFile(const std::string &p) { std::ifstream f(p, std::ios::binary); return {(std::istreambuf_iterator<char>(f)), {}}; }
static void spit(const std::string &p, const std::string &s) { fs::create_directories(fs::path(p).parent_path()); std::ofstream(p, std::ios::binary) << s; }

// ---------------------------------------------------------------- the board
bool Board::up() const {
    if (simNow < backAt) return false;
    Board *b = const_cast<Board *>(this);
    if (!next.empty()) { b->machine = next; b->next = ""; b->again = simNow + 1500; b->heldUntil = 0; }
    if (again && simNow > again) { b->again = 0; b->backAt = simNow + 2500; return false; }
    return true;
}
int Board::position(const std::string &start) const { for (size_t i = 0; i < log.size(); i++) if (!log[i].compare(0, start.size(), start)) return i; return -1; }
static bool acorn(const std::string &m) { return m == "beeb" || m == "master" || m == "electron" || m == "atom"; }
void Board::cardUsed(bool write, const std::string &why) {
    up();
    if (machine == "atom" && write) { restarts++; heldUntil = simNow + 4000; }
    else if (simNow < heldUntil) heldUntil = simNow + 4000;
}
std::string Board::answer(const std::string &text) {
    std::string out, t = text;
    while (!t.empty() && (t.back() == '\n' || t.back() == '\r')) t.pop_back();
    if (t.size() > 255) problem("a message longer than the Pico's input buffer: " + t.substr(0, 60));
    std::stringstream s(t);
    for (std::string c; std::getline(s, c, '\r');) { log.push_back(c); out += c + "\r\n" + one(c) + "> "; }
    return out;
}
std::string Board::one(const std::string &cmd) {
    std::vector<std::string> w;
    { std::stringstream s(cmd); for (std::string x; s >> x;) w.push_back(x); }
    auto is = [&](const char *p) { return !cmd.compare(0, strlen(p), p); };
    const std::string ok = "OK\r\n";
    if (cmd == "machine") {
        if (machine.empty()) return "ERROR: no acorn-tango core is running\r\n";
        return "running: " + machine + "\r\nsaved: " + machine + "\r\n" +
               (!acorn(machine) ? "" : machine == "atom" ? "card shared while it runs (reading only)\r\n" : "card shared while it runs\r\n") + ok;
    }
    if (is("machine ")) { next = w[1]; backAt = simNow + 8000; return "OK: switching\r\n"; }
    if (cmd == "name") return "name: Multicore-1\r\nhost: multicore-1\r\n";
    if (cmd == "wifi status") return "connected: home 192.168.1.2 -50 dBm\r\n";
    if (cmd == "wifi list") return "home (connected)\r\nOK 1\r\n";
    if (is("padmap show")) return "padmap: " + w[2] + "\r\n2.cross=1e\r\nOK\r\n";
    if (cmd == "padmap help") return "usage: padmap ...\r\ninputs: up down lup ldown\r\n";
    if (cmd == "update") return "installed 28\r\nrelease 29\r\ntext a better one\r\nOK\r\n";
    if (is("update start")) return "OK: installing release " + w[2] + "\r\n";
    if (is("key ")) { if (simNow < heldUntil) problem("typed while the Atom is held in reset"); if (!acorn(machine) && machine != "c64") problem(cmd + " while the " + machine + " runs"); return ok; }
    if (cmd == "set") { if (!acorn(machine) && machine != "amiga") problem("set"); return std::string(machine == "beeb" || machine == "master" ? "C=1 M=0" : "T=0 K=0 D=1 P=1") + "\r\nOK\r\n"; }
    if (is("set ") || cmd == "reset" || is("padmap clear") || is("padmap set")) return ok;
    if (is("mount ") || is("eject ")) { if (acorn(machine)) problem(cmd + " while the " + machine + " runs"); return ok; }
    if (is("reset ") || is("whd ") || is("padmap load") || is("save")) { if (machine != "amiga") problem(cmd + " while the " + machine + " runs"); return ok; }
    if (cmd == "drives" || is("ls ") || is("whddone")) return machine == "amiga" || cmd == "ls C64" ? "OK 0\r\n" : "ERROR: wrong machine\r\n";
    if (cmd == "bt list") return "pad b0 bt aa:bb:cc:dd:ee:ff 80 1 connected Wireless Controller\r\nOK\r\n";
    if (cmd == "fav" || cmd == "fav acorn") {
        cardUsed(false, cmd);
        std::string o;
        for (auto &f : favs) if (f.second && (cmd == "fav acorn") == (f.first.compare(0, 6, "acorn ") == 0)) o += "fav " + (cmd == "fav" ? f.first : f.first.substr(6)) + "\r\n";
        return o + "OK 1\r\n";
    }
    if (is("fav acorn ")) { cardUsed(true, cmd); favs["acorn " + w[3]] = w[2] == "add"; return ok; }
    if (is("lib acorn ")) {
        const std::string dir = card + "/Launcher/acorn/";
        if (w[2] == "read") {
            cardUsed(false, cmd);
            if (!fs::exists(dir + w[3])) return "ERROR: no such file\r\n";
            std::string all = slurpFile(dir + w[3]), part = all.substr(std::min(all.size(), (size_t)atoi(w[4].c_str())), 3072);
            static unsigned char b[5000];
            size_t n;
            mbedtls_base64_encode(b, sizeof b, &n, (const unsigned char *)part.data(), part.size());
            char h[64];
            snprintf(h, sizeof h, "DATA %s %u %08x ", w[4].c_str(), (unsigned)part.size(), esp_rom_crc32_le(0, (const uint8_t *)part.data(), part.size()));
            return (part.size() ? h + std::string(b, b + n) + "\r\n" : "") + "OK " + std::to_string(all.size()) + "\r\n";
        }
        if (w[2] == "write") {
            unsigned char b[256];
            size_t n;
            mbedtls_base64_decode(b, sizeof b, &n, (const unsigned char *)w[5].data(), w[5].size());
            static std::map<std::string, std::string> &in = *new std::map<std::string, std::string>;
            in[w[3]] = in[w[3]].substr(0, atoi(w[4].c_str())) + std::string(b, b + n);
            spit(card + "/incoming/" + w[3], in[w[3]]);
            return "OK " + std::to_string(n) + "\r\n";
        }
        std::string sec = w[3].substr(0, w[3].find('/')), entry = w[3].substr(sec.size() + 1), key = sec + "/" + w[4], out;
        std::stringstream f(slurpFile(dir + key + ".txt"));
        bool found = false;
        for (std::string l; std::getline(f, l);) {
            if (l.compare(0, entry.size() + 1, entry + "\t")) { out += l + "\n"; continue; }
            found = true;
            if (w[2] == "get") return l + "\r\nOK\r\n";
            std::string rev = l.substr(entry.size() + 1);
            rev = rev.substr(0, rev.find('\t'));
            if (rev != w[5]) return "ERROR: CHANGED\r\n";
            std::string body = slurpFile(card + "/incoming/" + w[6]);
            JsonDocument d;
            if (deserializeJson(d, body)) { problem("a record that isn't JSON was sent"); return "ERROR: bad record\r\n"; }
            Versions v;
            parseVersions(slurpFile(dir + "version.txt").c_str(), v);
            v.top++;
            v.keys[key.c_str()] = v.top;
            std::string vt = std::to_string(v.top) + "\n";
            for (auto &k : v.keys) vt += std::string(k.first.c_str()) + " " + std::to_string(k.second) + "\n";
            spit(dir + "version.txt", vt);
            spit(dir + "changes.log", slurpFile(dir + "changes.log") + std::to_string(v.top) + " put " + key + " " + entry + "\n");
            out += entry + "\t" + std::to_string(v.top) + "\t" + body + "\n";
        }
        if (!found) return "ERROR: not found\r\n";
        cardUsed(true, cmd);
        spit(dir + key + ".txt", out);
        return "OK 2\r\n";
    }
    if (is("lib")) if (cmd == "lib version") return "OK 7\r\n"; return "ERROR: no title list\r\n";
    problem("the pretended board doesn't know: " + cmd);
    return "ERROR: unknown command (try 'help')\r\n";
}

// ---------------------------------------------------------------- the finger and the eye
static std::string outDir;
static void turn(int n = 3) { for (int i = 0; i < n; i++) { simNow += 20; loop(); simTask("favs", 0); simTask("icons", 0); } }
static void work(int rounds = 3) { simTask("libsync", rounds); turn(); }
static void tap(const Rect &r) { simTouch(r.x + r.w / 2, r.y + r.h / 2, r.y + r.h / 2); simNow += 100; turn(); }
static void drag(int dy) { simTouch(200, 200, 200 + dy); turn(8); flingV = 0; simNow += 100; turn(); }
static void settle() { simNow += 9000; turn(4); }       // the overlay and the toast go away
static void shot(const char *name) {
    toast = ""; dirty = true;
    uiTick();
    std::ofstream f(outDir + "/" + name + ".ppm", std::ios::binary);
    f << "P6 480 320 255\n";
    for (uint16_t p : boardCanvas()->px) f << (char)(p >> 8 & 0xf8) << (char)(p >> 3 & 0xfc) << (char)(p << 3 & 0xf8);
}
static void open(int sec, const char *title) {
    cur = sec; findClear(); favOnly = testedOnly = false; rebuildVis(); page = LIST;
    for (size_t i = 0; i < vis.size(); i++) if (!strcmp(secs[sec].entries[visIdx(i)].title, title)) { scroll = i * ROW; dirty = true; turn(); tap({60, HEADER + 2, 200, ROW - 6}); return; }
    CHECK(false, "no title " << title);
}
// tasks run here inside a tap, so a start's "done" may be gone from the screen already
static bool started() { return playState() == PLAY_DONE || (playState() == PLAY_IDLE && playStatus().startsWith("Started")); }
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

int main(int argc, char **argv) {
    std::string root = argv[1], tmp = argv[2];
    outDir = argv[3];
    fs::create_directories(outDir);
    simVerbose = getenv("SIM_VERBOSE");
    const std::string real = root + "/launcher/data/acorn/card/Launcher/acorn";
    if (!fs::exists(real + "/version.txt")) { std::cout << "no Acorn list on this PC: not run\n"; return 0; }
    simBoard.card = tmp + "/board";
    simCard = tmp + "/screen";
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
    shot("01-machines");
    CHECK(page == MACHINE && machinesNow().running == "beeb" && machinesUpdate().offered == 29, "first page");
    tap(machTile(1));
    CHECK(page == ACORN, "Acorn's tile");
    shot("02-acorn-empty");
    work(1);
    for (int i = 0; i < 4; i++) std::cout << secs[ACORN0 + i].name << ": " << secs[ACORN0 + i].entries.size() << "\n";
    CHECK(secs[4].entries.size() == 1217 && secs[5].entries.size() == 603 && secs[6].entries.size() == 1105 && secs[7].entries.size() == 172, "titles copied");
    work(3);
    shot("03-acorn");
    CHECK(simBoard.restarts == 0, "copying must not restart anything");
    tap(acTile(0));
    turn(6);
    shot("04-beeb-list");
    CHECK(page == LIST && vis.size() == 1217, "Beeb list");
    tap(azRect()); shot("05-letters"); tap(letterRect(26));
    CHECK(secs[4].entries[visIdx((int)(scroll / ROW))].title[0] == 'Z', "jump to Z");

    // a title: its page, Play on the machine that runs already
    open(4, "Zalaga");
    CHECK(page == ACT && ac.there && ac.start.ok, "Zalaga's page");
    shot("06-zalaga");
    drag(-150); shot("07-zalaga-down"); CHECK(ac.scroll > 0 || ac.height < H - HEADER - BAR, "the page scrolls");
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
    shot("08-started");
    settle();
    // favourite, tested, controls: shown at once, saved by the task, nothing restarted
    String id = acId();
    tap(favRect());
    CHECK(acornIsFav(id), "favourite shown");
    tap(acBar(3)); settle(); tap(acBar(3));             // tested before: taken away, then today
    CHECK(acornPending() >= 1, "tested waits");
    simBoard.log.clear();
    tap(acBar(1));
    CHECK(page == CONTROLS, "Controls");
    shot("09-controls");
    tap(ctlPin(8, NPAD));                               // Cross
    CHECK(page == CPICK, "picker");
    tap(cpTabRect(1)); shot("10-keys"); tap(cpTabRect(2)); shot("11-special"); tap(cpTabRect(3)); shot("12-fkeys");
    tap(cpTabRect(1)); tap(cpCell(0, 0, 10, 4));        // the key 1
    CHECK(page == CONTROLS && ac.rec["controls"]["1"]["cross"] == "1e", "mapped");
    CHECK(simBoard.said("padmap set 2 cross 1e"), "a running title's change goes to the controller");
    shot("13-mapped");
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
    tap(testedRect()); shot("14-tested"); CHECK(!vis.empty() && vis.size() < 100, "tested filter");
    tap(testedRect()); tap(favRect()); shot("15-favourites"); CHECK(vis.size() == 1, "favourites filter " << vis.size());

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
    work(3); turn(4); shot("16a-with-picture");
    page = LIST; cur = 4; rebuildVis(); dirty = true; turn(6); shot("16b-icons");
    page = LIST; cur = 7; rebuildVis(); scroll = 0; shot("16c-demos"); cur = 5; rebuildVis(); shot("16d-electron");

    // the disk's page parts, another machine
    std::string longest; size_t most = 0;
    for (auto &e : secs[4].entries) if (strlen(e.title) > most) { most = strlen(e.title); longest = e.title; }
    open(4, longest.c_str()); shot("16-longest-title");
    for (int s = 4; s < 8; s++) {                       // every page once: nothing runs off the screen
        for (int i = 0; i < (int)secs[s].entries.size(); i++) {
            openAcorn(s, i);
            for (ac.scroll = 0;; ac.scroll += 260) { drawAcornTitle(); if (ac.scroll + 260 > ac.height) break; }
            if (!ac.there || !ac.start.ok) { CHECK(false, "page of " << secs[s].entries[i].title); }
        }
    }
    openAcorn(7, 0); shot("17-disk");
    simBoard.log.clear();
    if (ac.btns.size()) { Rect r = ac.btns.back().r; tap(r); CHECK(simBoard.position("key ") >= 0 && started(), "a program of the disk starts"); settle(); }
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
    shot("18-atom-waits");
    tap(backHit()); tap(backHit()); shot("19-acorn-atom");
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
    tap(findAcornBtn()); kbText = "elite"; shot("20-search"); findSubmit(); turn();
    CHECK(vis.size() >= 2, "Elite found"); for (size_t i = 0; i < vis.size(); i++) CHECK(visSec(i) >= 4 && visSec(i) < 8, "only Acorn titles");
    shot("21-found"); tap(backHit()); CHECK(page == ACORN, "back to the Acorn");

    // the C64
    tap(backHit()); CHECK(page == MACHINE, "first page"); tap(machTile(2));
    CHECK(page == LIST && cur == C64S, "C64's list");
    shot("22-c64-empty"); work(2);
    CHECK(vis.size() == 2, "C64 games " << vis.size());
    turn(6); shot("23-c64-list");
    open(C64S, "Ouch! Run"); CHECK(page == C64T && c6.shot && c6.e.files.size() == 2, "its page and picture"); shot("24-c64-game");
    simBoard.log.clear(); tap(c6Btn(0));
    CHECK(simBoard.machine == "c64" && simBoard.said("mount 1 C64/Ouch! Run.crt"), "cartridge"); settle();
    simBoard.log.clear(); tap(c6Btn(1));
    CHECK(simBoard.position("mount 0 C64/Ouch! Run.d64") < simBoard.position("eject 1") && simBoard.position("eject 1") < simBoard.position("key "), "disk"); settle();
    simBoard.log.clear(); tap(c6Start()); CHECK(simBoard.said("eject 1"), "Restart"); settle();

    // the Amiga while the C64 runs: its commands are held back, Play changes the machine
    tap(backHit()); tap(backHit()); tap(machTile(0));
    CHECK(page == LANDING, "Amiga"); shot("25-amiga");
    tap(tileRect(1)); CHECK(vis.size() == 1 && page == LIST, "Games"); shot("26-games");
    tap({60, HEADER + 2, 200, 40}); CHECK(page == DETAIL, "Alien Breed"); shot("27-amiga-title");
    simBoard.log.clear();
    tap(controlsDetailBtn()); turn(); shot("28-amiga-controls"); CHECK(!ctlAcorn, "the Amiga's controls"); tap(backHit());
    tap(playRect());
    CHECK(simBoard.machine == "amiga" && simBoard.said("mount 0 Games/A/ab1.adf") && started(), "Amiga Play: " << playStatus().c_str());
    settle();
    tap(backHit()); tap(backHit()); tap(backHit()); CHECK(page == MACHINE, "home again");
    tap(padsBtn()); turn(); shot("29-pads"); tap(backHit()); tap(systemBtn()); shot("30-system"); tap(backHit());
    simBoard.log.clear();
    tap(updBtn()); CHECK(!simBoard.said("update start 29"), "one tap isn't enough"); tap(updBtn()); CHECK(simBoard.said("update start 29"), "update"); shot("31-update"); settle();

    // a demo's WHDLoad version (Jesus on E's): copied from the board's Amiga list, started from demos.hdf, updated
    spit(simBoard.card + "/Launcher/library/version.txt", "7\nsystem 1\ndemos/J 7\n");
    spit(simBoard.card + "/Launcher/library/system.json", "{\"whd\":{\"profile\":\"A500\",\"options\":{\"I\":1,\"Q\":2,\"N\":1},\"hdd\":[\"HDD/system.hdf\",\"HDD/games.hdf\"],\"adf\":\"Launcher/whdlaunch.adf\"},\"machines\":{\"A500\":{\"T\":0,\"K\":1}}}");
    spit(simBoard.card + "/Launcher/library/demos/J.txt", slurpFile(root + "/screen/test/demo_whd.txt"));
    simNow += 20000; work(3); turn(6);
    CHECK(secs[2].entries.size() == 1, "the demo is on the screen's list: " << secs[2].entries.size());
    tap(machTile(0));
    if (secs[2].entries.size()) {
        open(2, "Jesus on E's");
        CHECK(page == DETAIL && det.whdCmds.size() == 1, "its page has Play WHDLoad"); shot("32-demo-whdload");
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

    // without WiFi: the list over Bluetooth
    simFtp = false;
    fs::remove_all(simCard + "/launcher/acorn");
    simNow += 20000; turn(); work(1);
    CHECK(slurpFile(simCard + "/launcher/acorn/beeb/S.txt") == slurpFile(simBoard.card + "/Launcher/acorn/beeb/S.txt"), "the same list over Bluetooth");

    CHECK(simProblems.empty(), simProblems.size() << " problems");
    std::cout << checks << " checks, " << bad << " failed\n";
    return bad != 0;
}
