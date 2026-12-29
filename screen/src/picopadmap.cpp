#include "picopadmap.h"

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include "play.h"

namespace {
SemaphoreHandle_t lock_;
volatile FetchState state_ = FETCH_IDLE;
PicoPadmap data_;
String title_, edit_;
Pico *pico_;

void task(void *) {
    std::vector<String> lines;
    String err;
    bool ok = true;
    if (edit_.length()) {
        ok = pico_->command(edit_, lines, err);
        for (const String &l : lines)
            if (l.startsWith("ERROR")) { ok = false; err = l; }
    }
    PicoPadmap next;
    next.title = title_;
    if (ok && pico_->command("padmap show " + title_, lines, err)) {
        for (const String &l : lines) {
            // before ble2b35 "unknown command"; ble2b35 answers `padmap show` with its usage
            if (l.indexOf("unknown command") >= 0 || l.startsWith("usage")) next.supported = false;
            else if (l.startsWith("ERROR")) { ok = false; err = l; }
            else if (l.startsWith("padmap: ")) next.live = l.endsWith("(live)");
            else if (l.length() > 3 && (l[0] == '1' || l[0] == '2') && l[1] == '.') {
                int eq = l.indexOf('=');
                if (eq > 2) next.map[l[0] - '1'].push_back({l.substring(2, eq), l.substring(eq + 1)});
            }
        }
        next.have = ok;
        // the left stick's own inputs: only when the Pico's usage (any unknown subcommand) lists them (ble2b38+)
        if (ok && next.supported && pico_->command("padmap help", lines, err))
            for (const String &l : lines)
                if (l.indexOf("inputs") >= 0 && (l + " ").indexOf(" lup ") >= 0) next.stick = true;
    } else ok = false;
    pico_->close();                 // free the Pico's single Bluetooth/telnet slot, like every other operation
    xSemaphoreTake(lock_, portMAX_DELAY);
    if (ok) data_ = next;
    else {
        if (data_.title != title_) { data_ = PicoPadmap(); data_.title = title_; }
        data_.error = err.length() ? err : String("the Pico did not answer");
    }
    state_ = ok ? FETCH_DONE : FETCH_FAILED;
    xSemaphoreGive(lock_);
    vTaskDelete(nullptr);
}
}  // namespace

bool picoPadmapFetch(Pico &pico, const String &title, const String &edit) {
    if (!lock_) lock_ = xSemaphoreCreateMutex();
    if (state_ == FETCH_BUSY || playState() == PLAY_RUNNING) return false;
    pico_ = &pico;
    title_ = title;
    edit_ = edit;
    state_ = FETCH_BUSY;
    if (xTaskCreatePinnedToCore(task, "padmapfetch", 6144, nullptr, 2, nullptr, 0) != pdPASS) {
        state_ = FETCH_FAILED;
        return false;
    }
    return true;
}

FetchState picoPadmapState() { return state_; }

PicoPadmap picoPadmapSnapshot() {
    if (!lock_) return PicoPadmap();
    xSemaphoreTake(lock_, portMAX_DELAY);
    PicoPadmap copy = data_;
    xSemaphoreGive(lock_);
    return copy;
}
