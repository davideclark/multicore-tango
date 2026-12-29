// The touchscreen launcher of a multicore board (Guition JC3248W535): Amiga, Acorn and C64, as the Android app. Machine ->
// lists -> title, read from its own microSD card, which it fills by itself from the board's (libsync.cpp, multisync.cpp).
// Talks to the Pico over Bluetooth or telnet (pico.cpp).
#include <Arduino.h>
#include <SD.h>
#include <WiFi.h>

#include "blelink.h"
#include "board.h"
#include "catalog.h"
#include "libsync.h"
#include "machines.h"
#include "multisync.h"
#include "pico.h"
#include "picopads.h"
#include "picowifi.h"
#include "play.h"
#include "touch.h"
#include "ui.h"
#include "upload.h"
#include "wifinet.h"

Pico pico;                      // its address is set per WiFi network (wifinet.cpp)

Section sections[] = {
    {"Workbench", "workbench"},
    {"Games", "games"},
    {"Demos", "demos"},
    {"Utilities", "utils"},
    {"Beeb games", "beeb"},             // from here the Acorns' (ui.cpp's ACORN0; acornlist.h's ACORN_DIRS)
    {"Electron games", "electron"},
    {"Atom", "atom"},
    {"Demos, magazines and more", "disks"},
    {"Commodore 64", "c64"},
};

constexpr unsigned FOOTER_CHARS = (BOARD_W - 16) / 6;    // the footer's text size 1 is 6 px a character

static void message(const char *line1, const char *line2 = "") {
    Arduino_Canvas *c = boardCanvas();
    c->fillScreen(BLACK);
    c->setTextColor(WHITE);
    c->setTextSize(2);
    c->setCursor(20, 100);
    c->print(line1);
    c->setTextSize(1);
    c->setCursor(20, 130);
    c->print(line2);
    c->flush();
}

#if PICO_BLE_LINK
#include <esp_heap_caps.h>
#include <esp_log.h>
// With USB-CDC as the console the IDF log goes to a UART pin and is lost; send it to USB serial so the
// Bluetooth controller's own error message is visible.
static int logToSerial(const char *fmt, va_list ap) {
    char buf[256];
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    if (n > 0) Serial.write((const uint8_t *)buf, n < (int)sizeof(buf) ? n : sizeof(buf) - 1);
    return n;
}
#endif

#if PICO_BLE_LINK
#include <esp_attr.h>
// Boot-loop guard: counts consecutive starts that did not stay up. RTC memory survives a crash reset
// (not a power-up, which the magic number detects). After two crashed starts in a row Bluetooth is skipped,
// so a Bluetooth fault can never leave the screen needing the BOOT button.
static RTC_NOINIT_ATTR uint32_t bleMagic, bleTries;
static bool bleAllowed() {
    if (bleMagic != 0xB1E0B1E0u) { bleMagic = 0xB1E0B1E0u; bleTries = 0; }
    // Only a real crash counts: a panic or a watchdog. A power-up, the reset button, a USB reset (opening the
    // serial port, flashing) or a software restart is not one. Counting every restart switched Bluetooth off
    // after a flash plus a few serial checks, and the screen then ran on WiFi alone without saying so.
    esp_reset_reason_t why = esp_reset_reason();
    bool crashed = why == ESP_RST_PANIC || why == ESP_RST_INT_WDT || why == ESP_RST_TASK_WDT || why == ESP_RST_WDT ||
                   why == ESP_RST_BROWNOUT;
    if (!crashed) bleTries = 0;
    if (bleTries >= 2) { Serial.println("ble: skipped, the last two starts crashed"); return false; }
    bleTries++;
    return true;
}
#endif

void setup() {
    Serial.begin(115200);
#if PICO_BLE_LINK
    esp_log_set_vprintf(logToSerial);
#endif
    bool sd = boardBegin();         // display, touch (calibrating if the board needs it), SD

    if (!sd) {
        message("No SD card", "Insert the launcher card and reset.");
        for (;;) delay(1000);
    }
#if PICO_BLE_LINK
    Serial.printf("ble: before start: internal heap %u free, largest block %u, PSRAM %u\n",
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL), (unsigned)ESP.getFreePsram());
    if (bleAllowed()) bleLink.begin();   // the Bluetooth stack starts here, once (see blelink.h)
#endif
    pico.begin();
    machinesBegin(pico);
    multisyncBegin();
    wifiBegin();                    // reads /launcher/wifi.json; the scan and join happen in loop()

    uint32_t t0 = millis();
    for (Section &s : sections) {
        loadSection(s);                 // none yet on a new card: empty until the list is copied
        Serial.printf("%s: %u entries\n", s.name, (unsigned)s.entries.size());
    }
    Serial.printf("indexes loaded in %u ms, free PSRAM %u\n", (unsigned)(millis() - t0), (unsigned)ESP.getFreePsram());
    uiBegin(boardCanvas(), sections, sizeof sections / sizeof sections[0]);
    libsyncBegin(pico);             // the title list on the Pico, copied here (libsync.cpp)
}

void loop() {
#if PICO_BLE_LINK
    if (bleTries && millis() > 30000) bleTries = 0;      // it stayed up: not a crash loop
#endif
    if (Serial.available()) {
        int c = Serial.read();
        if (c == 'c') {                                     // recalibrate on request
            boardCalibrate();
            uiInvalidate();
        } else if (c == 'w') {                              // diagnostic: blocking WiFi scan, list everything seen
            wifiDiagnose();
        } else if (c == 'f' || c == 'F') {                  // test first-run setup: f = wifi.json aside, F = back
            const char *j = "/launcher/wifi.json", *keep = "/launcher/wifi.json.keep", *made = "/launcher/wifi.json.setup";
            bool ok;
            {
                TouchBusGuard g;
                if (c == 'f') ok = !SD.exists(keep) && SD.exists(j) && SD.rename(j, keep);
                else {
                    ok = SD.exists(keep);
                    if (ok && SD.exists(j)) { SD.remove(made); SD.rename(j, made); }   // what setup wrote, for a look
                    ok = ok && SD.rename(keep, j);
                }
            }
            Serial.printf("setup test: %s\n", !ok ? "nothing done (f needs wifi.json and no wifi.json.keep; F needs wifi.json.keep)"
                                                  : c == 'f' ? "wifi.json -> wifi.json.keep, restarting" : "wifi.json.keep -> wifi.json, restarting");
            if (ok) { delay(200); ESP.restart(); }
        }
    }

    wifiTick();
    // the Pico's network, for the footer and for the screen's WiFi to follow (wifiFollow): asked a few seconds after
    // start, every 30 s until it answers, then every 5 minutes in case the Pico moved by itself (the hotspot went away)
    // and 15 s after the screen's own WiFi came back (what took it away, a hotspot switched off, most likely moved the
    // Pico too, and the Pico rejoins by itself within ~15 s)
    static uint32_t nextAsk = 4000;
    static bool wasUp = false;
    bool up = wifiUp();
    static bool clockAsked = false;                      // the date, for "Mark as tested"
    if (up && !clockAsked) { clockAsked = true; configTime(0, 0, "pool.ntp.org"); }
    if (up && !wasUp && millis() > 20000 && (int32_t)(nextAsk - millis()) > 15000) nextAsk = millis() + 15000;
    wasUp = up;
    if (millis() > nextAsk && !uiFirstRun() && pico.available() && playState() != PLAY_RUNNING && picoWifiState() != FETCH_BUSY &&
        picoPadsState() != FETCH_BUSY) {
        picoWifiFetch(pico, false);
        nextAsk = millis() + (pico.network().length() ? 300000 : 30000);
    }
    // the title list on the Pico: checked once a few seconds after start (and when a section is opened, ui.cpp)
    // and every 15 s after (one small read: version.txt), so a change made elsewhere shows on an open page
    static uint32_t libNext = 6000;
    if (millis() > libNext && !uiFirstRun() && pico.available() && playState() != PLAY_RUNNING) {
        libNext = millis() + 15000;
        libsyncRequest();
    }
    static uint32_t lastStatus;
    static String lastText;
    static bool copying;                                 // the title list is being copied: faster, the spinner turns
    if (millis() - lastStatus > (copying ? 250u : 500u)) {
        lastStatus = millis();
        String lp = libsyncProgress();
        static unsigned spin;                            // one step an update
        copying = lp.length();
        String t = wifiStatus();
        if (wifiSystemName().length()) t = wifiSystemName() + "   " + t;              // the system (first-run setup)
        if (pico.network().length()) t += String("   Pico WiFi: ") + pico.network();       // as the Pico last reported it
        if (pico.linkUsed().length()) t += String("   Screen to Pico: ") + pico.linkUsed(); // Bluetooth or WiFi, as last used
        if (lp.length()) t = String("|/-\\"[spin++ % 4]) + " " + lp + "   " + t;   // copying the title list
        if (t.length() > FOOTER_CHARS) {                                                     // long network names: shorter labels
            t.replace("Screen WiFi:", "Screen:");
            t.replace("Pico WiFi:", "Pico:");
            t.replace("Screen to Pico:", "Link:");
        }
        if (t != lastText) { lastText = t; uiStatus(t); }
    }
    uploadTick();       // the web launcher's "Add / update title" sends files here
    uiTick();
    delay(1);
}
