// Display link diagnostics (2026-11-06): the panel went black twice with the backlight on while the P4 kept running and
// the frame buffer still held the picture; white flashes and tearing were seen while scrolling. This logs what the
// hardware says about the video feed and the panel:
//   * the DSI bridge's DPI underrun flag (the pixel FIFO ran dry: the frame buffer reads from PSRAM came too late),
//   * the DSI host's error registers int_st0 (errors the panel reported back, D-PHY errors) and int_st1 (timeouts,
//     ECC/CRC, payload FIFO errors, "dpi_buff_pld_under"); both clear when read,
//   * the panel's own power mode (DCS 0x0A; this panel reports 0x1C when awake with the display on, 0x18 when the display is off), asked every 10 s.
// Problems are logged at once; a heartbeat line every minute shows the counters (and that the system is alive).
#include "diag.h"

#include "board.h"
#include "esp_lcd_panel_io.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "soc/mipi_dsi_bridge_struct.h"
#include "soc/mipi_dsi_host_struct.h"

static const char *TAG = "diag";

// Reading the panel (DCS 0x0A) while video streams: on 2026-11-06 the display went off (0x1C -> 0x18) within 10 s of
// the first read, twice, and "display on" did not bring it back. Off until that is understood.
#define DIAG_READ_PANEL 0

static void diag_task(void *arg) {
  uint32_t underruns = 0, st0_events = 0, st1_events = 0, st0_bits = 0, st1_bits = 0, reads = 0, read_fail = 0;
  int last_mode = -1;
  for (int s = 1;; s++) {
    vTaskDelay(pdMS_TO_TICKS(1000));

    if (MIPI_DSI_BRIDGE.int_raw.underrun_int_raw) {
      MIPI_DSI_BRIDGE.int_clr.underrun_int_clr = 1;
      if (underruns++ < 20 || underruns % 100 == 0) ESP_LOGW(TAG, "DPI underrun (%u so far)", (unsigned)underruns);
    }
    uint32_t e0 = MIPI_DSI_HOST.int_st0.val, e1 = MIPI_DSI_HOST.int_st1.val;  // reading clears them
    if (e0) {
      st0_events++;
      st0_bits |= e0;
      ESP_LOGW(TAG, "DSI host int_st0 0x%08x (panel-reported / D-PHY errors)", (unsigned)e0);
    }
    if (e1) {
      st1_events++;
      st1_bits |= e1;
      ESP_LOGW(TAG, "DSI host int_st1 0x%08x (bit 0 HS tx timeout, 1 LP rx timeout, 2-4 ECC/CRC, 7 dpi payload, "
               "19 dpi buffer underflow)", (unsigned)e1);
    }

    if (DIAG_READ_PANEL && s % 10 == 0) {
      uint8_t mode = 0;
      reads++;
      esp_err_t err = esp_lcd_panel_io_rx_param(board_panel_io(), 0x0A, &mode, 1);
      if (err != ESP_OK) {
        read_fail++;
        ESP_LOGW(TAG, "panel power mode read failed: %s", esp_err_to_name(err));
      } else {
        if (mode != last_mode) {
          ESP_LOGW(TAG, "panel power mode 0x%02x (was 0x%02x; this panel: 0x1C = display on, 0x18 = display off)", mode,
                   last_mode & 0xff);
          last_mode = mode;
        }
        // Display off (bit 2 clear) while the panel is awake: the black screen with the backlight on. Try the cure.
        if (!(mode & 0x04)) {
          esp_err_t e2 = esp_lcd_panel_io_tx_param(board_panel_io(), 0x29, NULL, 0);  // DCS display on
          vTaskDelay(pdMS_TO_TICKS(50));
          uint8_t after = 0;
          esp_err_t e3 = esp_lcd_panel_io_rx_param(board_panel_io(), 0x0A, &after, 1);
          ESP_LOGW(TAG, "display was off: sent display on (%s), power mode now 0x%02x (%s)", esp_err_to_name(e2), after,
                   esp_err_to_name(e3));
          if (e3 == ESP_OK) last_mode = after;
        }
      }
    }
    if (s % 60 == 0)
      ESP_LOGI(TAG, "%d min: underruns %u, int_st0 %u (bits 0x%x), int_st1 %u (bits 0x%x), panel mode 0x%02x, reads %u "
               "(%u failed)", s / 60, (unsigned)underruns, (unsigned)st0_events, (unsigned)st0_bits,
               (unsigned)st1_events, (unsigned)st1_bits, last_mode & 0xff, (unsigned)reads, (unsigned)read_fail);
  }
}

void diag_start(void) {
  // The DPI driver reports underruns itself ("can't fetch data from external memory fast enough", from its interrupt,
  // which also clears the flag before we can see it), but sets the alarm to lines below h_size only (800 of the 1280):
  // watch every line. Takes effect with the next config update.
  MIPI_DSI_BRIDGE.dpi_misc_config.fifo_underrun_discard_vcnt = 4095;
  MIPI_DSI_BRIDGE.dpi_config_update.dpi_config_update = 1;
  ESP_LOGI(TAG, "underrun alarm on all lines (discard count %u)",
           (unsigned)MIPI_DSI_BRIDGE.dpi_misc_config.fifo_underrun_discard_vcnt);
  // clear what bring-up left behind, so the counters start from now
  MIPI_DSI_BRIDGE.int_clr.underrun_int_clr = 1;
  (void)MIPI_DSI_HOST.int_st0.val;
  (void)MIPI_DSI_HOST.int_st1.val;
  xTaskCreate(diag_task, "diag", 3072, NULL, 1, NULL);
}
