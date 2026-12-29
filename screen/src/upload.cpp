#include "upload.h"

#include <ESPmDNS.h>
#include <SD.h>
#include <WebServer.h>
#include <esp_rom_crc.h>

#include "touch.h"
#include "ui.h"
#include "wifinet.h"

#if __has_include("upload_key.h")
#include "upload_key.h"
#endif

// The name the web launcher pushes to: <host>-screen-c (capacitive) / -r (resistive), host = the system's hostname from
// wifi.json (first-run setup); amiga-screen-* for an unnamed system or an older wifi.json.
#if defined(BOARD_JC3248W535)
static const char *SUFFIX = "-screen-c";
#else
static const char *SUFFIX = "-screen-r";
#endif
static String NAME;
static String uploadName() { String h = wifiSystemHost(); return (h.length() ? h : String("amiga")) + SUFFIX; }

#ifdef UPLOAD_KEY
namespace {
WebServer srv(80);
bool started;

// what the PUT being received writes to
File upFile;
String upPath, upTmp;
bool upAt, upOk;
size_t upTotal;

bool keyOk() { return srv.header("X-Key") == UPLOAD_KEY; }

// A PUT's path and offset come as headers (X-Path, X-Offset): for a raw body the Arduino WebServer never parses the URL's
// ?path=&offset= (Parsing.cpp skips _parseArguments in the raw branch), so every file was refused, "path not allowed"
// (2026-11-08). The URL arguments are still read where they exist (GET /sum, POST /reload) and as a fall-back.
bool hasPath() { return srv.hasHeader("X-Path") || srv.hasArg("path"); }
String pathArg() { return srv.hasHeader("X-Path") ? srv.header("X-Path") : srv.arg("path"); }
bool hasOffset() { return srv.hasHeader("X-Offset") || srv.hasArg("offset"); }
long offsetArg() { return (srv.hasHeader("X-Offset") ? srv.header("X-Offset") : srv.arg("offset")).toInt(); }

void reply(int code, const String &msg) { srv.send(code, "text/plain", msg + "\n"); }

// Only what tools/build_esp32_card.py writes: letters, digits, . _ - and /, no "..", nothing of this screen's own.
bool pathOk(const String &p) {
    if (p.length() == 0 || p.length() > 100 || p[0] == '/' || p.indexOf("..") >= 0 || p.indexOf("//") >= 0) return false;
    for (size_t i = 0; i < p.length(); i++)
        if (!(isalnum((unsigned char)p[i]) || strchr("._-/", p[i]))) return false;
    return p != "wifi.json" && p != "overrides.json";
}

void makeDirs(const String &full) {
    for (int at = String("/launcher/").length(); (at = full.indexOf('/', at)) >= 0; at++) SD.mkdir(full.substring(0, at));
}

// the body arrives in pieces (WebServer's raw upload), straight to the card
void fileBody() {
    HTTPRaw &raw = srv.raw();
    TouchBusGuard g;
    if (raw.status == RAW_START) {
        upOk = keyOk() && hasPath() && pathOk(pathArg());
        upTotal = 0;
        if (!upOk) return;
        upPath = String("/launcher/") + pathArg();
        upTmp = upPath + ".up";
        upAt = hasOffset();
        makeDirs(upPath);
        if (upAt) {
            long offset = offsetArg();
            upFile = SD.open(upPath, SD.exists(upPath) ? "r+" : "w+");
            upOk = (bool)upFile;
            if (upOk && (long)upFile.size() < offset) {  // grow with zeros (blank icons) up to the offset
                upFile.seek(upFile.size());
                static const uint8_t zeros[512] = {};
                for (long have = upFile.size(); upOk && have < offset; have += min(512L, offset - have))
                    upOk = upFile.write(zeros, min(512L, offset - have)) == (size_t)min(512L, offset - have);
            }
            upOk = upOk && upFile.seek(offset);
        } else {
            upFile = SD.open(upTmp, FILE_WRITE);
            upOk = (bool)upFile;
        }
    } else if (raw.status == RAW_WRITE) {
        if (upOk) upOk = upFile.write(raw.buf, raw.currentSize) == raw.currentSize;
        upTotal += raw.currentSize;
    } else if (raw.status == RAW_END || raw.status == RAW_ABORTED) {
        if (upFile) upFile.close();
        if (raw.status == RAW_ABORTED) upOk = false;
        if (upOk && !upAt) {  // the new file replaces the old one only once it is complete
            SD.remove(upPath);
            upOk = SD.rename(upTmp, upPath);
        }
        if (!upOk && !upAt) SD.remove(upTmp);
    }
}

void fileDone() {
    if (!keyOk()) return reply(403, "wrong key");
    if (!hasPath() || !pathOk(pathArg())) return reply(400, "path not allowed");
    if (!upOk) return reply(500, "write failed");
    Serial.printf("upload: %s: %u bytes%s\n", pathArg().c_str(), (unsigned)upTotal, upAt ? " (in place)" : "");
    reply(200, String("OK ") + upTotal);
}

void sum() {
    if (!keyOk()) return reply(403, "wrong key");
    String p = srv.arg("path");
    if (!pathOk(p) && p != "overrides.json") return reply(400, "path not allowed");
    TouchBusGuard g;
    File f = SD.open(String("/launcher/") + p, FILE_READ);
    if (!f) return reply(404, "no such file");
    static uint8_t buf[4096];
    uint32_t crc = 0;
    size_t size = 0, n;
    while ((n = f.read(buf, sizeof buf)) > 0) {
        crc = esp_rom_crc32_le(crc, buf, n);
        size += n;
    }
    f.close();
    char msg[32];
    snprintf(msg, sizeof msg, "%u %08lx", (unsigned)size, (unsigned long)crc);
    reply(200, msg);
}

// a file of the launcher's, read back (checking what the screen made of the title list: libsync.cpp)
void getFile() {
    if (!keyOk()) return reply(403, "wrong key");
    String p = srv.arg("path");
    if (!pathOk(p) && p != "overrides.json") return reply(400, "path not allowed");
    TouchBusGuard g;
    File f = SD.open(String("/launcher/") + p, FILE_READ);
    if (!f) return reply(404, "no such file");
    srv.streamFile(f, "application/octet-stream");
    f.close();
}

void reload() {
    if (!keyOk()) return reply(403, "wrong key");
    if (!uiReloadSection(srv.arg("section").c_str())) return reply(404, "no such section");
    Serial.printf("upload: reloaded %s\n", srv.arg("section").c_str());
    reply(200, "OK");
}

void info() {
    srv.send(200, "application/json", String("{\"screen\":\"") + NAME + "\",\"name\":\"" + NAME + "\",\"system\":\"" +
                                          wifiSystemName() + "\",\"uploads\":true}");
}
}  // namespace

void uploadTick() {
    if (!started) {
        if (!wifiUp()) return;
        static const char *headers[] = {"X-Key", "X-Path", "X-Offset"};
        srv.collectHeaders(headers, 3);
        srv.on("/file", HTTP_PUT, fileDone, fileBody);
        srv.on("/sum", HTTP_GET, sum);
        srv.on("/file", HTTP_GET, getFile);
        srv.on("/reload", HTTP_POST, reload);
        srv.on("/info", HTTP_GET, info);
        srv.begin();
        NAME = uploadName();
        if (MDNS.begin(NAME.c_str())) MDNS.addService("http", "tcp", 80);
        Serial.printf("upload: listening on port 80 as %s.local\n", NAME.c_str());
        started = true;
    } else if (wifiUp() && uploadName() != NAME) {    // first-run setup named the system after the server started
        NAME = uploadName();
        MDNS.end();
        if (MDNS.begin(NAME.c_str())) MDNS.addService("http", "tcp", 80);
        Serial.printf("upload: now %s.local\n", NAME.c_str());
    }
    srv.handleClient();
}
#else
void uploadTick() {
    static bool said;
    if (!said) { Serial.println("upload: built without upload_key.h: uploads are off"); said = true; }
}
#endif
