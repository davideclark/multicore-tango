#pragma once
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_touch.h"

#ifdef __cplusplus
extern "C" {
#endif

// The JD9365 panel is native portrait; the UI is landscape and rotated in software (see lvgl_port.c).
#define PANEL_W 800
#define PANEL_H 1280

typedef struct {
  esp_lcd_panel_handle_t panel;
  esp_lcd_touch_handle_t touch;
} board_t;

// Brings up backlight PWM, the MIPI-DSI panel and the GSL3680 touch controller. Backlight stays off until board_backlight().
void board_init(board_t *b);
void board_backlight(int percent);
// The panel's DCS command channel (for reading its status registers, see diag.c)
esp_lcd_panel_io_handle_t board_panel_io(void);

#ifdef __cplusplus
}
#endif
