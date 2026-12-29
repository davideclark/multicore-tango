#include "wifinet.h"

#include <ArduinoJson.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <SD.h>

#include <vector>

#include "catalog.h"
#include "blelink.h"
#include "pico.h"
#include "touch.h"

#if __has_include("secrets.h")
#include "secrets.h"        // optional built-in fallback network (see secrets.h.example)
#endif

extern Pico pico;           // owned by main.cpp; told which address to use on each network

namespace {
struct KnownNet { String ssid, pass, pico; };
std::vector<KnownNet> nets;
String picoDefault, problem;
bool bleOnly;
bool haveConfig;                // wifi.json was read
String sysName, sysHost;        // its "name" and "host" (first-run setup)
String sysBle;                  // its "ble": the Pico this screen belongs to ("" = none yet: adopted on first contact)
// what the Pico last said about itself (wifiNoteIdentity, from a fetch task), applied by wifiTick
portMUX_TYPE idMux = portMUX_INITIALIZER_UNLOCKED;
bool idPending;
char idAddr[18], idName[24], idHost[64];                   // "link": "ble": no WiFi needed
enum State { SCAN, SCANNING, CONNECTING, UP } state = SCAN;
uint32_t since, nextScan;
int cur = -1;

constexpr uint32_t SCAN_RETRY_MS = 8000;        // nothing known in range: look again
constexpr uint32_t JOIN_TIMEOUT_MS = 20000;
constexpr uint32_t SCAN_TIMEOUT_MS = 15000;

// The Pico's network (wifiFollow, from the fetch task), and when a switch to it last failed
portMUX_TYPE followMux = portMUX_INITIALIZER_UNLOCKED;
char picoSsid[33];
String followFailedSsid;
uint32_t followFailedAt;
bool followFailed;
constexpr uint32_t FOLLOW_BACKOFF_MS = 120000;

String wantSsid() {
    char c[33];
    taskENTER_CRITICAL(&followMux);
    memcpy(c, picoSsid, sizeof(c));
    taskEXIT_CRITICAL(&followMux);
    return String(c);
}

bool known(const String &ssid) {
    for (const KnownNet &k : nets) if (k.ssid == ssid) return true;
    return false;
}

// The Pico's network if the screen knows it and a recent switch to it did not fail, else ""
String followTarget() {
    String w = wantSsid();
    if (!w.length() || !known(w)) return "";
    if (followFailed && w == followFailedSsid && millis() - followFailedAt < FOLLOW_BACKOFF_MS) return "";
    return w;
}

void followFailedNow(const String &ssid) {
    followFailedSsid = ssid;
    followFailedAt = millis();
    followFailed = true;
}

String hostFor(const KnownNet &n) { return n.pico.length() ? n.pico : picoDefault; }

void load() {
    nets.clear();
    picoDefault = problem = "";
    bleOnly = false;
    haveConfig = false;
    sysName = sysHost = sysBle = "";
    pico.setLink(LINK_AUTO);
    pico.setBleAddress("");
    size_t len;
    if (char *j = slurp("/launcher/wifi.json", len)) {
        haveConfig = true;
        JsonDocument d;
        DeserializationError e = deserializeJson(d, j, len);
        free(j);
        if (e) {
            problem = String("wifi.json: ") + e.c_str();
        } else {
            picoDefault = d["pico"] | "";
            String link = d["link"] | "auto";               // how to reach the Pico: auto, ble or wifi
            pico.setLink(link == "ble" ? LINK_BLE : link == "wifi" ? LINK_WIFI : LINK_AUTO);
            pico.setBleAddress(d["ble"] | "");               // optional: skips the scan for the Pico
            bleOnly = link == "ble";
            sysName = d["name"] | "";
            sysHost = d["host"] | "";
            sysBle = d["ble"] | "";
            for (JsonObject n : d["networks"].as<JsonArray>()) {
                KnownNet k;
                k.ssid = n["ssid"] | "";
                k.pass = n["password"] | "";
                k.pico = n["pico"] | "";
                if (k.ssid.length()) nets.push_back(k);
            }
            if (nets.empty() && !bleOnly) problem = "wifi.json has no networks";
        }
        return;
    }
#ifdef WIFI_SSID
    nets.push_back({WIFI_SSID, WIFI_PASSWORD, PICO_HOST});      // no file: the built-in network
    picoDefault = PICO_HOST;
#else
    problem = "not set up yet";
#endif
}

// The scan is the library's blocking one (known to work on this hardware), run in a short-lived task so
// the UI never waits for it. scanBest: -2 still running, -1 no known network in range, else its index.
volatile int scanBest = -2;
volatile int scanBestRssi = -1000;

void scanTask(void *) {
    int n = WiFi.scanNetworks(false /*blocking*/, false /*no hidden*/);
    String follow = followTarget();
    int best = -1, rssi = -1000, nKnown = 0, fidx = -1, frssi = -1000;
    for (int i = 0; i < n; i++)
        for (size_t k = 0; k < nets.size(); k++)
            if (nets[k].ssid == WiFi.SSID(i)) {
                nKnown++;
                if (WiFi.RSSI(i) > rssi) { best = k; rssi = WiFi.RSSI(i); }     // the strongest known network
                if (nets[k].ssid == follow && WiFi.RSSI(i) > frssi) { fidx = k; frssi = WiFi.RSSI(i); }
            }
    Serial.printf("wifi: scan result %d (negative = failed): %d network(s), %d of them known%s%s%s\n", n, max(n, 0), nKnown,
                  follow.length() ? ", the Pico's ('" : "", follow.c_str(),
                  !follow.length() ? "" : fidx >= 0 ? "') in range" : "') not in range");
    if (fidx >= 0) { best = fidx; rssi = frssi; }                // the Pico's network beats a stronger one
    else if (follow.length() && n >= 0) followFailedNow(follow);  // out of range: do not leave for it again soon
    WiFi.scanDelete();
    scanBestRssi = rssi;
    scanBest = best;
    vTaskDelete(nullptr);
}
}  // namespace

void identityApply();      // below

void wifiBegin() {
    load();
    Serial.printf("wifi: %u known network(s)%s%s\n", (unsigned)nets.size(), problem.length() ? ", " : "", problem.c_str());
    WiFi.mode(WIFI_STA);
#if PICO_BLE_LINK
    // WiFi power save OFF cannot coexist with Bluetooth: it aborts in the coexistence/power code
    WiFi.setSleep(WIFI_PS_MIN_MODEM);
#else
    WiFi.setSleep(false);               // power save adds latency, as it did on the Pico
#endif
    WiFi.persistent(false);
    WiFi.setAutoReconnect(false);       // wifiTick decides which network to join
    state = SCAN;
    nextScan = millis() + 1000;          // give the radio a moment to start
}

void wifiTick() {
    uint32_t now = millis();
    identityApply();
    switch (state) {
    case SCAN:
        if (nets.empty() || now < nextScan) return;
        scanBest = -2;
        xTaskCreatePinnedToCore(scanTask, "wifiscan", 4096, nullptr, 1, nullptr, 0);
        state = SCANNING;
        since = now;
        break;
    case SCANNING: {
        if (scanBest == -2) return;                     // still scanning (about 3 s)
        int best = scanBest, rssi = scanBestRssi;
        if (best < 0) { state = SCAN; nextScan = now + SCAN_RETRY_MS; return; }
        cur = best;
        Serial.printf("wifi: joining '%s' (%d dBm)\n", nets[cur].ssid.c_str(), rssi);
        WiFi.disconnect();
        WiFi.begin(nets[cur].ssid.c_str(), nets[cur].pass.c_str());
        state = CONNECTING;
        since = now;
        break;
    }
    case CONNECTING:
        if (WiFi.status() == WL_CONNECTED) {
            pico.setHost(hostFor(nets[cur]));
            Serial.printf("wifi: up on '%s', %s, Pico at %s\n", nets[cur].ssid.c_str(),
                          WiFi.localIP().toString().c_str(), hostFor(nets[cur]).c_str());
            state = UP;
        } else if (now - since > JOIN_TIMEOUT_MS) {
            Serial.printf("wifi: could not join '%s'\n", nets[cur].ssid.c_str());
            if (nets[cur].ssid == wantSsid()) followFailedNow(nets[cur].ssid);  // stay with what works for a while
            WiFi.disconnect();
            state = SCAN;
            nextScan = now + 2000;
        }
        break;
    case UP: {
        if (WiFi.status() != WL_CONNECTED) {
            Serial.println("wifi: link lost, looking again");
            state = SCAN;
            nextScan = now + 1000;
            break;
        }
        static uint32_t lastFollowCheck;
        if (now - lastFollowCheck < 1000) break;
        lastFollowCheck = now;
        String f = followTarget();
        if (f.length() && f != nets[cur].ssid) {        // the Pico is on another network the screen knows
            Serial.printf("wifi: the Pico is on '%s': following it\n", f.c_str());
            WiFi.disconnect();
            state = SCAN;
            nextScan = now + 1000;
        }
        break;
    }
    }
}

void wifiFollow(const String &ssid) {
    if (!ssid.length()) return;
    bool changed;
    taskENTER_CRITICAL(&followMux);
    changed = strncmp(picoSsid, ssid.c_str(), sizeof(picoSsid)) != 0;
    if (changed) strlcpy(picoSsid, ssid.c_str(), sizeof(picoSsid));
    taskEXIT_CRITICAL(&followMux);
    if (!changed) return;
    if (known(ssid)) Serial.printf("wifi: the Pico is on '%s'\n", ssid.c_str());   // nets is only written in wifiBegin
    else Serial.printf("wifi: the Pico is on '%s', which is not in wifi.json: the screen cannot follow it\n", ssid.c_str());
}

bool wifiUp() { return state == UP && WiFi.status() == WL_CONNECTED; }

String wifiStatus() {
    // the screen's own WiFi; the Pico's network is added by main.cpp (they can differ: the Pico may be on a hotspot)
    if (nets.empty()) return String("Screen WiFi: ") + (problem.length() ? problem : String("none configured"));
    switch (state) {
    case UP: return String("Screen WiFi: ") + nets[cur].ssid;
    case CONNECTING: return String("Screen WiFi: joining ") + nets[cur].ssid + "...";
    default: return String("Screen WiFi: looking...");
    }
}

void wifiDiagnose() {
    esp_wifi_scan_stop();               // cancel the scan wifiTick may have running, or ours would just report 'in progress'
    delay(200);
    WiFi.scanDelete();
    uint32_t t = millis();
    int n = WiFi.scanNetworks(false /*blocking*/, true /*show hidden*/);
    Serial.printf("wifi diag: mode %d, status %d, blocking scan -> %d in %u ms\n", (int)WiFi.getMode(), (int)WiFi.status(), n, (unsigned)(millis() - t));
    for (int i = 0; i < n; i++)
        Serial.printf("wifi diag:   %-32s %4d dBm  ch %2d  %s\n", WiFi.SSID(i).c_str(), (int)WiFi.RSSI(i), (int)WiFi.channel(i),
                      WiFi.encryptionType(i) == WIFI_AUTH_OPEN ? "open" : "secured");
    WiFi.scanDelete();
}

bool wifiHasConfig() { return haveConfig; }
String wifiSystemName() { return sysName; }
String wifiSystemHost() { return sysHost; }

// wifi.json from a document: a temporary file, renamed (the old one becomes wifi.json.bak), read back
bool writeConfig(JsonDocument &d, String &err) {
    const char *path = "/launcher/wifi.json", *tmp = "/launcher/wifi.json.tmp";
    String out;
    serializeJsonPretty(d, out);
    {
        TouchBusGuard g;
        File f = SD.open(tmp, FILE_WRITE);
        if (!f) { err = "cannot write to the card"; return false; }
        bool ok = f.print(out) == out.length();
        f.close();
        if (!ok) { SD.remove(tmp); err = "card full?"; return false; }
        if (SD.exists(path)) { SD.remove("/launcher/wifi.json.bak"); SD.rename(path, "/launcher/wifi.json.bak"); }
        if (!SD.rename(tmp, path)) { err = "cannot rename the new wifi.json"; return false; }
    }
    size_t len;
    char *back = slurp(path, len);              // read back what is on the card
    bool same = back && len == out.length() && memcmp(back, out.c_str(), len) == 0;
    free(back);
    if (!same) { err = "wifi.json did not read back the same"; return false; }
    return true;
}

// The Pico's answer to `name` (wifiNoteIdentity), on the loop's thread. A screen with no "ble" (a wifi.json from before
// first-run setup) adopts the Pico that answered over Bluetooth; one with a "ble" only takes a new name from that same
// Pico (or over telnet, from the Pico at its own address). Never another system's Pico.
void identityApply() {
    char a[18], n[24], h[64];
    taskENTER_CRITICAL(&idMux);
    bool p = idPending;
    idPending = false;
    memcpy(a, idAddr, sizeof a); memcpy(n, idName, sizeof n); memcpy(h, idHost, sizeof h);
    taskEXIT_CRITICAL(&idMux);
    if (!p || !haveConfig) return;
    String addr = a, name = n, host = h;
    if (name == "(none)") name = "";
    if (host == "amiga-pico") host = "";                      // unnamed: the upload name stays amiga-screen-*
    if (addr.length() && sysBle.length() && !addr.equalsIgnoreCase(sysBle)) return;   // not this screen's Pico
    String ble = sysBle.length() ? sysBle : addr;
    if (ble == sysBle && name == sysName && host == sysHost) return;                   // nothing new
    size_t len;
    JsonDocument d;
    char *j = slurp("/launcher/wifi.json", len);
    if (!j) return;
    DeserializationError e = deserializeJson(d, j, len);
    free(j);
    if (e) return;
    if (ble.length()) d["ble"] = ble;
    d["name"] = name;
    d["host"] = host;
    String err;
    if (!writeConfig(d, err)) { Serial.printf("wifi: could not note the system in wifi.json: %s\n", err.c_str()); return; }
    Serial.printf("wifi: %s '%s' (%s), host %s\n", sysBle.length() ? "this system is now" : "adopted the Pico of",
                  name.c_str(), ble.c_str(), host.length() ? host.c_str() : "amiga-pico");
    if (!sysBle.length() && ble.length()) pico.setBleAddress(ble);
    sysBle = ble; sysName = name; sysHost = host;
}

bool wifiSaveSetup(const WifiSetup &s, String &err) {
    const char *path = "/launcher/wifi.json";
    JsonDocument d;
    size_t len;
    if (char *j = slurp(path, len)) {           // switching system: keep the networks the screen already knows
        JsonDocument old;
        if (!deserializeJson(old, j, len)) d["networks"] = old["networks"];
        free(j);
    }
    d["link"] = "auto";
    d["ble"] = s.ble;
    d["name"] = s.name;
    d["host"] = s.host;
    if (s.pico.length()) d["pico"] = s.pico;
    if (!d["networks"].is<JsonArray>()) d["networks"].to<JsonArray>();
    JsonArray nets_ = d["networks"].as<JsonArray>();
    if (s.ssid.length()) {
        bool found = false;
        for (JsonObject n : nets_)
            if (s.ssid == (const char *)(n["ssid"] | "")) { n["password"] = s.pass; found = true; }
        if (!found) {
            JsonObject n = nets_.add<JsonObject>();
            n["ssid"] = s.ssid;
            n["password"] = s.pass;
        }
    }
    if (!writeConfig(d, err)) return false;
    Serial.printf("wifi: wrote wifi.json for '%s' (%s), %u network(s)\n", s.name.c_str(), s.ble.c_str(),
                  (unsigned)nets_.size());
    WiFi.disconnect();
    wifiBegin();                                // use it now
    return true;
}

void wifiNoteIdentity(const String &bleAddr, const String &name, const String &host) {
    taskENTER_CRITICAL(&idMux);
    strlcpy(idAddr, bleAddr.c_str(), sizeof idAddr);
    strlcpy(idName, name.c_str(), sizeof idName);
    strlcpy(idHost, host.c_str(), sizeof idHost);
    idPending = true;
    taskEXIT_CRITICAL(&idMux);
}

String wifiSystemBle() { return sysBle; }
