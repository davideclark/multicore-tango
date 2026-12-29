#include "images.hpp"

#include <stdlib.h>
#include <string.h>

#include "catalog.hpp"
#include "driver/jpeg_decode.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

static const char *TAG = "images";

void Pic::set(uint16_t *p, int width, int height) {
  release();
  px = p;
  w = width;
  h = height;
  dsc = {};
  dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
  dsc.header.cf = LV_COLOR_FORMAT_RGB565;
  dsc.header.w = w;
  dsc.header.h = h;
  dsc.header.stride = w * 2;
  dsc.data = (const uint8_t *)px;
  dsc.data_size = w * h * 2;
}

void Pic::release() {
  free(px);  // LVGL's image caches are off (LV_CACHE_DEF_SIZE 0), so nothing keeps a copy
  px = nullptr;
  w = h = 0;
}

uint16_t *scaleUp(const uint16_t *src, int w, int h, int k) {
  uint16_t *out = (uint16_t *)heap_caps_malloc((size_t)w * k * h * k * 2, MALLOC_CAP_SPIRAM);
  if (!out) return nullptr;
  int ow = w * k;
  for (int y = 0; y < h; y++) {
    uint16_t *row = out + (size_t)y * k * ow;
    for (int x = 0; x < w; x++)
      for (int i = 0; i < k; i++) row[x * k + i] = src[y * w + x];
    for (int i = 1; i < k; i++) memcpy(row + (size_t)i * ow, row, ow * 2);
  }
  return out;
}

bool loadJpeg(const std::string &path, int k, Pic &out) {
  static jpeg_decoder_handle_t dec;
  if (!dec) {
    jpeg_decode_engine_cfg_t cfg = {.intr_priority = 0, .timeout_ms = 200, .flags = {}};
    if (jpeg_new_decoder_engine(&cfg, &dec) != ESP_OK) {
      ESP_LOGE(TAG, "no JPEG engine");
      return false;
    }
  }
  size_t len;
  char *file = slurp(path.c_str(), len);
  if (!file) return false;
  bool ok = false;
  jpeg_decode_picture_info_t info;
  if (jpeg_decoder_get_info((const uint8_t *)file, len, &info) == ESP_OK && info.width && info.height) {
    // the engine wants DMA-able buffers and writes whole 16x16 blocks, so the output is padded to multiples of 16
    int pw = (info.width + 15) & ~15, ph = (info.height + 15) & ~15;
    jpeg_decode_memory_alloc_cfg_t in_cfg = {.buffer_direction = JPEG_DEC_ALLOC_INPUT_BUFFER};
    jpeg_decode_memory_alloc_cfg_t out_cfg = {.buffer_direction = JPEG_DEC_ALLOC_OUTPUT_BUFFER};
    size_t in_size = 0, out_size = 0;
    uint8_t *in = (uint8_t *)jpeg_alloc_decoder_mem(len, &in_cfg, &in_size);
    uint16_t *dst = (uint16_t *)jpeg_alloc_decoder_mem((size_t)pw * ph * 2, &out_cfg, &out_size);
    if (in && dst) {
      memcpy(in, file, len);
      jpeg_decode_cfg_t dc = {.output_format = JPEG_DECODE_OUT_FORMAT_RGB565,
                              .rgb_order = JPEG_DEC_RGB_ELEMENT_ORDER_BGR,  // little-endian RGB565, as LVGL draws it
                              .conv_std = JPEG_YUV_RGB_CONV_STD_BT601};
      uint32_t got = 0;
      if (jpeg_decoder_process(dec, &dc, in, len, (uint8_t *)dst, out_size, &got) == ESP_OK) {
        int w = info.width, h = info.height;
        uint16_t *tight = (uint16_t *)heap_caps_malloc((size_t)w * h * 2, MALLOC_CAP_SPIRAM);
        if (tight) {
          for (int y = 0; y < h; y++) memcpy(tight + y * w, dst + y * pw, w * 2);
          uint16_t *big = k > 1 ? scaleUp(tight, w, h, k) : tight;
          if (big) {
            if (big != tight) free(tight);
            out.set(big, w * k, h * k);
            ok = true;
          } else {
            free(tight);
          }
        }
      } else {
        ESP_LOGW(TAG, "decode failed: %s", path.c_str());
      }
    }
    free(in);
    free(dst);
  }
  free(file);
  return ok;
}

void halve(Pic &p) {
  int w = p.w / 2, h = p.h / 2;
  uint16_t *o = (uint16_t *)heap_caps_malloc((size_t)w * h * 2, MALLOC_CAP_SPIRAM);
  if (!o) return;
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++) {
      const uint16_t *a = p.px + (size_t)y * 2 * p.w + x * 2, *b = a + p.w;
      const uint16_t q[4] = {a[0], a[1], b[0], b[1]};
      unsigned r = 0, g = 0, l = 0;
      for (uint16_t c : q) r += c >> 11, g += c >> 5 & 63, l += c & 31;
      o[y * w + x] = (r / 4) << 11 | (g / 4) << 5 | l / 4;
    }
  p.set(o, w, h);
}
