// microSD on SDMMC slot 0 (IO MUX pins: CLK 43, CMD 44, D0-D3 39-42), 4-bit, card powered from the P4's on-chip
// LDO channel 4. Same as the vendor's BSP for this board (JC8012P4A1C demo package, esp32_p4_function_ev_board.c).
#include "sdcard.h"
#include <dirent.h>
#include <stdio.h>
#include "driver/sdmmc_host.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "sd_pwr_ctrl_by_on_chip_ldo.h"
#include "sdmmc_cmd.h"

static const char *TAG = "sd";
static sdmmc_card_t *card;
static char last_info[96] = "SD: waiting for the C6 link";
static volatile int status = -1;  // -1 not tried yet, 0 failed, 1 mounted

// ESP-Hosted already created the (single) SDMMC controller for the C6 on slot 1; a second create fails with "no
// available sd host controller". So the card on slot 0 only adds its slot (as esp_hosted's host_sdcard_with_hosted
// example does, IDF issue 16233). Mount only after esp_hosted_init().
static esp_err_t host_init_shared(void) { return ESP_OK; }
static esp_err_t host_deinit_shared(void) { return ESP_OK; }

const char *sd_info(void) { return last_info; }
int sd_status(void) { return status; }

static bool mount(bool shared, char *info, size_t info_len);

bool sd_mount(bool shared) {
  bool ok = mount(shared, last_info, sizeof(last_info));
  ESP_LOGI(TAG, "%s", last_info);
  status = ok ? 1 : 0;
  return ok;
}

static bool mount(bool shared, char *info, size_t info_len) {
  esp_vfs_fat_sdmmc_mount_config_t mount_cfg = {
      .format_if_mount_failed = false,  // never: the card holds the catalog and art
      .max_files = 12,  // the icon task keeps up to 6 open (ui.cpp); with 5 nothing else could open one (2026-12-29)
      .allocation_unit_size = 0,
  };
  sdmmc_host_t host = SDMMC_HOST_DEFAULT();
  host.slot = SDMMC_HOST_SLOT_0;
  host.max_freq_khz = SDMMC_FREQ_HIGHSPEED;
  if (shared) {
    host.init = &host_init_shared;
    host.deinit = &host_deinit_shared;
  }

  sd_pwr_ctrl_ldo_config_t ldo_cfg = {.ldo_chan_id = 4};
  sd_pwr_ctrl_handle_t pwr = NULL;
  esp_err_t err = sd_pwr_ctrl_new_on_chip_ldo(&ldo_cfg, &pwr);
  if (err != ESP_OK) {
    snprintf(info, info_len, "SD: no power control (%s)", esp_err_to_name(err));
    return false;
  }
  host.pwr_ctrl_handle = pwr;

  sdmmc_slot_config_t slot_cfg = SDMMC_SLOT_CONFIG_DEFAULT();
  slot_cfg.width = 4;
  err = esp_vfs_fat_sdmmc_mount(SD_ROOT, &host, &slot_cfg, &mount_cfg, &card);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "mount failed: %s", esp_err_to_name(err));
    snprintf(info, info_len, "SD: %s", err == ESP_ERR_TIMEOUT || err == ESP_ERR_NOT_FOUND ? "no card"
                                        : err == ESP_FAIL ? "card not FAT formatted" : esp_err_to_name(err));
    return false;
  }
  sdmmc_card_print_info(stdout, card);
  double gb = (double)card->csd.capacity * card->csd.sector_size / 1e9;

  int n = 0;
  DIR *d = opendir(SD_ROOT "/launcher");
  if (d) {
    while (readdir(d)) n++;
    closedir(d);
    snprintf(info, info_len, "SD: %.1f GB, /launcher has %d entries", gb, n);
  } else {
    snprintf(info, info_len, "SD: %.1f GB, no /launcher folder", gb);
  }
  return true;
}
