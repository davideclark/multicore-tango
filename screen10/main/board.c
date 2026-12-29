// Guition JC8012P4A1C bring-up: ESP32-P4, 10.1" 800x1280 JD9365 MIPI-DSI panel, GSL3680 touch.
// Every value here was found by testing on the real panel; see README.md before changing any of it.
#include "board.h"
#include "driver/i2c_master.h"
#include "driver/ledc.h"
#include "esp_check.h"
#include "esp_ldo_regulator.h"
#include "esp_lcd_jd9365.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_touch_gsl3680.h"
#include "esp_log.h"
#include "hal/axi_icm_ll.h"
#include "panel_init_tables.h"

static const char *TAG = "board";

#define LCD_RST 27
#define LCD_BL 23
#define TP_RST 22
#define TP_INT 21
#define I2C_SDA 7
#define I2C_SCL 8

// 20 kHz PWM like the other working boards; the backlight enable on GPIO23 is driven by LEDC, not a plain level.
void board_backlight(int percent) {
  static bool ready;
  if (!ready) {
    ledc_timer_config_t t = {.speed_mode = LEDC_LOW_SPEED_MODE, .duty_resolution = LEDC_TIMER_10_BIT,
                             .timer_num = LEDC_TIMER_1, .freq_hz = 20000, .clk_cfg = LEDC_AUTO_CLK};
    ESP_ERROR_CHECK(ledc_timer_config(&t));
    ledc_channel_config_t c = {.gpio_num = LCD_BL, .speed_mode = LEDC_LOW_SPEED_MODE, .channel = LEDC_CHANNEL_6,
                               .timer_sel = LEDC_TIMER_1, .duty = 0, .hpoint = 0};
    ESP_ERROR_CHECK(ledc_channel_config(&c));
    ready = true;
  }
  ESP_ERROR_CHECK(ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_6, 1023 * percent / 100));
  ESP_ERROR_CHECK(ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_6));
}

static esp_lcd_panel_io_handle_t panel_io;
esp_lcd_panel_io_handle_t board_panel_io(void) { return panel_io; }

static esp_lcd_panel_handle_t display_init(void) {
  esp_lcd_panel_handle_t panel;
  esp_ldo_channel_handle_t ldo;
  esp_ldo_channel_config_t ldo_cfg = {.chan_id = 3, .voltage_mv = 2500};
  ESP_ERROR_CHECK(esp_ldo_acquire_channel(&ldo_cfg, &ldo));

  esp_lcd_dsi_bus_handle_t bus;
  esp_lcd_dsi_bus_config_t bus_cfg = JD9365_PANEL_BUS_DSI_2CH_CONFIG();
  // The generic DEFAULT macro is the v1.x clock (PLL_F20M); v3.x silicon needs the XTAL reference or the HAL aborts.
  bus_cfg.phy_clk_src = MIPI_DSI_PHY_PLLREF_CLK_SRC_DEFAULT;
  bus_cfg.lane_bit_rate_mbps = 1000;  // vendor's P4 v3.x BSP value (library macro says 1500)
  ESP_ERROR_CHECK(esp_lcd_new_dsi_bus(&bus_cfg, &bus));

  esp_lcd_panel_io_handle_t io;
  esp_lcd_dbi_io_config_t dbi_cfg = JD9365_PANEL_IO_DBI_CONFIG();
  ESP_ERROR_CHECK(esp_lcd_new_panel_io_dbi(bus, &dbi_cfg, &io));
  panel_io = io;

  esp_lcd_dpi_panel_config_t dpi_cfg = {
      .virtual_channel = 0,
      .dpi_clk_src = MIPI_DSI_DPI_CLK_SRC_DEFAULT,
      .dpi_clock_freq_mhz = 70,  // vendor v3.x BSP: 70 MHz with 4/10/30 gives a true ~60 Hz
      .in_color_format = LCD_COLOR_FMT_RGB565,
      .out_color_format = LCD_COLOR_FMT_RGB565,
      .num_fbs = 2,  // double buffering (lvgl_port.c): the PPA writes the one not on screen (tearing, 2026-11-06)
      // Vendor v3.x BSP timing (vsync 4/10/30 at 70 MHz = ~60 Hz). The earlier workaround was 60 MHz with a vsync back
      // porch of 28 (the vendor macro's 8 at 60 MHz wrapped the picture by ~220 rows and showed a seam line).
      .video_timing = {.h_size = PANEL_W, .v_size = PANEL_H,
                       .hsync_pulse_width = 20, .hsync_back_porch = 20, .hsync_front_porch = 40,
                       .vsync_pulse_width = 4, .vsync_back_porch = 10, .vsync_front_porch = 30},
  };
  // The library's default init table is for another panel revision (washed-out picture); use the factory one.
  jd9365_vendor_config_t vendor = {
      .init_cmds = panel_init_factory_1,
      .init_cmds_size = sizeof(panel_init_factory_1) / sizeof(panel_init_factory_1[0]),
      .mipi_config = {.dsi_bus = bus, .dpi_config = &dpi_cfg, .lane_num = 2},
  };
  esp_lcd_panel_dev_config_t panel_cfg = {
      .reset_gpio_num = LCD_RST,
      .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
      .bits_per_pixel = 16,
      .vendor_config = &vendor,
  };
  ESP_ERROR_CHECK(esp_lcd_new_panel_jd9365(io, &panel_cfg, &panel));
  ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
  ESP_ERROR_CHECK(esp_lcd_panel_init(panel));
  // The init table sends display-on before the video stream starts; the vendor BSP sends it again once streaming.
  ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel, true));
  // This panel scans backwards in both directions with the factory init table (photo: image rotated 180 deg).
  ESP_ERROR_CHECK(esp_lcd_panel_mirror(panel, true, true));
  // Memory bus priority (2026-11-06): with LVGL's PPA renderer the PPA's bursts (DMA2D) held up the panel's frame
  // buffer reads (DW-GDMA) enough to underrun the DSI bridge while scrolling: a white frame on the panel ("can't fetch
  // data from external memory fast enough"). All AXI masters default to priority 0; the panel feed is a steady read
  // that must never wait, the PPA can.
  axi_icm_ll_set_dw_gdma_qos_arbiter_prio(0, 0, 15);
  axi_icm_ll_set_dw_gdma_qos_arbiter_prio(1, 0, 15);
  ESP_LOGI(TAG, "display up (panel feed has bus priority)");
  return panel;
}

static esp_lcd_touch_handle_t touch_init(void) {
  i2c_master_bus_handle_t i2c;
  i2c_master_bus_config_t i2c_cfg = {
      .i2c_port = I2C_NUM_0, .sda_io_num = I2C_SDA, .scl_io_num = I2C_SCL,
      .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7, .flags.enable_internal_pullup = true,
  };
  ESP_ERROR_CHECK(i2c_new_master_bus(&i2c_cfg, &i2c));

  esp_lcd_panel_io_handle_t io;
  esp_lcd_panel_io_i2c_config_t io_cfg = ESP_LCD_TOUCH_IO_I2C_GSL3680_CONFIG();
  io_cfg.scl_speed_hz = 400000;
  ESP_ERROR_CHECK(esp_lcd_new_panel_io_i2c(i2c, &io_cfg, &io));

  esp_lcd_touch_config_t tp_cfg = {
      .x_max = PANEL_W, .y_max = PANEL_H,
      .rst_gpio_num = TP_RST, .int_gpio_num = TP_INT,
      .levels = {.reset = 0, .interrupt = 0},
      .flags = {.swap_xy = 0, .mirror_x = 0, .mirror_y = 1},
  };
  esp_lcd_touch_handle_t tp;
  ESP_ERROR_CHECK(esp_lcd_touch_new_i2c_gsl3680(io, &tp_cfg, &tp));
  ESP_LOGI(TAG, "touch up");
  return tp;
}

void board_init(board_t *b) {
  board_backlight(0);
  b->panel = display_init();
  b->touch = touch_init();
}
