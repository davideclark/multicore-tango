// WiFi for the screen: the known networks and the Pico's address come from
// /launcher/wifi.json on the SD card (plain text, edit it by hand), not from the firmware.
//
//   {
//     "pico": "192.168.1.126",                       default address of the Pico
//     "networks": [
//       { "ssid": "home",  "password": "secret" },
//       { "ssid": "work",  "password": "secret", "pico": "10.0.0.42" }   its own Pico address
//     ]
//   }
//
// The screen scans, joins the strongest known network in range, and rescans and rejoins
// whenever the link drops. It follows the Pico: once the Pico reports its network (wifiFollow),
// that network beats a stronger one, so the telnet fall-back can reach the Pico. The Pico's address differs per network (it gets its own DHCP
// lease), hence the optional "pico" per network. Without a wifi.json it falls back to the
// network compiled in from secrets.h, if that file exists.
#pragma once
#include <Arduino.h>

void wifiBegin();           // read the config and start looking; does not block
void wifiTick();            // call from loop(): joins, rejoins and rescans as needed
bool wifiUp();
// The network the Pico reports it is on (wifi status; any task). If the screen knows it and is on
// another network it switches; a failed switch, or the network out of range, waits 2 minutes.
void wifiFollow(const String &ssid);
String wifiStatus();        // the screen's own WiFi for the footer, e.g. "Screen WiFi: home"
void wifiDiagnose();        // serial diagnostic: a blocking scan that prints every network seen, and the WiFi state

// First-run setup (docs/first-run-setup-design-2026-11-18.md): with no /launcher/wifi.json the screen shows its setup
// pages, which write the file. Its system part: "ble" (the Pico's Bluetooth address), "name" (the system's name),
// "host" (the Pico's hostname: the upload name is <host>-screen-c / -r).
bool wifiHasConfig();           // /launcher/wifi.json was there (at start or after wifiSaveSetup)
String wifiSystemName();        // "" = none (an older wifi.json, written by hand)
String wifiSystemHost();        // "" = none
String wifiSystemBle();         // the Pico this screen belongs to, "" = none yet
// What the Pico said to `name` (any task): bleAddr = the Pico that answered over Bluetooth, "" over telnet. A screen
// with no "ble" adopts that Pico; any screen follows a new name of its own Pico. Written to wifi.json by wifiTick.
void wifiNoteIdentity(const String &bleAddr, const String &name, const String &host);
struct WifiSetup {
    String ble, name, host, pico;   // pico: the Pico's IP for the telnet fall-back, "" if not known
    String ssid, pass;              // the screen's own network, "" = skipped
};
// Write wifi.json (a temporary file, then renamed, then read back), keeping the networks of an existing one, and
// start using it. False with the reason in err.
bool wifiSaveSetup(const WifiSetup &s, String &err);
