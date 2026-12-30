// The screen's rules against the Android app's test cases (made by the web launcher's code), and the real Acorn list
// where this PC has it. Run: python screen/test/run.py
#include "../src/rules.h"
#include <fstream>
#include <iostream>
#include <sstream>
using namespace rules;
static int bad, checks;
#define CHECK(c, what) do { checks++; if (!(c)) { bad++; std::cout << "FAILED line " << __LINE__ << ": " << what << "\n"; } } while (0)
static Str slurp(const Str &p) { std::ifstream f(p, std::ios::binary); std::stringstream s; s << f.rdbuf(); return s.str(); }
static Lines list(JsonVariantConst a) { Lines l; for (JsonVariantConst x : a.as<JsonArrayConst>()) l.push_back(x | ""); return l; }

int main(int argc, char **argv) {
    Str root = argc > 1 ? argv[1] : ".", res = root + "/android/app/src/test/resources/";
    JsonDocument a, c;
    CHECK(!deserializeJson(a, slurp(res + "acorn_cases.json")), "acorn_cases.json");
    CHECK(!deserializeJson(c, slurp(res + "c64_cases.json")), "c64_cases.json");
    System sys = parseSystem(a["system"]);
    CHECK(sys.machines.size() == 4 && sys.fullResetMs == 500 && sys.dinMs == 1200, "system");
    Str err;
    int typed = 0;
    for (JsonObjectConst t : a["typed"].as<JsonArrayConst>()) {
        Lines k;
        CHECK(keyCommands(t["line"] | "", sys.machines[t["machine"] | ""], k, err), err);
        CHECK(k == list(t["keys"]), t["line"].as<const char *>());
        CHECK(grouped(k) == list(t["grouped"]), "grouped " << t["line"].as<const char *>());
        typed++;
    }
    CHECK(typed == 16, "typed cases");
    auto fs = filesOf(a["disk"]);
    CHECK(fs.size() == 5, "files");
    for (auto &f : fs) CHECK(fileLine(a["disk"], f) == (a["lines"][f.name] | ""), f.name);

    Start s; s.ok = true; s.lines = {"A"}; s.shift = true;
    Lines p;
    CHECK(playCommands(sys, sys.machines["beeb"], s, {{"1", {{"cross", "28"}}}}, true, true, p, err), err);
    auto in = [&](const char *x) { return std::find(p.begin(), p.end(), x) != p.end(); };
    CHECK(p[0] == "padmap clear" && p[1] == "set C 0" && in("reset"), "order");
    CHECK(p.back() == "padmap set 2 cross 28" && p[p.size() - 2] == "key release", "end of a play");
    for (const char *m : {"beeb", "master"}) for (auto &l : joystickTest().lines) { Lines k; CHECK(keyCommands(l, sys.machines[m], k, err), err); }
    p.clear(); playCommands(sys, sys.machines["beeb"], s, {}, false, true, p, err);
    CHECK(!in("reset"), "a fresh core needs no full reset");
    p.clear(); s.lines = {"A", "B"}; s.shift = false; playCommands(sys, sys.machines["atom"], s, {}, false, false, p, err);
    CHECK(!in("reset") && !in("key e0 down"), "atom: plain Break");

    CHECK(allOk("key 04 tap\rkey 05 tap", {"OK", "> OK"}), "grouped ok");
    CHECK(!allOk("a\rb", {"OK"}) && !allOk("a\rb", {"OK", "> ERROR: no", "OK"}), "grouped not ok");

    Now amiga = parseMachine({"running: amiga", "saved: amiga"}), beeb = parseMachine({"running: beeb", "card shared while it runs"}),
        old = parseMachine({"running: beeb"}), atom = parseMachine({"running: atom", "card shared while it runs (reading only)"}),
        c64 = parseMachine({"running: c64 "}), only = parseMachine({"ERROR: unknown command (try 'help')"});
    CHECK(writeBlock(amiga) == "" && writeBlock(beeb) == "" && writeBlock(old) == "acorn" && writeBlock(atom) == "atom", "writeBlock");
    CHECK(writeBlock(parseMachine({})) != "" && only.onlyAmiga && c64.running == "c64", "machine");
    CHECK(parseMachine({"ERROR: no acorn-tango core is running", "32089 ms: c64 did not hand over"}).error ==
          "The board got stuck while changing machine. Switch its power off and on.", "stuck");
    CHECK(refuse("mount 0 x.adf", beeb, "amiga") != "" && refuse("mount 0 x.adf", amiga, "amiga") == "" && refuse("mount 0 x", only, "amiga") == "", "drives");
    CHECK(refuse("key 04 tap", beeb, "beeb") == "" && refuse("key 04 tap", amiga, "beeb") != "", "keys");
    CHECK(refuse("lib acorn put beeb/1 A 1 x", atom, "amiga") != "" && refuse("lib acorn put beeb/1 A 1 x", beeb, "amiga") == "", "saving");
    CHECK(refuse("fav acorn", atom, "amiga") == "" && refuse("fav acorn", old, "amiga") != "" && refuse("fav add games/1", atom, "amiga") != "", "favourites");
    CHECK(refuse("padmap set games/1 2 up 04", beeb, "amiga") == "" && refuse("padmap set 2 up 04", beeb, "amiga") != "", "padmap");
    CHECK(refuse("wifi list", old, "amiga") == "" && refuse("bt list", atom, "amiga") == "" && refuse("ls Saved", beeb, "amiga") != "", "any");

    // the exact-68000 core: never for what needs a 68020
    Now a500 = parseMachine({"running: a500", "saved: a500", "3 steps"});
    std::map<int, Str> ks{{0, "1.3"}, {1, "3.1"}, {2, "2.04"}};
    CHECK(Str(coreFor(true, {{'T', 0}, {'C', 0}, {'K', 0}}, ks)) == "a500" && Str(coreFor(true, {{'K', 2}}, ks)) == "a500", "exact core");
    CHECK(Str(coreFor(false, {{'K', 0}}, ks)) == "amiga" && Str(coreFor(true, {{'T', 1}}, ks)) == "amiga" &&
          Str(coreFor(true, {{'C', 3}}, ks)) == "amiga" && Str(coreFor(true, {{'K', 1}}, ks)) == "amiga", "normal core");
    CHECK(refuse("mount 0 x", a500, "amiga") == "" && refuse("mount 0 x", amiga, "a500") != "" && refuse("mount 0 x", only, "a500") == "" &&
          refuse("key 04 tap", a500, "beeb") != "" && writeBlock(a500) == "" && mayRead(a500), "commands on the exact core");

    Update u = parseUpdate({"installed 28", "release 29", "text better"});
    CHECK(u.offered == 29 && has(u.text, "On the stick: update 29, better"), u.text);
    CHECK(parseUpdate({"installed 28", "ERROR: no stick"}).text == "Update 28 is installed.", "no stick");
    CHECK(!parseUpdate({"ERROR: unknown command"}).known, "old Pico");

    std::vector<Change> ch;
    addChange(ch, "beeb/1", "tested", quoted("new"), quoted("old"));
    CHECK(ch.size() == 1 && mayPut(ch[0], quoted("old")) && mayPut(ch[0], quoted("new")) && !mayPut(ch[0], quoted("theirs")), "mayPut");
    addChange(ch, "beeb/1", "tested", quoted("newer"), quoted("new"));
    CHECK(ch.size() == 1 && ch[0].base == quoted("old"), "base stays");
    addChange(ch, "beeb/1", "tested", quoted("old"), quoted("old"));
    CHECK(ch.empty(), "back to the card's");
    JsonDocument x, y;
    deserializeJson(x, "{\"b\":{\"q\":\"1\",\"p\":\"2\"}}"); deserializeJson(y, "{\"b\":{\"p\":\"2\",\"q\":\"1\"}}");
    CHECK(norm(x.as<JsonVariantConst>()) == norm(y.as<JsonVariantConst>()), "order of keys");
    deserializeJson(x, "{\"title\":\"T\",\"unknown\":\"kept\",\"tested\":\"x\"}");
    withField(x.as<JsonObject>(), "tested", "");
    CHECK(x.as<JsonObject>().size() == 2 && x["unknown"] == "kept", "withField");

    Lines keys; for (const Str &t : c64Typing()) if (starts(t, "key ")) keys.push_back(t);
    CHECK(keys == list(c["typing"]), "C64 typing");
    for (JsonVariantConst k : c["keys"].as<JsonArrayConst>()) CHECK(gameKey(k[0] | "") == (k[1] | ""), k[1].as<const char *>());
    CHECK(pictureKey(c["picture"] | "") == "ouch! run" && pictureKey("a.webp") == "" && pictureKey("a.1234567Z.webp") == "", "pictureKey");
    auto g = games({"Ouch! Run.d64", "Ouch! Run.crt", "adding.tmp", "honey.prg"}, {"ouch! run.00000001.webp", "ouch! run.00000002.webp"});
    CHECK(g.size() == 2 && g[1].files[0] == "Ouch! Run.crt" && g[1].picture == "ouch! run.00000002.webp", "games");
    CHECK(c64Play("A.crt") == Lines{"mount 1 C64/A.crt"} && c64Play("A.prg").back() == "mount 2 C64/A.prg" && c64Play("A.d64")[1] == "eject 1", "c64Play");
    auto l = listed("-rw-rw-rw- 1 user group 1234 Dec 24 2026 Honey  Bee.crt\r\ndrwxrwxrwx 1 user group 0 Dec 24 2026 dir\r\n");
    CHECK(l.size() == 1 && l[0] == "Honey  Bee.crt", "listing");

    // the real list: every title is read and can be started; the largest numbers the screen must hold
    Str lib = root + "/launcher/data/acorn/card/Launcher/acorn/";
    std::istringstream v(slurp(lib + "version.txt"));
    Str key; long ver, titles = 0; size_t most = 0;
    v >> ver;
    while (v >> key >> ver) {
        if (key == "system") continue;
        std::istringstream f(slurp(lib + key + ".txt"));
        for (Str line; std::getline(f, line);) {
            size_t t = line.find('\t', line.find('\t') + 1);
            if (t == Str::npos) continue;
            JsonDocument r;
            CHECK(!deserializeJson(r, line.substr(t + 1)), key);
            most = std::max(most, line.size());
            Machine &m = sys.machines[machineOf(r.as<JsonObjectConst>())];
            Start st = startOf(r.as<JsonObjectConst>(), m.id);
            CHECK(st.ok, "no start " << key);
            Lines k;
            for (auto &sl : st.lines) CHECK(keyCommands(sl, m, k, err), err << " " << key);
            titles++;
        }
    }
    if (titles) CHECK(titles == 3555, titles);
    std::cout << checks << " checks, " << bad << " failed; real titles: " << titles << ", longest record " << most << "\n";
    return bad != 0;
}
