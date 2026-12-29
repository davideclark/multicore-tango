// Client for the Pico's command shell: same job as Pico in web/server.py. The shell is the same text
// protocol over two links: Bluetooth LE (blelink.cpp, needs no WiFi) and telnet. One command at a time.
#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <functional>
#include <vector>

#include "blelink.h"       // PICO_BLE_LINK

enum PicoLink {
    LINK_AUTO,      // Bluetooth first; telnet if the Pico cannot be reached over Bluetooth
    LINK_BLE,       // Bluetooth only
    LINK_WIFI,      // telnet only
};

class Pico {
public:
    Pico() {}
    void begin();                   // from setup(): creates the lock (see command())
    explicit Pico(const char *host, uint16_t port = 23) : host_(host), port_(port) {}

    // Which address to talk to over telnet. It differs per WiFi network (the Pico gets its own DHCP
    // lease), so wifinet.cpp sets it when the screen joins a network. A changed address drops the session.
    // The address telnet would use (the one the Pico reported, else the host name): for FTP.
    String address() const { return learned_.length() ? learned_ : host_; }
    void setHost(const String &host) { if (host != host_) { host_ = host; sock_.stop(); } }

    // Which link to use (from /launcher/wifi.json), and optionally the Pico's Bluetooth address so the
    // screen need not scan for it.
    void setLink(PicoLink l) { link_ = l; }
    void setBleAddress(const String &a) { bleWant_ = a; }

    // The link the last command used, for the footer: "Bluetooth", "WiFi" or "" if none yet.
    String linkUsed() const { return used_; }

    // The Pico's own WiFi network as it last reported it ("no WiFi" if it had none), "" if not known yet.
    String network() const { return String(network_); }

    // Send one command; fill `lines` with the reply (echo and prompt removed).
    // Returns false on a connection/timeout error, with the reason in `err`.
    // A command that may have reached the Pico is never resent: a repeated
    // mount or reset is not harmless. (Only a failure *before* anything was sent
    // may be retried, or moved from Bluetooth to telnet.)
    // timeoutMs: how long to wait for the reply. Most commands answer in well under a second; a WiFi join
    // on the Pico can take up to about 105 s (three tries and the way back).
    // Commands come from several tasks (a launch, the WiFi page, the start-up status query): one at a time,
    // the others wait. The Pico serves one client per link.
    // onLine (optional): each reply line as soon as it arrives, for progress (Bluetooth only; over telnet the
    // lines come at the end). `lines` still holds the whole reply, the streamed lines first.
    using LineFn = std::function<void(const String &)>;
    bool command(const String &line, std::vector<String> &lines, String &err, uint32_t timeoutMs = 8000,
                 const LineFn &onLine = nullptr);

    // Can a command be tried at all? Bluetooth needs no WiFi on the screen; telnet does.
    bool available() const {
#if PICO_BLE_LINK
        if (link_ != LINK_WIFI) return true;
#endif
        return WiFi.status() == WL_CONNECTED;
    }

    // Hang up. The Pico serves one client per link at a time (telnet also drops idle ones after a few
    // seconds), so a launch closes its session when done instead of holding the slot.
    void close();

    // After a change of machine: Bluetooth at once again, not telnet for the rest of the minute.
#ifdef SCREEN10
    void retryBle();                // screen10/main/shared.cpp
#else
    void retryBle() { bleFailedAt_ = 0; }
#endif

private:
    enum Sent { NOT_SENT, SENT };           // did the command leave the screen?
    bool connect(String &err);
    void drain();
    bool commandTelnet(const String &line, std::vector<String> &lines, String &err, uint32_t timeoutMs);
    bool commandBle(const String &line, std::vector<String> &lines, String &err, Sent &sent, uint32_t timeoutMs,
                    const LineFn &onLine);
    // Everything up to the first prompt. The Pico mirrors its debug log into
    // the telnet session and a command's log lines arrive after its prompt, so the
    // prompt is rarely the last thing received there.
    bool readUntilPrompt(uint32_t timeoutMs, String &text, String &err, int prompts = 1);
    bool readUntilPromptBle(uint32_t timeoutMs, String &text, String &err, const String &echo = "", const LineFn &onLine = nullptr);
    // a "wifi status" reply over Bluetooth tells the Pico's real address: used for the telnet fall-back
    void learnAddress(const String &line, const std::vector<String> &lines);

    String host_;
    String learned_;                // the address the Pico last reported (empty: none yet)
    char network_[40] = "";         // its network, see network(); a plain buffer: the footer reads it from another task
    uint16_t port_ = 23;
    WiFiClient sock_;
    uint32_t lastUse_ = 0;          // millis() of the last completed exchange
    PicoLink link_ = LINK_AUTO;
    String bleWant_;
    String used_;
    uint32_t bleFailedAt_ = 0;      // millis() of the last Bluetooth connect failure (0 = none)
    SemaphoreHandle_t mu_ = nullptr;
    void lock();
    void unlock() { xSemaphoreGiveRecursive(mu_); }
    bool commandLocked(const String &line, std::vector<String> &lines, String &err, uint32_t timeoutMs, const LineFn &onLine);
};
