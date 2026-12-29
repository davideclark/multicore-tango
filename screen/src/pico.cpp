#include "pico.h"

#include "blelink.h"
#include "machines.h"
#include "wifiparse.h"

namespace {
constexpr uint32_t BLE_RETRY_AFTER_MS = 60000;      // in auto mode, after a failed connect use telnet for a while
constexpr int BLE_CONNECT_TRIES = 3;                // connects that fail before anything is sent, then telnet

// Drop IAC option negotiation (IAC verb option) and carriage returns.
void stripTelnet(const String &raw, String &out) {
    out = "";
    for (size_t i = 0; i < raw.length();) {
        uint8_t c = raw[i];
        if (c == 255) { i += 3; continue; }
        if (c != '\r') out += (char)c;
        i++;
    }
}

// The reply is the text before the prompt; the prompt is "> " at the start of a line. Several commands in one message
// (joined with "\r") are answered with a prompt each: everything before the last of them.
bool findPrompt(const String &raw, String &text, int prompts = 1) {
    String t;
    stripTelnet(raw, t);
    int at = t.startsWith("> ") ? 0 : t.indexOf("\n> ");
    while (at >= 0 && --prompts > 0) at = t.indexOf("\n> ", at + 1);
    if (at < 0) return false;
    text = t.substring(0, at);
    return true;
}

// Our own echo: the command as sent, alone on its line. Only a whole-word match counts: the reply to `name` is
// "name: <system name>", which a plain prefix test cut down to ": <system name>" (2026-11-18).
bool isEcho(const String &l, const String &line) {
    return line.length() && l.startsWith(line) && (l.length() == line.length() || isspace((unsigned char)l[line.length()]));
}

// Split a reply into lines without our own echo and empty lines.
void splitReply(const String &line, const String &text, std::vector<String> &lines) {
    int start = 0;
    while (start <= (int)text.length()) {
        int nl = text.indexOf('\n', start);
        String l = nl < 0 ? text.substring(start) : text.substring(start, nl);
        if (isEcho(l, line)) l = l.substring(line.length());     // our own echo
        l.trim();
        if (l.length()) lines.push_back(l);
        if (nl < 0) break;
        start = nl + 1;
    }
}
}  // namespace

void Pico::drain() {
    while (sock_.available()) sock_.read();
}

bool Pico::readUntilPrompt(uint32_t timeoutMs, String &text, String &err, int prompts) {
    String raw;
    uint32_t end = millis() + timeoutMs;
    while ((int32_t)(end - millis()) > 0) {
        if (!sock_.connected() && !sock_.available()) { err = "Pico hung up - its telnet may be stuck, try power-cycling the Pico"; return false; }
        while (sock_.available()) raw += (char)sock_.read();
        if (findPrompt(raw, text, prompts)) return true;
        delay(5);
    }
    err = "Pico did not answer - try power-cycling the Pico";
    return false;
}

bool Pico::readUntilPromptBle(uint32_t timeoutMs, String &text, String &err, const String &echo, const LineFn &onLine) {
    String raw;
    int emitted = 0;                // characters of the reply already passed to onLine
    uint32_t end = millis() + timeoutMs;
    while ((int32_t)(end - millis()) > 0) {
        bleLink.take(raw);
        bool done = findPrompt(raw, text, rules::groupSize(echo.c_str()));
        if (onLine) {               // the complete lines so far, cut and cleaned as splitReply() does
            String t;
            if (done) t = text + "\n";
            else stripTelnet(raw, t);
            int nl;
            while ((nl = t.indexOf('\n', emitted)) >= 0) {
                String l = t.substring(emitted, nl);
                emitted = nl + 1;
                if (isEcho(l, echo)) l = l.substring(echo.length());
                l.trim();
                if (l.length()) onLine(l);
            }
        }
        if (done) return true;
        if (!bleLink.connected()) { err = "the Bluetooth link to the Pico dropped"; return false; }
        delay(5);
    }
    err = "Pico did not answer over Bluetooth - try power-cycling the Pico";
    return false;
}

bool Pico::connect(String &err) {
    sock_.stop();
    // the address the Pico last reported over Bluetooth beats the one in wifi.json, which goes stale when the
    // Pico gets another DHCP lease (a new board, another network)
    const String &host = learned_.length() ? learned_ : host_;
    if (!host.length()) { err = "no Pico address (set it in /launcher/wifi.json)"; return false; }
    if (!sock_.connect(host.c_str(), port_, 5000)) { err = "cannot reach the Pico at " + host + " (is it on, and is the PC launcher closed?)"; return false; }
    sock_.setNoDelay(true);
    String banner;
    if (!readUntilPrompt(5000, banner, err)) return false;
    // no console messages in this session's replies (Pico ble2b56+; an older one says "unknown command")
    sock_.print("quiet\r\n");
    return readUntilPrompt(5000, banner, err);
}

void Pico::begin() {
    if (!mu_) mu_ = xSemaphoreCreateRecursiveMutex();
}

void Pico::lock() {
    begin();                        // normally done in setup(), before any task can send
    xSemaphoreTakeRecursive(mu_, portMAX_DELAY);
}

void Pico::close() {
    lock();
    sock_.stop();
    bleLink.disconnect();
    unlock();
}

bool Pico::commandBle(const String &line, std::vector<String> &lines, String &err, Sent &sent, uint32_t timeoutMs,
                      const LineFn &onLine) {
    sent = NOT_SENT;
    if (!bleLink.connected()) {
        if (!bleLink.connect(bleWant_, err)) return false;      // nothing sent: the caller may use telnet
        String banner;
        if (!readUntilPromptBle(3000, banner, err)) { bleLink.disconnect(); return false; }
        Serial.printf("ble: connected to %s (scan %u ms, connect %u ms, discover %u ms)\n", bleLink.address().c_str(),
                      (unsigned)bleLink.scanMs(), (unsigned)bleLink.connectMs(), (unsigned)bleLink.discoverMs());
    }
    String stale;
    bleLink.take(stale);                                        // anything left from before
    if (!bleLink.write(line + "\r\n")) { err = "send over Bluetooth failed"; return false; }
    sent = SENT;                                                // from here on the command may have run
    String text;
    if (!readUntilPromptBle(timeoutMs, text, err, line, onLine)) { bleLink.disconnect(); return false; }
    splitReply(line, text, lines);
    lastUse_ = millis();
    return true;
}

bool Pico::commandTelnet(const String &line, std::vector<String> &lines, String &err, uint32_t timeoutMs) {
    // The Pico drops a session that has been idle for ~13 s, and a write into a closed socket
    // looks like it worked. Nothing is sent yet, so reconnecting here is safe.
    if (sock_.connected() && millis() - lastUse_ > 5000) sock_.stop();
    for (int attempt = 1; attempt <= 2; attempt++) {
        // Only a session that was dead *before* anything was sent is retried.
        if (!sock_.connected() && !connect(err)) {
            sock_.stop();
            if (attempt == 2) return false;
            continue;
        }
        drain();
        if (sock_.print(line + "\r\n") == 0) {
            sock_.stop();
            if (attempt == 2) { err = "send failed"; return false; }
            continue;
        }
        String text;
        if (!readUntilPrompt(timeoutMs, text, err, rules::groupSize(line.c_str()))) { sock_.stop(); return false; }
        splitReply(line, text, lines);
        lastUse_ = millis();
        return true;
    }
    return false;
}

bool Pico::command(const String &line, std::vector<String> &lines, String &err, uint32_t timeoutMs, const LineFn &onLine) {
    lock();
    lines.clear();
    String no = machinesRefuse(line);       // not for the machine that runs: nothing is sent
    if (no.length()) { err = no; unlock(); return false; }
    bool ok = commandLocked(line, lines, err, timeoutMs, onLine);
    unlock();
    return ok;
}

bool Pico::commandLocked(const String &line, std::vector<String> &lines, String &err, uint32_t timeoutMs, const LineFn &onLine) {
    lines.clear();
    bool tryBle = link_ == LINK_BLE ||
                  (link_ == LINK_AUTO && (bleFailedAt_ == 0 || millis() - bleFailedAt_ > BLE_RETRY_AFTER_MS || bleLink.connected()));
    if (tryBle) {
        Sent sent;
        // A connect that fails before anything was sent is tried again: one such refusal, seconds after a good
        // session, sent the command to telnet and a stale address (2026-11-04).
        for (int attempt = 1; attempt <= BLE_CONNECT_TRIES; attempt++) {
            if (commandBle(line, lines, err, sent, timeoutMs, onLine)) {
                used_ = "Bluetooth";
                bleFailedAt_ = 0;
                learnAddress(line, lines);
                return true;
            }
            if (sent == SENT) return false;                     // it may have run: never resent
            if (attempt < BLE_CONNECT_TRIES) {
                Serial.printf("ble: %s - trying again\n", err.c_str());
                delay(500);
            }
        }
        if (link_ == LINK_BLE) return false;                    // Bluetooth was demanded
        bleFailedAt_ = millis();
        Serial.printf("ble: %s - using telnet\n", err.c_str());
        err = "";
    }
    bool ok = commandTelnet(line, lines, err, timeoutMs);
    if (ok) { used_ = "WiFi"; learnAddress(line, lines); }
    return ok;
}

void Pico::learnAddress(const String &line, const std::vector<String> &lines) {
    // "wifi status" says it, and "wifi connect"/"join" end with the same "connected: ..." line
    if (!line.startsWith("wifi status") && !line.startsWith("wifi connect") && !line.startsWith("wifi join")) return;
    std::vector<std::string> l;
    for (const String &s : lines) l.push_back(s.c_str());
    wifiparse::Status st = wifiparse::parseStatus(l);
    if (!st.known) return;
    strlcpy(network_, st.connected ? st.ssid.c_str() : "no WiFi", sizeof(network_));
    String ip = st.connected ? String(st.ip.c_str()) : String();
    if (ip.length() && ip != learned_) {
        Serial.printf("pico: reports its address as %s (telnet fall-back)\n", ip.c_str());
        learned_ = ip;
        sock_.stop();
    }
}
