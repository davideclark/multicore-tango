// The launcher of a multicore board on the Guition JC8012P4A1C (10.1" ESP32-P4, 1280x800 landscape): Amiga, Acorn and C64,
// as the small screens (screen/), whose multicore parts it shares (shared.hpp). It fills its microSD card from the board's by
// itself, and talks to the Pico over Bluetooth LE through the ESP32-C6, with telnet over WiFi as the fall-back.
// It began as amiga-tango's esp32p4/ (37862d8), which stays as it is. Read docs/screen.md.
#include <sys/stat.h>
#include <string>

#include "board.h"
#include "catalog.hpp"
#include "libsync.hpp"
#include "diag.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl_port.h"
#include "net.h"
#include "newsystem.hpp"
#include "pico.h"
#include "picocmd.hpp"
#include "picofetch.hpp"
#include "esp_netif_sntp.h"
#include "play.hpp"
#include "shared.hpp"
#include "sdcard.h"
#include "ui.hpp"

static const char *TAG = "main";

static Section sections[] = {
    {"Workbench", "workbench"},
    {"Games", "games"},
    {"Demos", "demos"},
    {"Utilities", "utils"},
    {"Beeb games", "beeb"},  // from here the Acorns' (ui.cpp's ACORN0; acornlist.h's ACORN_DIRS)
    {"Electron games", "electron"},
    {"Atom", "atom"},
    {"Demos, magazines and more", "disks"},
    {"Commodore 64", "c64"},
};

static lv_obj_t *message_label;

static void message(const char *text) {
  lvgl_port_lock(0);
  if (!message_label) {
    lv_obj_set_style_bg_color(lv_screen_active(), lv_color_make(0, 24, 56), 0);
    message_label = lv_label_create(lv_screen_active());
    lv_obj_set_style_text_font(message_label, &lv_font_montserrat_32, 0);
    lv_obj_set_style_text_color(message_label, lv_color_white(), 0);
    lv_obj_set_style_text_align(message_label, LV_TEXT_ALIGN_CENTER, 0);
  }
  lv_label_set_text(message_label, text);
  lv_obj_center(message_label);
  lvgl_port_unlock();
}

// The landing page footer: the screen's own WiFi, the Pico's (they can differ: the Pico may be on a hotspot) and the
// link the last Pico command used.
static std::string status_line() {
  net_status_t st;
  net_get_status(&st);
  std::string sys = netSystemName();
  std::string t = !sys.empty() ? sys + "      Screen WiFi: " : "Screen WiFi: ";
  switch (st.state) {
    case NET_CONNECTED: t += st.ssid; break;
    case NET_CONNECTING: t += std::string("joining ") + st.ssid + "..."; break;
    case NET_NO_C6: t += "no WiFi chip"; break;
    case NET_NO_NETWORKS: t += st.problem[0] ? st.problem : "none configured"; break;
    default: t += "looking..."; break;
  }
  std::string pn = picoNetwork();
  if (!pn.empty()) t += "      Pico WiFi: " + pn;
  const char *link = pico_link_used();
  if (*link) t += std::string("      Screen to Pico: ") + link;
  static unsigned spin;  // one step a call: every 250 ms while the list is copied
  std::string lp = libsyncProgress();
  if (!lp.empty()) t = std::string(1, "|/-\\"[spin++ % 4]) + " " + lp + "      " + t;  // copying the list
  return t;
}

extern "C" void app_main(void) {
  board_t board;
  pico_init();
  board_init(&board);
  lvgl_port_start(&board);
  message("Starting...");
  board_backlight(100);
  diag_start();  // DSI underruns, DSI errors, the panel's power mode (the black-screen hunt, 2026-11-06)
  net_start();  // the C6, then the SD card (it shares the C6's SDMMC controller), WiFi and Bluetooth

  while (sd_status() < 0) vTaskDelay(pdMS_TO_TICKS(50));
  if (sd_status() == 0) {
    message("No SD card\nInsert the launcher card and reset.");
    return;
  }
  if (!newSystemPrepare([](const char *t) { message(t); })) {
    message("Could not change to the other system:\nthe SD card is full or can't be written.\nSwitch the screen off and on to try again.");
    return;  // the lists here may be the other system's
  }
  acornPicturesAgain();
  for (Section &s : sections) {
    loadSection(s);  // none yet on a new card: empty until the list is copied
    struct stat st;  // the icons' file: far too small for the entries means it was damaged
    long icons = stat((std::string(SD_ROOT "/launcher/") + s.dir + ".ich").c_str(), &st) == 0 ? (long)st.st_size : 0;
    ESP_LOGI(TAG, "%s: %u entries, icons %ld KB", s.name, (unsigned)s.entries.size(), icons / 1024);
  }
  sharedBegin();
  lvgl_port_lock(0);
  message_label = nullptr;
  uiStart(sections, sizeof(sections) / sizeof(sections[0]));
  lvgl_port_unlock();
  libsyncBegin(!uiFirstRun());  // the title list on the Pico, copied here (libsync.cpp)

  // the Pico's network, for the footer and for the screen's WiFi to follow (net_follow): asked a few seconds after
  // start, every 30 s until it answers, then every 5 minutes in case the Pico moved by itself (e.g. the hotspot went
  // away), and 15 s after the screen's own WiFi came back: what took the screen's network away (a hotspot switched
  // off) most likely moved the Pico too, and it rejoins by itself within ~15 s. A busy Pico or a running command just
  // skips a round.
  int64_t next_ask = esp_timer_get_time() / 1000 + 4000;
  bool was_up = false;
  for (;;) {
    int64_t now = esp_timer_get_time() / 1000;
    bool up = net_up();
    if (up && !was_up && now > 20000 && next_ask > now + 15000) next_ask = now + 15000;
    was_up = up;
    static bool clock_asked = false;  // the date, for "Mark as tested"
    if (up && !clock_asked) {
      clock_asked = true;
      esp_sntp_config_t c = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
      esp_netif_sntp_init(&c);
    }
    if (now > next_ask && !uiFirstRun() && picoAvailable() && playState() != PLAY_RUNNING && picoWifiState() != FETCH_BUSY &&
        picoPadsState() != FETCH_BUSY) {
      picoWifiFetch(false);
      next_ask = now + (picoNetwork().empty() ? 30000 : 300000);
    }
    // the title list: checked a few seconds after start and every 15 s after (one small read: version.txt)
    static int64_t lib_next = 6000;
    if (now > lib_next && !uiFirstRun() && picoAvailable() && playState() != PLAY_RUNNING) {
      lib_next = now + 15000;
      libsyncRequest();
    }
    uiStatus(status_line());
    vTaskDelay(pdMS_TO_TICKS(libsyncProgress().empty() ? 500 : 250));  // the spinner turns while the list is copied
  }
}
