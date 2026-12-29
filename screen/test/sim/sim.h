#pragma once
#include <Arduino.h>
#include <map>
#include <string>
#include <vector>

// The Pico's shell and its card, as much as the screen uses. It notes what a real board would suffer from.
struct Board {
    std::string card, machine = "beeb", next;
    uint32_t heldUntil = 0;                 // the Atom in reset after a write: until 4 s after the card's last use
    uint32_t again = 0;                     // after a change of machine the Pico restarts once more
    uint32_t backAt = 0;                    // changing machine: no link until then
    int restarts = 0;                       // an Acorn restarted by a card access
    std::vector<std::string> log;           // every command
    std::map<std::string, bool> favs;       // "acorn beeb/1"
    bool up() const;
    void cardUsed(bool write, const std::string &why);
    std::string answer(const std::string &text);    // a message: its commands' replies, a prompt after each
    std::string one(const std::string &cmd);
    bool said(const std::string &cmd) const { return std::find(log.begin(), log.end(), cmd) != log.end(); }
    int position(const std::string &start) const;   // of the first command that begins so, -1
};
extern Board simBoard;
extern uint32_t simNow;
extern std::string simCard;                 // the screen's own card: a folder
extern std::vector<std::string> simProblems;
extern bool simVerbose, simFtp;
void problem(const std::string &s);
void simTask(const char *name, int rounds);     // let an endless task run: rounds of its waiting
void simTouch(int x, int y0, int y1);           // a finger down at y0, moving to y1, then off
