#include "picopads.h"

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include "picodisks.h"
#include "play.h"

namespace {
SemaphoreHandle_t lock_;
volatile FetchState state_ = FETCH_IDLE;
PicoPads data_;
Pico *pico_;

void task(void *) {
    std::vector<String> lines;
    String err;
    bool ok = pico_->command("bt list", lines, err);
    pico_->close();                 // free the Pico's single Bluetooth/telnet slot, like every other operation
    padparse::List l;
    if (ok) {
        std::vector<std::string> v;
        for (const String &s : lines) v.push_back(s.c_str());
        l = padparse::parseList(v);
        if (!l.answered) { ok = false; err = "the Pico does not know 'bt list' (older firmware?)"; }
    }
    xSemaphoreTake(lock_, portMAX_DELAY);
    if (ok) {
        data_.list = l;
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

bool picoPadsFetch(Pico &pico) {
    if (!lock_) lock_ = xSemaphoreCreateMutex();
    if (state_ == FETCH_BUSY || playState() == PLAY_RUNNING || picoWifiState() == FETCH_BUSY ||
        picoDisksState() == FETCH_BUSY)
        return false;
    pico_ = &pico;
    state_ = FETCH_BUSY;
    if (xTaskCreatePinnedToCore(task, "padsfetch", 6144, nullptr, 2, nullptr, 0) != pdPASS) {
        state_ = FETCH_FAILED;
        return false;
    }
    return true;
}

FetchState picoPadsState() { return state_; }

PicoPads picoPadsSnapshot() {
    if (!lock_) return PicoPads();
    xSemaphoreTake(lock_, portMAX_DELAY);
    PicoPads copy = data_;
    xSemaphoreGive(lock_);
    return copy;
}
