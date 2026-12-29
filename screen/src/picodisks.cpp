#include "picodisks.h"

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include "picopads.h"
#include "play.h"

namespace {
SemaphoreHandle_t lock_;
volatile FetchState state_ = FETCH_IDLE;
PicoDisks data_;
Pico *pico_;

std::vector<std::string> toStd(const std::vector<String> &lines) {
    std::vector<std::string> v;
    for (const String &s : lines) v.push_back(s.c_str());
    return v;
}

void task(void *) {
    std::vector<String> lines;
    String err;
    diskparse::Listing l;
    diskparse::Drives d;
    int wp = -1, nd = -1;
    bool ok = pico_->command((String("ls ") + diskparse::SAVED_DIR).c_str(), lines, err);
    if (ok) {
        l = diskparse::parseLs(toStd(lines));
        if (!l.answered) {
            ok = false;
            err = lines.empty() ? String("no reply") : lines.back();  // an older Pico: "ERROR: unknown command"
        }
    }
    if (ok) {
        if (pico_->command("drives", lines, err)) {
            d = diskparse::parseDrives(toStd(lines));
            if (!d.answered) { ok = false; err = "the Pico does not know 'drives' (older firmware?)"; }
        } else ok = false;
    }
    if (ok && pico_->command("set", lines, err))  // a bare `set` lists the options: "... P=1 ..."
        for (const String &s : lines)
            for (int at = s.indexOf("P="); at >= 0; at = s.indexOf("P=", at + 2))
                if ((at == 0 || s[at - 1] == ' ') && at + 2 < (int)s.length()) wp = s[at + 2] == '0' ? 0 : 1;
    if (ok)
        for (const String &s : lines)
            for (int at = s.indexOf("D="); at >= 0; at = s.indexOf("D=", at + 2))
                if ((at == 0 || s[at - 1] == ' ') && at + 2 < (int)s.length() && isDigit(s[at + 2])) nd = s[at + 2] - '0' + 1;
    pico_->close();                 // free the Pico's single Bluetooth/telnet slot, like every other operation
    xSemaphoreTake(lock_, portMAX_DELAY);
    if (ok) {
        data_.list = l;
        data_.drives = d;
        data_.writeProtect = wp;
        data_.driveCount = nd;
        data_.have = true;
        data_.error = "";
    } else {
        data_.error = err.length() ? err : String("the Pico did not answer");
    }
    state_ = ok ? FETCH_DONE : FETCH_FAILED;
    xSemaphoreGive(lock_);
    vTaskDelete(nullptr);
}
}  // namespace

namespace {
volatile FetchState uState_ = FETCH_IDLE;
PicoWhdDone uData_;
String uAdf_;

void whdDoneTask(void *) {
    std::vector<String> lines;
    String err;
    PicoWhdDone next;
    next.adf = uAdf_;
    bool ok = pico_->command((String("whddone \"") + uAdf_ + "\"").c_str(), lines, err);
    if (ok)
        for (const String &l : lines) {
            if (l == "whddone: done") next.state = 1;
            else if (l == "whddone: not done") next.state = 0;
        }
    pico_->close();
    xSemaphoreTake(lock_, portMAX_DELAY);
    uData_ = next;
    uState_ = ok ? FETCH_DONE : FETCH_FAILED;
    xSemaphoreGive(lock_);
    vTaskDelete(nullptr);
}
}  // namespace

bool picoWhdDoneFetch(Pico &pico, const String &adf) {
    if (!lock_) lock_ = xSemaphoreCreateMutex();
    if (uState_ == FETCH_BUSY || state_ == FETCH_BUSY || playState() == PLAY_RUNNING || picoWifiState() == FETCH_BUSY ||
        picoPadsState() == FETCH_BUSY)
        return false;
    pico_ = &pico;
    uAdf_ = adf;
    uState_ = FETCH_BUSY;
    if (xTaskCreatePinnedToCore(whdDoneTask, "whddone", 4096, nullptr, 2, nullptr, 0) != pdPASS) {
        uState_ = FETCH_FAILED;
        return false;
    }
    return true;
}

FetchState picoWhdDoneState() { return uState_; }

PicoWhdDone picoWhdDoneSnapshot() {
    if (!lock_) return PicoWhdDone();
    xSemaphoreTake(lock_, portMAX_DELAY);
    PicoWhdDone copy = uData_;
    xSemaphoreGive(lock_);
    return copy;
}

bool picoDisksFetch(Pico &pico) {
    if (!lock_) lock_ = xSemaphoreCreateMutex();
    if (state_ == FETCH_BUSY || uState_ == FETCH_BUSY || playState() == PLAY_RUNNING || picoWifiState() == FETCH_BUSY ||
        picoPadsState() == FETCH_BUSY)
        return false;
    pico_ = &pico;
    state_ = FETCH_BUSY;
    if (xTaskCreatePinnedToCore(task, "diskfetch", 6144, nullptr, 2, nullptr, 0) != pdPASS) {
        state_ = FETCH_FAILED;
        return false;
    }
    return true;
}

FetchState picoDisksState() { return state_; }

PicoDisks picoDisksSnapshot() {
    if (!lock_) return PicoDisks();
    xSemaphoreTake(lock_, portMAX_DELAY);
    PicoDisks copy = data_;
    xSemaphoreGive(lock_);
    return copy;
}
