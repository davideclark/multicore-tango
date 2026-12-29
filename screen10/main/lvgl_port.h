#pragma once
#include "board.h"
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

// Starts LVGL on the board's panel in landscape (1280x800), with touch, and runs it in its own task.
// Any other task that touches LVGL objects must hold lvgl_port_lock() while doing so.
lv_display_t *lvgl_port_start(const board_t *b);
bool lvgl_port_lock(uint32_t timeout_ms);
void lvgl_port_unlock(void);
// Time spent rotating and pushing to the panel since the last call (for measuring).
void lvgl_port_take_stats(uint32_t *rot_us, uint32_t *bmp_us, uint32_t *flushes);

#ifdef __cplusplus
}
#endif
