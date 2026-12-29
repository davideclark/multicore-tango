// Launching an entry on the Amiga: the same sequence as Launcher.play() in
// web/server.py, run in its own task so the screen stays responsive.
#pragma once
#include <Arduino.h>
#include <vector>

#include "pico.h"
#include "rules.h"

struct PlayRequest {
    String title;
    String profile;                                 // A500, A500+ or A1200
    std::vector<String> disks;                      // floppy images, DF0, DF1, ...
    std::vector<String> hdd;                        // hard disk images, DH0, DH1
    std::vector<std::pair<char, int>> options;      // NanoMig options that override the profile
    String padmap;                                  // "games/1583": the title's pad mapping on the Pico (padmap load)
    std::vector<String> prep;                       // run while held in reset, before the disks (Play WHDLoad: eject 0, whd ...)
    // the floppy drives (2026-12-14, as web/server.py): drives 1-4 and what goes in each (mounts[d]: a card path, ""
    // empty); writable: one of My disks is among them (writing on). drives 0: the old way, 2 drives filled from disks
    int drives = 0;
    std::vector<String> mounts;
    bool writable = false;
    // the Pico keeps the disks and machine on its card ("save quiet", held in reset), so a power-on starts this game
    // again (2026-12-19); off for the slave update floppy (a one-off job)
    bool save = true;
};

enum PlayState { PLAY_IDLE, PLAY_RUNNING, PLAY_DONE, PLAY_FAILED };

enum PlayKind { KIND_PLAY, KIND_SWAP };

// Put one disk into a drive: the web launcher's "Disk N" (mount <drive> <path>, no reset).
// False if something is already running. Progress shows through the same state as a launch.
// protect: also write-protect the drives again (a game disk going back in after saving to one of My disks).
bool swapStart(Pico &pico, int drive, const String &path, const String &label, bool protect = false);

// One of My disks into a drive, writing enabled (they are there to be saved to); create: make it first (newdisk).
bool savedDiskStart(Pico &pico, int drive, const String &name, bool create);
PlayKind playKind();

// Leave a drive empty (the Pico's "eject <drive>").
bool ejectStart(Pico &pico, int drive);

// Floppy write protection is ONE core setting for all drives (option P: 0 = writing enabled,
// 1 = protected; the core's default is protected, which keeps the game library safe).
// inserted: what is in DF0 and DF1 ("" empty), put in again after the change so AmigaDOS sees it.
bool writeProtectStart(Pico &pico, bool protect, const std::vector<String> &inserted);

// Mount the drive's blank disk and enable writing, so the Amiga can format and save to it.
bool blankStart(Pico &pico, int drive);

// Blank, formatted, empty disks on the Pico's card, one per drive (the Amiga writes into
// whatever is mounted, so two drives cannot share one image). tools/make_blank_adf.py.
constexpr const char *BLANK_ADF[2] = {"Blank/blank-df0.adf", "Blank/blank-df1.adf"};

// Any list of Pico commands as an operation with the same progress overlay (the WiFi pages use it).
// `subject` is the line under the heading, `done` the status text on success, timeoutMs the wait for each reply.
bool opStart(Pico &pico, const std::vector<String> &cmds, const String &subject, const String &done,
             const char *run, const char *ok, const char *fail, uint32_t timeoutMs = 8000, const char *machine = "amiga");

// An Acorn title (the Android app's AcornPlay): changes to its machine, saves what waited for the card, then types its
// start. `id` ("beeb/356"): playLive() once it was started.
struct AcornRequest { String title, id, machine; rules::Start start; rules::Controls controls; };
bool acornStart(Pico &pico, const AcornRequest &r);
// A C64 game's file ("" = just the C64, restarted if it runs already).
bool c64Start(Pico &pico, const String &title, const String &file);
bool machineStart(Pico &pico, const String &machine);        // only change to this machine
bool saveStart(Pico &pico);                         // what waits for the card, though it restarts the machine
String playLive();                                  // the Acorn title started last ("" none, or another machine since)
String playSubject();                               // the line under the overlay heading ("" = show the game)

// Overlay heading for the current state ("Starting...", "Disk inserted", "Could not eject", ...).
String playHeading();

// False if a launch is already running.
bool playStart(Pico &pico, const PlayRequest &req);
PlayState playState();
String playStatus();                                // what the task is doing now
std::vector<String> playLog();                      // commands and replies so far
void playClear();                                   // back to idle after DONE/FAILED

// The machines' names, in the list's order (the Machine button cycles through them).
const char *const *profileNames(int &count);
// The machines from the title list's system.json ("profiles": their order, "machines": name -> {"T":0,"K":2,...}),
// 2026-12-08: one definition for every device. Without them (an older card): the built-in ones. From the UI task.
void playSetMachines(const char *json, size_t len);
// A machine's own floppy drive count (its "D" + 1, 1-4), 0 if it has none (Auto: one per disk).
int machineDrives(const String &name);
