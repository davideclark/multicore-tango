#include "play.h"

#include "acornlist.h"
#include "diskparse.h"
#include "machines.h"

#include <ArduinoJson.h>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <map>

namespace {
constexpr int DRIVES = 2;               // floppy drives to enable; Play fills them with disks 1..n
constexpr uint32_t HDD_SETTLE_MS = 500; // between mounting DH0 and DH1 (a core race, see HANDOFF)
constexpr uint32_t KICKSTART_SETTLE_MS = 1500;

// The machines: only the title list's (system.json "machines"; playSetMachines), no table of our own (2026-12-08): with
// none, Play refuses and says so. Letters are the Pico's 'set' options (T CPU, Z turbo, C chipset, K Kickstart, Y chip,
// X slow, Q fast RAM). names_ points into machines_ (rebuilt only by playSetMachines, on the UI task, which is where
// the names are used); the play task copies its machine under mlock_.
struct Machine { String name; std::vector<std::pair<char, int>> opts; bool exact; };   // exact: on the a500 core ("cores")
std::vector<Machine> machines_;
std::vector<const char *> names_;
std::map<int, std::string> kickstarts_;    // the card's, by slot
SemaphoreHandle_t mlock_;

std::vector<std::pair<char, int>> machineOpts(const String &name) {
    std::vector<std::pair<char, int>> o;
    if (!mlock_) mlock_ = xSemaphoreCreateMutex();
    xSemaphoreTake(mlock_, portMAX_DELAY);
    for (const Machine &m : machines_) if (m.name == name) o = m.opts;
    xSemaphoreGive(mlock_);
    return o;
}

// The core for this machine with these settings: "a500" (the exact 68000) or "amiga".
String coreOf(const String &name, const std::vector<std::pair<char, int>> &opts) {
    if (!mlock_) mlock_ = xSemaphoreCreateMutex();
    xSemaphoreTake(mlock_, portMAX_DELAY);
    bool exact = false;
    for (const Machine &m : machines_) if (m.name == name) exact = m.exact;
    String core = rules::coreFor(exact, opts, kickstarts_);
    xSemaphoreGive(mlock_);
    return core;
}

volatile PlayState state_ = PLAY_IDLE;
volatile PlayKind kind_ = KIND_PLAY;
std::vector<String> opCmds_;            // the commands of an insert/eject/blank/write-protect operation
String opDone_;                         // and its success text
String headRun_, headDone_, headFail_;  // overlay headings for the current operation
String subject_;                        // the line under the heading; empty = the game being viewed
uint32_t cmdTimeout_ = 8000;            // how long run() waits for a reply (a WiFi join takes up to ~30 s)
SemaphoreHandle_t lock_;
String status_;
std::vector<String> log_;
PlayRequest req_;
Pico *pico_;
String opMachine_;                      // the machine opCmds_ are for
AcornRequest acorn_;
String c64File_, live_;

void setStatus(const String &s) {
    Serial.printf("play[%u] status: %s\n", (unsigned)millis(), s.c_str());
    xSemaphoreTake(lock_, portMAX_DELAY);
    status_ = s;
    xSemaphoreGive(lock_);
}

void addLog(const String &s) {
    Serial.printf("play[%u] %s\n", (unsigned)millis(), s.c_str());
    xSemaphoreTake(lock_, portMAX_DELAY);
    log_.push_back(s);
    xSemaphoreGive(lock_);
}

// Send one command and log it. False on an error reply or a connection problem.
bool run(const String &cmd) {
    if (cmd.startsWith("pause ")) { delay(cmd.substring(6).toInt()); return true; }
    bool keys = cmd.startsWith("key ");     // typing: dozens of messages, shown as one word unless one fails
    setStatus(keys ? String("typing") : cmd);
    if (!keys) addLog("> " + cmd);
    std::vector<String> lines;
    String err;
    size_t shown = 0;               // lines already in the log because they were shown as they came (a WiFi join's retries)
    auto live = [&shown, keys](const String &l) { if (!keys) { addLog(l); shown++; } };
    if (!pico_->command(cmd, lines, err, cmdTimeout_, live)) { addLog(err); return false; }   // never resent: it may have run
    bool good = true;
    if (keys) {
        rules::Lines l;
        for (const String &x : lines) l.push_back(x.c_str());
        if (rules::allOk(cmd.c_str(), l)) return true;
        good = false;
    }
    for (size_t i = 0; i < lines.size(); i++) {
        if (i >= shown) addLog(lines[i]);
        if (lines[i].startsWith("ERROR") || lines[i].startsWith("usage")) good = false;
    }
    return good;
}

bool runAll(const std::vector<String> &cmds) {
    for (const String &c : cmds)
        if (!run(c)) return false;
    return true;
}

// The Pico's current options, from the reply to a bare "set": words like T=0 Z=0 ...
bool readOptions(std::vector<std::pair<char, int>> &out) {
    std::vector<String> lines;
    String err;
    setStatus("reading machine settings");
    if (!pico_->command("set", lines, err)) { addLog(err); return false; }
    for (const String &l : lines) {
        int i = 0;
        while (i < (int)l.length()) {
            int sp = l.indexOf(' ', i);
            String w = sp < 0 ? l.substring(i) : l.substring(i, sp);
            if (w.length() > 2 && w[1] == '=') out.push_back({w[0], w.substring(2).toInt()});
            if (sp < 0) break;
            i = sp + 1;
        }
    }
    return true;
}

int current(const std::vector<std::pair<char, int>> &opts, char k) {
    for (const auto &o : opts) if (o.first == k) return o.second;
    return -1000;
}

// To this machine, if the board runs another. fresh: its core was loaded just now.
bool switchTo(const String &id, bool &fresh) {
    fresh = false;
    rules::Now n;
    String err;
    setStatus("asking which machine runs");
    if (!machinesAsk(n, err)) { addLog(err); return false; }
    if (n.onlyAmiga) {
        if (rules::isAmiga(id.c_str())) return true;    // its one Amiga plays the exact core's titles too
        addLog("ERROR: this board has only the Amiga");
        return false;
    }
    if (n.running == id.c_str()) return true;
    if (n.running.empty()) { addLog(n.error.c_str()); return false; }
    live_ = "";
    String name = rules::coreName(id.c_str());
    addLog("Changing to the " + name + ": about 15 seconds");
    setStatus("changing machine");
    std::vector<String> lines;
    if (pico_->command("machine " + id, lines, err, 8000)) {
        for (const String &l : lines) if (l.startsWith("ERROR") || l.startsWith("usage")) { addLog(l); return false; }
    } else addLog("(no answer: looking whether it changes)");
    delay(3000);
    // The Pico may restart once more after its first answer (it notices the new core's cold start): two answers, 3 s apart
    bool once = false;
    for (uint32_t t0 = millis(); millis() - t0 < 75000; delay(once ? 3000 : 1000)) {
        pico_->retryBle();
        if (!machinesAsk(n, err)) { once = false; continue; }
        if (n.running == id.c_str() && !once) { once = true; continue; }
        if (n.running == id.c_str()) { addLog("running: " + name); fresh = true; return true; }
        if (n.error.find("got stuck") != std::string::npos) break;
    }
    addLog(n.running.empty() && n.error.size() ? String(n.error.c_str()) : "ERROR: the board didn't change to the " + name);
    return false;
}

void ending(bool ok, const String &done) {
    setStatus(ok ? done : String("Failed"));
    pico_->close();                 // free the Pico's single telnet slot
    state_ = ok ? PLAY_DONE : PLAY_FAILED;
}

// What waited for the card, now that this job restarts the machine anyway. Never stops the job. A machine that doesn't
// share the card is held in reset until 4 s after the Pico's last use of it; what is typed before that is lost.
void savePending() {
    String why;
    if (!acornPending()) return;
    setStatus("saving to the card");
    bool held = !rules::writeBlock(machinesNow()).empty();
    if (!acornFlush(why)) addLog("(not saved yet: " + why + ")");
    if (held) { setStatus("the machine restarts"); delay(6000); }
}

void acornTask(void *) {
    {
        const AcornRequest &r = acorn_;
        MachineJob job(r.machine.c_str(), true);
        rules::System sys;
        bool ok = acornSystem(sys) && sys.machines.count(r.machine.c_str()), fresh = false;
        if (!ok) addLog("ERROR: the Acorn list isn't on this screen yet");
        if (ok) savePending();
        ok = ok && switchTo(r.machine, fresh);
        if (ok) {
            const rules::Machine &m = sys.machines[r.machine.c_str()];
            bool copro = false;
            if (m.coproOff) {
                std::vector<std::pair<char, int>> have;
                ok = readOptions(have);
                copro = current(have, 'C') == 1;
            }
            rules::Lines cmds;
            std::string err;
            if (ok && !rules::playCommands(sys, m, r.start, r.controls, copro, fresh, cmds, err)) { addLog(String("ERROR: ") + err.c_str()); ok = false; }
            for (size_t i = 0; ok && i < cmds.size(); i++)
                if (!run(cmds[i].c_str())) { ok = false; run("key release"); }
        }
        live_ = ok ? r.id : String("");
        ending(ok, "Started " + r.title);
    }
    vTaskDelete(nullptr);
}

void machineTask(void *) {
    {
        MachineJob job(opMachine_.c_str(), true);
        bool fresh, ok = true;
        String why;
        if (opMachine_.length()) { savePending(); ok = switchTo(opMachine_, fresh); }
        else if (!(ok = acornFlush(why))) addLog("ERROR: " + why);
        ending(ok, opMachine_.length() ? String("Running: ") + rules::coreName(opMachine_.c_str()) : String("Saved"));
    }
    vTaskDelete(nullptr);
}

void c64Task(void *) {
    {
        MachineJob job("c64", true);
        bool fresh, ok;
        savePending();
        ok = switchTo("c64", fresh);
        if (ok && fresh && c64File_.length()) { setStatus("the C64 starts"); delay(rules::C64_BOOT_MS); }
        rules::Lines cmds;
        if (c64File_.length()) cmds = rules::c64Play(c64File_.c_str());
        else if (!fresh) cmds = {"eject 1"};
        for (size_t i = 0; ok && i < cmds.size(); i++)
            if (!run(cmds[i].c_str())) { ok = false; run("key release"); }
        live_ = "";
        ending(ok, c64File_.length() ? "Started " + subject_ : String("The Commodore 64 is running"));
    }
    vTaskDelete(nullptr);
}

void swapTask(void *) {
    bool ok;
    { MachineJob job(opMachine_.c_str()); ok = runAll(opCmds_); }
    setStatus(ok ? opDone_ : String("Failed"));
    pico_->close();                 // free the Pico's single telnet slot
    state_ = ok ? PLAY_DONE : PLAY_FAILED;
    vTaskDelete(nullptr);
}

void task(void *) {
    const PlayRequest &r = req_;
    // wanted machine: the profile, then the entry's own overrides
    std::vector<std::pair<char, int>> want = machineOpts(r.profile);
    bool defined = !want.empty();
    for (const auto &o : r.options) {
        bool found = false;
        for (auto &w : want) if (w.first == o.first) { w.second = o.second; found = true; }
        if (!found) want.push_back(o);
    }
    String core = coreOf(r.profile, want);
    MachineJob *job = new MachineJob(core.c_str(), true);
    bool fresh;
    savePending();
    bool ok = switchTo(core, fresh);
    std::vector<std::pair<char, int>> have;
    if (ok && !readOptions(have)) ok = false;
    if (!defined) {                                  // no guess: the list defines the machines (see machines_)
        int n;
        profileNames(n);
        String why = n ? "No machine called " + r.profile + " in the title list" : String("No machines defined in the title list");
        addLog(why);
        setStatus(why);
        ok = false;
    }
    for (size_t i = 0; i < want.size(); i++)        // the drives: r.drives (title, machine, one per disk), below
        if (want[i].first == 'D') { want.erase(want.begin() + i); break; }
    bool hasP = false;                               // write protection: always back to protected for a launch,
    for (const auto &w : want) if (w.first == 'P') hasP = true;   // so the game library is never left writable
    if (r.writable) {                                // one of My disks in the plan: writing on, to save to it
        for (auto &w : want) if (w.first == 'P') w.second = 0;
        if (!hasP) want.push_back({'P', 0});
    } else if (!hasP) want.push_back({'P', 1});
    bool hasI = false;                               // no hard disk: IDE off, or DH0/DH1 mount and take chip RAM
    for (const auto &w : want) if (w.first == 'I') hasI = true;   // (Banshee, Pinball Illusions: out of memory)
    if (r.hdd.empty() && !hasI) want.push_back({'I', 0});
    std::vector<String> changes;
    bool kickstartChange = false;
    for (const auto &w : want)
        if (current(have, w.first) != w.second) {
            changes.push_back(String("set ") + w.first + " " + w.second);
            if (w.first == 'K') kickstartChange = true;
        }
    int nd = r.drives >= 1 && r.drives <= 4 ? r.drives : DRIVES;
    if (current(have, 'D') != nd - 1) changes.push_back(String("set D ") + (nd - 1));

    std::vector<String> disks;
    for (int d = 0; d < 4; d++) {                   // the drives above nd emptied too: they are off
        String p = d >= nd ? String("") : r.drives ? (d < (int)r.mounts.size() ? r.mounts[d] : String(""))
                                                   : (d < (int)r.disks.size() ? r.disks[d] : String(""));
        disks.push_back(p.length() ? String("mount ") + d + " " + p : String("eject ") + d);
    }
    if (!r.hdd.empty()) {
        // DH0 and DH1 are drives 4 and 5. The floppies stay empty so the hard disk boots.
        for (size_t k = 0; k < r.hdd.size() && k < 2; k++) {
            if (k) disks.push_back(String("pause ") + HDD_SETTLE_MS);
            disks.push_back(String("mount ") + (4 + k) + " " + r.hdd[k]);
        }
        if (r.hdd.size() < 2) disks.push_back("eject 5");
    }

    if (ok) {
        // Hold the Amiga in reset BEFORE anything changes under it. Swapping a hard-disk image
        // under a running Amiga lets a write land in the wrong place: a damaged system image was
        // found with a PFS3 bitmap block over its partition's first block, so DH0 vanished
        // ("No disk present"). Changing CPU, memory or Kickstart under a running program also
        // crashes it. So: hold, change disks and machine, then release.
        ok = run("reset hold");     // also clears the Pico's pad mapping
        // Play WHDLoad: the launch floppy gets this game's start line (whd) before it is mounted. A Pico without
        // the whd command (older firmware) answers "ERROR: unknown command": the launch stops here, nothing changed
        if (ok && !r.prep.empty()) ok = runAll(r.prep);
        if (ok) {
            ok = runAll(disks);
            if (ok && !changes.empty()) ok = runAll(changes);
        }
        // the title's pad mapping (docs/pad-key-mapping-design-2026-11-28.md). Never fatal: a Pico without the padmap
        // command (older firmware, "ERROR: unknown command") or a card error just leaves the pad unmapped
        if (ok && r.padmap.length() && !run("padmap load " + r.padmap)) addLog("(no pad mapping loaded)");
        // saved on the Pico's card so a power-on starts this game again; never fatal (an older Pico ignores "quiet"
        // and shows the OSD's "Settings saved" box)
        if (ok && r.save && !run("save quiet")) addLog("(settings not saved)");
        // never leave the Amiga held, whatever happened above
        bool released = run("reset release");
        ok = ok && released;
        // a reset keeps RAM, so the first boot after a Kickstart switch finds the old
        // Kickstart's structures; a second reset boots cleanly
        if (ok && kickstartChange) {
            setStatus("second reset (Kickstart changed)");
            delay(KICKSTART_SETTLE_MS);
            ok = run("reset");
        }
    }
    setStatus(ok ? String("Started ") + r.title : String("Failed"));
    pico_->close();                 // free the Pico's single telnet slot
    delete job;
    state_ = ok ? PLAY_DONE : PLAY_FAILED;
    vTaskDelete(nullptr);
}

// The common part of every start: the overlay's texts, an empty log, the task.
bool begin(Pico &pico, PlayKind kind, const char *run, const char *ok, const char *fail, const String &subject,
           uint32_t timeoutMs, TaskFunction_t fn, const std::function<void()> &set) {
    if (!lock_) lock_ = xSemaphoreCreateMutex();
    if (state_ == PLAY_RUNNING) return false;
    pico_ = &pico;
    kind_ = kind;
    headRun_ = run; headDone_ = ok; headFail_ = fail;
    subject_ = subject;
    cmdTimeout_ = timeoutMs;
    set();
    xSemaphoreTake(lock_, portMAX_DELAY);
    log_.clear();
    status_ = "starting";
    xSemaphoreGive(lock_);
    state_ = PLAY_RUNNING;
    if (xTaskCreatePinnedToCore(fn, "play", 12288, nullptr, 2, nullptr, 0) == pdPASS) return true;
    state_ = PLAY_IDLE;
    return false;
}
}  // namespace

bool acornStart(Pico &pico, const AcornRequest &r) {
    return begin(pico, KIND_PLAY, "Starting...", "Started", "Could not start", r.title, 8000, acornTask, [&] { acorn_ = r; });
}

bool c64Start(Pico &pico, const String &title, const String &file) {
    return begin(pico, KIND_PLAY, "Starting...", "Started", "Could not start", title, 8000, c64Task, [&] { c64File_ = file; });
}

bool machineStart(Pico &pico, const String &machine) {
    return begin(pico, KIND_PLAY, "Changing machine...", "Changed", "Could not change", rules::coreName(machine.c_str()), 8000, machineTask,
                 [&] { opMachine_ = machine; });
}

bool saveStart(Pico &pico) {
    return begin(pico, KIND_PLAY, "Saving to the card...", "Saved", "Not saved", "Changes made on this screen", 8000, machineTask,
                 [&] { opMachine_ = ""; });
}

String playLive() { return live_; }

bool playStart(Pico &pico, const PlayRequest &req) {
    return begin(pico, KIND_PLAY, "Starting...", "Started", "Could not start", "", 8000, task, [&] { req_ = req; });
}

// One Pico command as an operation with progress, on the same overlay as a launch.
static bool startOp(Pico &pico, const std::vector<String> &cmds, const String &done,
                    const char *run, const char *ok, const char *fail,
                    const String &subject = "", uint32_t timeoutMs = 8000, const char *machine = "amiga") {
    return begin(pico, KIND_SWAP, run, ok, fail, subject, timeoutMs, swapTask,
                 [&] { opCmds_ = cmds; opDone_ = done; opMachine_ = machine; });
}

// Write protection is set BEFORE a disk goes in: AmigaDOS reads it when a disk is inserted and keeps it, so a disk
// mounted first and made writable after stays "write protected" in Workbench (test2, 2026-11-08; games that read the
// drive themselves did not mind). Changing it with a disk in: the disks are inserted again so Workbench looks again.
bool swapStart(Pico &pico, int drive, const String &path, const String &label, bool protect) {
    std::vector<String> cmds;
    if (protect) cmds.push_back("set P 1");
    cmds.push_back(String("mount ") + drive + " " + path);
    return startOp(pico, cmds, String("Inserted ") + label + (protect ? ", disks write-protected" : ""),
                   "Inserting disk...", "Disk inserted", "Could not insert");
}

bool savedDiskStart(Pico &pico, int drive, const String &name, bool create) {
    std::vector<String> cmds;
    if (create) cmds.push_back(String("newdisk ") + name);
    cmds.push_back("set P 0");
    cmds.push_back(String("mount ") + drive + " " + diskparse::path(name.c_str()).c_str());
    return startOp(pico, cmds, String("\"") + name + "\" in DF" + drive + ", writing enabled",
                   create ? "Making the disk..." : "Inserting disk...", create ? "New disk ready" : "Disk inserted",
                   create ? "Could not make the disk" : "Could not insert");
}

bool ejectStart(Pico &pico, int drive) {
    return startOp(pico, {String("eject ") + drive}, String("DF") + drive + " is empty",
                   "Ejecting...", "Disk ejected", "Could not eject");
}

bool writeProtectStart(Pico &pico, bool protect, const std::vector<String> &inserted) {
    std::vector<String> cmds = {String("set P ") + (protect ? 1 : 0)};
    for (int d = 0; d < (int)inserted.size(); d++)
        if (inserted[d].length()) cmds.push_back(String("mount ") + d + " " + inserted[d]);
    return startOp(pico, cmds,
                   protect ? "Disks are write-protected" : "Disks are writable",
                   "Changing write protection...", protect ? "Write protected" : "Writing enabled", "Could not change");
}

bool blankStart(Pico &pico, int drive) {
    if (drive < 0 || drive > 1) return false;       // blank disks exist for DF0 and DF1 only
    return startOp(pico, {String("set P 0"), String("mount ") + drive + " " + BLANK_ADF[drive]},
                   String("Blank disk in DF") + drive + ", writing enabled",
                   "Inserting blank disk...", "Blank disk ready", "Could not insert");
}

bool opStart(Pico &pico, const std::vector<String> &cmds, const String &subject, const String &done,
             const char *run, const char *ok, const char *fail, uint32_t timeoutMs, const char *machine) {
    return startOp(pico, cmds, done, run, ok, fail, subject, timeoutMs, machine);
}

String playSubject() { return subject_; }

String playHeading() {
    return state_ == PLAY_RUNNING ? headRun_ : state_ == PLAY_DONE ? headDone_ : headFail_;
}

PlayKind playKind() { return kind_; }

PlayState playState() { return state_; }

String playStatus() {
    if (!lock_) return "";
    xSemaphoreTake(lock_, portMAX_DELAY);
    String s = status_;
    xSemaphoreGive(lock_);
    return s;
}

std::vector<String> playLog() {
    if (!lock_) return {};
    xSemaphoreTake(lock_, portMAX_DELAY);
    std::vector<String> l = log_;
    xSemaphoreGive(lock_);
    return l;
}

void playClear() { if (state_ != PLAY_RUNNING) state_ = PLAY_IDLE; }

const char *const *profileNames(int &count) {
    if (!mlock_) mlock_ = xSemaphoreCreateMutex();
    xSemaphoreTake(mlock_, portMAX_DELAY);
    xSemaphoreGive(mlock_);
    count = (int)names_.size();
    return names_.data();
}

void playSetMachines(const char *json, size_t len) {
    JsonDocument d;
    if (!json || deserializeJson(d, json, len)) return;
    JsonObject defs = d["machines"].as<JsonObject>();
    if (defs.isNull() || defs.size() == 0) { Serial.println("play: NO MACHINES in the title list's system.json"); return; }
    std::vector<Machine> ms;
    auto add = [&](const char *name) {
        JsonObject o = defs[name].as<JsonObject>();
        if (!name || o.isNull()) return;
        for (const Machine &m : ms) if (m.name == name) return;
        Machine m{String(name), {}, d["cores"][name].as<String>() == "a500"};                         // copies: ArduinoJson's strings die with d
        for (JsonPair kv : o)
            if (strlen(kv.key().c_str()) == 1 && kv.value().is<int>()) m.opts.push_back({kv.key().c_str()[0], kv.value().as<int>()});
        ms.push_back(m);
    };
    for (JsonVariant n : d["profiles"].as<JsonArray>()) add(n.as<const char *>());    // the list's order
    for (JsonPair kv : defs) add(kv.key().c_str());                                     // and any it leaves out
    if (ms.empty()) return;
    if (!mlock_) mlock_ = xSemaphoreCreateMutex();
    xSemaphoreTake(mlock_, portMAX_DELAY);
    machines_.swap(ms);
    kickstarts_.clear();
    for (JsonPair kv : d["kickstarts"].as<JsonObject>()) kickstarts_[atoi(kv.key().c_str())] = kv.value() | "";
    names_.clear();
    for (const Machine &m : machines_) names_.push_back(m.name.c_str());
    xSemaphoreGive(mlock_);
    Serial.printf("play: %u machines from the title list\n", (unsigned)machines_.size());
}

int machineDrives(const String &name) {
    for (const auto &o : machineOpts(name))
        if (o.first == 'D' && o.second >= 0 && o.second <= 3) return o.second + 1;
    return 0;
}
