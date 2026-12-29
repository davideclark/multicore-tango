// The keys a controller's button can be mapped to: usage codes as a USB keyboard sends them. Both screens' pickers.
#pragma once
#include <stdint.h>

struct PKey {
    uint8_t usage; const char *label; bool pad;
    PKey(uint8_t u, const char *l, bool p = false) : usage(u), label(l), pad(p) {}      // the 3.5" screen builds as C++11
};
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
