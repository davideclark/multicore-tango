// BLE client for the Pico's serial-style GATT service (the Nordic UART layout the Pico advertises as
// "Amiga Tango Pico"). It moves text: write a command line, collect the notifications that come back.
// Pico (pico.cpp) puts the shell protocol on top, so everything above it is unchanged.
#pragma once
#include <Arduino.h>
#include <vector>

// 1 (the default) starts the Bluetooth link to the Pico at boot; the shell falls back to telnet over WiFi.
// Build with -DPICO_BLE_LINK=0 for a WiFi-only screen (WiFi power save is then off, which is faster).
#ifndef PICO_BLE_LINK
#define PICO_BLE_LINK 1
#endif

// A Pico seen by scanPicos(): its advertised name and whether it has been named (the Pico's manufacturer data,
// company 0xFFFF, 'T', flags bit 0; a Pico without it is older firmware: unnamed).
struct PicoAd {
    String address, name;
    bool named = false;
    int rssi = 0;
};

class BleLink {
public:
    // Start the Bluetooth stack. Call once from setup(): starting it later from a task on the other core
    // aborts inside the controller (coex_core_enable) while WiFi is running.
    void begin();
    // Find the Pico (the cached address, else a scan for the service), connect and subscribe.
    // `want` may name an address ("88:a2:9e:f9:b5:7f") to use without scanning. False with the reason in `err`.
    bool connect(const String &want, String &err);
    bool connected();
    void disconnect();

    // Every Pico in range (the UART service), strongest first, from an active scan of `seconds`. Blocking: run it
    // from a task, with no command running. Drops a connection first.
    std::vector<PicoAd> scanPicos(uint32_t seconds);
    // Talk to this Pico from now on (first-run setup picked it): drops a connection to another one.
    void setTarget(const String &address);

    // Write text to the Pico in MTU-sized pieces. False if the link is down or a write fails.
    bool write(const String &s);

    // Move what has arrived so far onto the end of `into`.
    void take(String &into);

    String address() const { return addr_; }
    uint32_t scanMs() const { return scanMs_; }          // how long the last connect spent scanning
    uint32_t connectMs() const { return connectMs_; }    // and connecting
    uint32_t discoverMs() const { return discoverMs_; }  // and finding the serial service on the Pico

private:
    String addr_;
    uint32_t scanMs_ = 0, connectMs_ = 0, discoverMs_ = 0;
};

extern BleLink bleLink;
