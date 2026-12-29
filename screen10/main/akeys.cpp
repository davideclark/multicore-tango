#include "akeys.hpp"

#include <stdio.h>

#include <vector>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "picocmd.hpp"

static const char *TAG = "akeys";

namespace {
// an event: the usage code in the low byte, plus what to do
constexpr uint16_t EV_DOWN = 0x100, EV_RELEASE_ALL = 0x200, EV_CLOSE = 0x400;

QueueHandle_t q;
SemaphoreHandle_t mu;
std::string lastErr;

void setError(const std::string &e) {
  xSemaphoreTake(mu, portMAX_DELAY);
  lastErr = e;
  xSemaphoreGive(mu);
}

void task(void *) {
  for (;;) {
    uint16_t ev;
    xQueueReceive(q, &ev, portMAX_DELAY);
    if (ev & EV_CLOSE) {
      picoClose();
      continue;
    }
    char cmd[32];
    if (ev & EV_RELEASE_ALL) snprintf(cmd, sizeof cmd, "key release");
    else snprintf(cmd, sizeof cmd, "key %x %s", ev & 0xff, (ev & EV_DOWN) ? "down" : "up");
    std::vector<std::string> lines;
    std::string err;
    if (!picoCmd(cmd, lines, err, 3000)) {  // never resent (picoCmd's rule): a lost release is what "key release" is for
      ESP_LOGW(TAG, "'%s': %s", cmd, err.c_str());
      setError("Key not sent: " + err);
      continue;
    }
    for (const std::string &l : lines)
      if (startsWith(l, "ERROR") || startsWith(l, "usage")) {  // a Pico without the key command answers "unknown command"
        ESP_LOGW(TAG, "'%s': %s", cmd, l.c_str());
        setError(startsWith(l, "ERROR: unknown") ? "The Pico has no key command: update it" : l);
      }
  }
}

bool post(uint16_t ev) { return q && xQueueSend(q, &ev, 0) == pdTRUE; }
}  // namespace

void akeysStart() {
  if (q) return;
  mu = xSemaphoreCreateMutex();
  q = xQueueCreate(64, sizeof(uint16_t));
  xTaskCreate(task, "akeys", 6144, nullptr, 2, nullptr);
}

bool akeysSend(uint8_t usage, bool down) { return post(usage | (down ? EV_DOWN : 0)); }
void akeysReleaseAll() { post(EV_RELEASE_ALL); }
void akeysClose() { post(EV_CLOSE); }

std::string akeysTakeError() {
  if (!mu) return "";
  xSemaphoreTake(mu, portMAX_DELAY);
  std::string e;
  e.swap(lastErr);
  xSemaphoreGive(mu);
  return e;
}
