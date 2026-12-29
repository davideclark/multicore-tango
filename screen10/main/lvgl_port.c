// LVGL 9 glue: render buffers in PSRAM, rotation to landscape by the P4's PPA straight into the panel's frame buffer
// (software rotation as the fall-back), GSL3680 touch input.
#include "lvgl_port.h"
#include <string.h>
#include "driver/ppa.h"
#include "esp_cache.h"
#include "esp_heap_caps.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "lvgl_port";

// Which way the landscape UI is turned relative to the portrait panel. Swap to 270 if the UI is upside down.
#define UI_ROTATION LV_DISPLAY_ROTATION_90

// Height of each render band, in logical lines: the whole screen, so a page is drawn in one pass (with 100-line bands
// every full-screen frame was drawn 8 times; 2 x 2 MB in PSRAM).
#define BUF_LINES PANEL_W
#define BUF_BYTES (PANEL_H * BUF_LINES * 2)  // logical width is 1280 after rotation

static board_t board;
static SemaphoreHandle_t lvgl_mutex;
static uint8_t *rotated_buf;

static uint32_t tick_cb(void) {
  return (uint32_t)(esp_timer_get_time() / 1000);
}

// Timing (us) of the flushes since the last lvgl_port_take_stats(), to find where a frame's time goes
static volatile uint32_t st_rot_us, st_bmp_us, st_flushes;

// ---- rotation by the PPA (Pixel Processing Accelerator) ----
// Software rotation of a full frame took 77 ms and the copy to the panel 57 ms (2026-11-05). The PPA rotates the band
// and writes it straight into the panel's frame buffer. Its angle is counter-clockwise; which one matches LVGL's
// rotation is found on the first flush by comparing it with the software result (ppa_angle: -1 not yet, 0 = none
// matched, use software).
static ppa_client_handle_t ppa;
static int ppa_angle = -1;
static void *panel_fb;

static lv_display_t *the_disp;

// Double buffering (2026-11-06; with one frame buffer the PPA rewrote the picture the panel was showing: tearing while
// scrolling). The PPA rotates each frame into the buffer that is NOT on screen; when it is done the swap task hands it
// to the DPI driver (draw_bitmap with one of its own buffers only switches to it, from the next refresh) and waits for
// that refresh to end before telling LVGL the flush is done, so the old buffer is free when the next frame starts.
static void *fbs[2];
static int shown;  // index into fbs of the buffer on screen
static SemaphoreHandle_t ppa_sem, vsync_sem;

static bool IRAM_ATTR ppa_done(ppa_client_handle_t client, ppa_event_data_t *event, void *user_data) {
  BaseType_t woken = pdFALSE;
  if (user_data) xSemaphoreGiveFromISR(ppa_sem, &woken);
  return woken == pdTRUE;
}

static bool IRAM_ATTR refresh_done(esp_lcd_panel_handle_t panel, esp_lcd_dpi_panel_event_data_t *edata, void *ctx) {
  BaseType_t woken = pdFALSE;
  xSemaphoreGiveFromISR(vsync_sem, &woken);
  return woken == pdTRUE;
}

// White-flash hunt (2026-11-06): full-screen white frames while scrolling, gone with LVGL's PPA renderer off. Count
// how many of 64 spread-out pixels are white, in LVGL's frame (before rotation) and in the frame buffer the PPA wrote
// (after), to see which step makes the white frame. Read through the cache: LVGL's PPA unit invalidates what the PPA
// wrote, and for the frame buffer each sampled line is invalidated first.
static volatile uint32_t frames, white_lvgl, white_rot;
static int white_count(const uint16_t *px, int w, int h, bool invalidate) {
  int n = 0;
  for (int i = 0; i < 64; i++) {
    int x = (i * 37 + 11) % w, y = (i * 53 + 7) % h;
    const uint16_t *p = px + (size_t)y * w + x;
    if (invalidate)
      esp_cache_msync((void *)((uintptr_t)p & ~127u), 128, ESP_CACHE_MSYNC_FLAG_DIR_M2C | ESP_CACHE_MSYNC_FLAG_TYPE_DATA);
    if (*p == 0xFFFF) n++;
  }
  return n;
}

static void swap_task(void *arg) {
  for (;;) {
    xSemaphoreTake(ppa_sem, portMAX_DELAY);
    int back = shown ^ 1;
    int wr = white_count(fbs[back], PANEL_W, PANEL_H, true);
    if (wr > 48) {
      white_rot++;
      ESP_LOGW(TAG, "white frame after rotation: %d/64 white (frame %u; %u white from LVGL, %u after rotation so far)",
               wr, (unsigned)frames, (unsigned)white_lvgl, (unsigned)white_rot);
    }
    xSemaphoreTake(vsync_sem, 0);  // forget a refresh that ended before the switch
    esp_lcd_panel_draw_bitmap(board.panel, 0, 0, PANEL_W, PANEL_H, fbs[back]);  // no copy: switch to it
    shown = back;
    xSemaphoreTake(vsync_sem, pdMS_TO_TICKS(100));  // the old buffer leaves the screen at the end of this refresh
    lv_display_flush_ready(the_disp);
  }
}

static bool ppa_rotate(const uint8_t *src, int sw, int sh, void *dst, int dw, int dh, size_t dst_size, int ox, int oy,
                       ppa_srm_rotation_angle_t angle, bool async) {
  ppa_srm_oper_config_t op = {
      .in = {.buffer = src, .pic_w = sw, .pic_h = sh, .block_w = sw, .block_h = sh, .block_offset_x = 0,
             .block_offset_y = 0, .srm_cm = PPA_SRM_COLOR_MODE_RGB565},
      .out = {.buffer = dst, .buffer_size = dst_size, .pic_w = dw, .pic_h = dh, .block_offset_x = ox,
              .block_offset_y = oy, .srm_cm = PPA_SRM_COLOR_MODE_RGB565},
      .rotation_angle = angle,
      .scale_x = 1.0f,
      .scale_y = 1.0f,
      .mode = async ? PPA_TRANS_MODE_NON_BLOCKING : PPA_TRANS_MODE_BLOCKING,
      .user_data = async ? (void *)1 : NULL,  // only an async band calls lv_display_flush_ready() when done
  };
  return ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK;
}

// First flush: which PPA angle gives the same pixels as LVGL's software rotation (in rotated_buf, rw x rh)?
static void ppa_pick_angle(const uint8_t *src, int sw, int sh, int rw, int rh) {
  size_t bytes = (size_t)rw * rh * 2, size = (bytes + 127) & ~127;
  uint8_t *test = heap_caps_aligned_calloc(128, 1, size, MALLOC_CAP_SPIRAM);
  ppa_angle = 0;
  const ppa_srm_rotation_angle_t angles[] = {PPA_SRM_ROTATION_ANGLE_90, PPA_SRM_ROTATION_ANGLE_270};
  for (int i = 0; test && i < 2; i++) {
    memset(test, 0, size);
    if (ppa_rotate(src, sw, sh, test, rw, rh, size, 0, 0, angles[i], false) && memcmp(test, rotated_buf, bytes) == 0) {
      ppa_angle = angles[i] == PPA_SRM_ROTATION_ANGLE_90 ? 90 : 270;
      break;
    }
  }
  free(test);
  if (ppa_angle) ESP_LOGI(TAG, "PPA rotation: %d degrees matches LVGL's", ppa_angle);
  else ESP_LOGW(TAG, "PPA rotation matched neither angle: software rotation stays");
}

static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map) {
  int64_t t0 = esp_timer_get_time();
  lv_area_t rotated = *area;
  lv_display_rotate_area(disp, &rotated);
  int sw = lv_area_get_width(area), sh = lv_area_get_height(area);
  int rw = lv_area_get_width(&rotated), rh = lv_area_get_height(&rotated);

  frames++;
  int wl = white_count((const uint16_t *)px_map, sw, sh, false);
  if (wl > 48) {
    white_lvgl++;
    ESP_LOGW(TAG, "white frame from LVGL: %d/64 white (frame %u, area %d,%d-%d,%d)", wl, (unsigned)frames,
             (int)area->x1, (int)area->y1, (int)area->x2, (int)area->y2);
  }

  if (ppa && fbs[1] && ppa_angle > 0) {
    // full frames only (LV_DISPLAY_RENDER_MODE_FULL): the back buffer gets the whole picture
    if (!ppa_rotate(px_map, sw, sh, fbs[shown ^ 1], PANEL_W, PANEL_H, (size_t)PANEL_W * PANEL_H * 2, rotated.x1,
                    rotated.y1, ppa_angle == 90 ? PPA_SRM_ROTATION_ANGLE_90 : PPA_SRM_ROTATION_ANGLE_270, true))
      lv_display_flush_ready(disp);  // not queued: do not leave LVGL waiting
    st_rot_us += esp_timer_get_time() - t0;
    st_flushes++;
    return;  // the swap task reports the flush finished, once the new frame is on screen
  }

  lv_color_format_t cf = lv_display_get_color_format(disp);
  uint32_t src_stride = lv_draw_buf_width_to_stride(sw, cf);
  uint32_t dst_stride = lv_draw_buf_width_to_stride(rw, cf);
  lv_draw_rotate(px_map, rotated_buf, sw, sh, src_stride, dst_stride, lv_display_get_rotation(disp), cf);
  if (ppa && panel_fb && ppa_angle < 0) ppa_pick_angle(px_map, sw, sh, rw, rh);

  int64_t t1 = esp_timer_get_time();
  esp_lcd_panel_draw_bitmap(board.panel, rotated.x1, rotated.y1, rotated.x2 + 1, rotated.y2 + 1, rotated_buf);
  int64_t t2 = esp_timer_get_time();
  st_rot_us += t1 - t0;
  st_bmp_us += t2 - t1;
  st_flushes++;
  lv_display_flush_ready(disp);
}

// LVGL rotates pointer coordinates to match the display rotation itself, so we pass raw panel coordinates.
static void touch_cb(lv_indev_t *indev, lv_indev_data_t *data) {
  static lv_point_t last;
  esp_lcd_touch_point_data_t pt[1];
  uint8_t n = 0;
  esp_lcd_touch_read_data(board.touch);
  if (esp_lcd_touch_get_data(board.touch, pt, &n, 1) == ESP_OK && n > 0) {
    last.x = pt[0].x;
    last.y = pt[0].y;
    data->state = LV_INDEV_STATE_PRESSED;
  } else {
    data->state = LV_INDEV_STATE_RELEASED;
  }
  data->point = last;
}

static void lvgl_task(void *arg) {
  for (;;) {
    xSemaphoreTakeRecursive(lvgl_mutex, portMAX_DELAY);
    uint32_t wait_ms = lv_timer_handler();
    xSemaphoreGiveRecursive(lvgl_mutex);
    if (wait_ms < 5) wait_ms = 5;
    if (wait_ms > 30) wait_ms = 30;
    vTaskDelay(pdMS_TO_TICKS(wait_ms));
  }
}

void lvgl_port_take_stats(uint32_t *rot_us, uint32_t *bmp_us, uint32_t *flushes) {
  *rot_us = st_rot_us;
  *bmp_us = st_bmp_us;
  *flushes = st_flushes;
  st_rot_us = st_bmp_us = st_flushes = 0;
}

bool lvgl_port_lock(uint32_t timeout_ms) {
  return xSemaphoreTakeRecursive(lvgl_mutex, timeout_ms == 0 ? portMAX_DELAY : pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
}

void lvgl_port_unlock(void) {
  xSemaphoreGiveRecursive(lvgl_mutex);
}

lv_display_t *lvgl_port_start(const board_t *b) {
  board = *b;
  lvgl_mutex = xSemaphoreCreateRecursiveMutex();

  lv_init();
  lv_tick_set_cb(tick_cb);

  // The display is created with the physical (portrait) size; the rotation then swaps it to 1280x800 for the UI.
  lv_display_t *disp = lv_display_create(PANEL_W, PANEL_H);
  lv_display_set_color_format(disp, LV_COLOR_FORMAT_RGB565);
  lv_display_set_flush_cb(disp, flush_cb);

  // 128-byte aligned: the PPA reads them by DMA (L1 and L2 cache lines)
  uint8_t *buf1 = heap_caps_aligned_alloc(128, BUF_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  uint8_t *buf2 = heap_caps_aligned_alloc(128, BUF_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  rotated_buf = heap_caps_aligned_alloc(128, BUF_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  assert(buf1 && buf2 && rotated_buf);
  // FULL: every frame is the whole screen, as double buffering needs (the UI redraws the whole page anyway)
  lv_display_set_buffers(disp, buf1, buf2, BUF_BYTES, LV_DISPLAY_RENDER_MODE_FULL);
  lv_display_set_rotation(disp, UI_ROTATION);

  the_disp = disp;
  ppa_client_config_t pc = {.oper_type = PPA_OPERATION_SRM, .max_pending_trans_num = 1};
  if (ppa_register_client(&pc, &ppa) != ESP_OK) ppa = NULL;
  ppa_event_callbacks_t cbs = {.on_trans_done = ppa_done};
  if (ppa) ppa_client_register_event_callbacks(ppa, &cbs);
  if (esp_lcd_dpi_panel_get_frame_buffer(board.panel, 2, &fbs[0], &fbs[1]) != ESP_OK) fbs[0] = fbs[1] = NULL;
  panel_fb = fbs[0];
  ppa_sem = xSemaphoreCreateBinary();
  vsync_sem = xSemaphoreCreateBinary();
  esp_lcd_dpi_panel_event_callbacks_t dcbs = {.on_refresh_done = refresh_done};
  esp_lcd_dpi_panel_register_event_callbacks(board.panel, &dcbs, NULL);
  xTaskCreate(swap_task, "fbswap", 3072, NULL, 5, NULL);
  ESP_LOGI(TAG, "PPA %s, frame buffers %p %p", ppa ? "ready" : "not available", fbs[0], fbs[1]);

  lv_indev_t *indev = lv_indev_create();
  lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(indev, touch_cb);
  lv_indev_set_display(indev, disp);

  xTaskCreate(lvgl_task, "lvgl", 16 * 1024, NULL, 4, NULL);
  ESP_LOGI(TAG, "LVGL %d.%d.%d up, %dx%d landscape", LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR, LVGL_VERSION_PATCH,
           (int)lv_display_get_horizontal_resolution(disp), (int)lv_display_get_vertical_resolution(disp));
  return disp;
}
