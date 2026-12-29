#include "touch.h"

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include "board.h"

namespace {
SemaphoreHandle_t bus_;
QueueHandle_t queue_;
volatile bool paused_ = false;

void sampleTask(void *) {
    bool lastDown = false;
    int lx = -1, ly = -1;
    for (;;) {
        if (!paused_) {
            int x = lx, y = ly;
            touchBusLock();
            bool down = boardTouchPoll(x, y);
            touchBusUnlock();
            // queue contact readings, and the moment contact is lost
            if (down ? (!lastDown || x != lx || y != ly) : lastDown) {
                TouchSample s = {millis(), (int16_t)x, (int16_t)y, down};
                xQueueSend(queue_, &s, 0);
            }
            lastDown = down;
            if (down) { lx = x; ly = y; }
        }
        vTaskDelay(pdMS_TO_TICKS(4));
    }
}
}  // namespace

void touchInit() {
    if (!bus_) bus_ = xSemaphoreCreateMutex();
}

void touchBusLock() { if (bus_) xSemaphoreTake(bus_, portMAX_DELAY); }
void touchBusUnlock() { if (bus_) xSemaphoreGive(bus_); }

void touchStartTask() {
    if (queue_) return;
    queue_ = xQueueCreate(128, sizeof(TouchSample));
    xTaskCreatePinnedToCore(sampleTask, "touch", 4096, nullptr, 3, nullptr, 0);   // core 0: drawing stays on core 1
}

bool touchNext(TouchSample &s) { return queue_ && xQueueReceive(queue_, &s, 0) == pdTRUE; }

void touchPause(bool p) {
    paused_ = p;
    if (p) { touchBusLock(); touchBusUnlock(); }        // wait out a sample in flight
    else if (queue_) xQueueReset(queue_);
}
