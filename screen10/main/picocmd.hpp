// C++ face of pico.c for the pages: a command's reply as trimmed lines, as the S3 screens' Pico::command gives it.
#pragma once
#include <stdint.h>

#include <functional>
#include <string>
#include <vector>

// Same rules as pico_command(): one at a time, never resent once it may have reached the Pico.
// onLine (optional): each reply line as soon as it arrives (Bluetooth only); `lines` still holds the whole reply.
using LineFn = std::function<void(const std::string &)>;
bool picoCmd(const std::string &line, std::vector<std::string> &lines, std::string &err, uint32_t timeoutMs = 8000,
             const LineFn &onLine = nullptr);
// Can a command be tried at all? Bluetooth needs no WiFi; telnet does.
bool picoAvailable();
// Hang up (the Pico serves one client per link); every operation does this when it is done.
void picoClose();

inline bool startsWith(const std::string &s, const char *p) { return s.rfind(p, 0) == 0; }
