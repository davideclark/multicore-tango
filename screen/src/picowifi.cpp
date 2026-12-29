#include "picowifi.h"
#include "picodisks.h"

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include "blelink.h"
#include "play.h"
#include "wifinet.h"

namespace {
SemaphoreHandle_t lock_;
volatile FetchState state_ = FETCH_IDLE;
volatile bool scanning_ = false;
PicoWifi data_;
Pico *pico_;
bool wantScan_;

std::vector<std::string> toStd(const std::vector<String> &lines) {
    std::vector<std::string> out;
    for (const String &l : lines) out.push_back(l.c_str());
    return out;
}

void task(void *) {
    std::vector<String> lines;
    String err;
    PicoWifi next;
    bool ok = true;

    // who the Pico is (`name`; older firmware: unknown command, ignored): adopt it, or follow its new name
    if (pico_->command("name", lines, err)) {
        String nm, host;
        for (const String &l : lines) {
            if (l.startsWith("name: ")) nm = l.substring(6);
            else if (l.startsWith("host: ")) host = l.substring(6);
        }
        if (host.length()) wifiNoteIdentity(pico_->linkUsed() == "Bluetooth" ? bleLink.address() : String(), nm, host);
    } else ok = false;

    if (ok && pico_->command("wifi status", lines, err)) {
        next.status = wifiparse::parseStatus(toStd(lines));
        next.haveStatus = next.status.known;
    } else ok = false;

    if (ok && pico_->command("wifi list", lines, err)) {
        next.saved = wifiparse::parseList(toStd(lines));
        next.haveSaved = true;
    } else ok = false;

    if (ok && wantScan_) {
        if (pico_->command("wifi scan", lines, err, 20000)) {
            next.found = wifiparse::parseScan(toStd(lines));
            next.haveScan = true;
        } else ok = false;
    }
    pico_->close();                 // free the Pico's single Bluetooth/telnet slot, like every other operation
    // the screen's own WiFi follows the Pico's network when it knows it
    if (next.haveStatus && next.status.connected && !next.status.ssid.empty()) wifiFollow(String(next.status.ssid.c_str()));

    xSemaphoreTake(lock_, portMAX_DELAY);
    if (ok) {
        // keep the scan of an earlier fetch when this one did not ask for one
        if (!next.haveScan && data_.haveScan) { next.found = data_.found; next.haveScan = true; }
        data_ = next;
        data_.error = "";
    } else {
        data_.error = err.length() ? err : String("the Pico did not answer");
    }
    scanning_ = false;
    state_ = ok ? FETCH_DONE : FETCH_FAILED;
    xSemaphoreGive(lock_);
    vTaskDelete(nullptr);
}
}  // namespace

bool picoWifiFetch(Pico &pico, bool scan) {
    if (!lock_) lock_ = xSemaphoreCreateMutex();
    if (state_ == FETCH_BUSY || playState() == PLAY_RUNNING || picoDisksState() == FETCH_BUSY) return false;
    pico_ = &pico;
    wantScan_ = scan;
    scanning_ = scan;
    state_ = FETCH_BUSY;
    if (xTaskCreatePinnedToCore(task, "wififetch", 8192, nullptr, 2, nullptr, 0) != pdPASS) {
        state_ = FETCH_FAILED;
        scanning_ = false;
        return false;
    }
    return true;
}

FetchState picoWifiState() { return state_; }

bool picoWifiScanning() { return scanning_; }

PicoWifi picoWifiSnapshot() {
    if (!lock_) return PicoWifi();
    xSemaphoreTake(lock_, portMAX_DELAY);
    PicoWifi copy = data_;
    xSemaphoreGive(lock_);
    return copy;
}
