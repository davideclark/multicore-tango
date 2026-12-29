// Pictures for the pages: raw RGB565 in PSRAM with the LVGL image descriptor that draws them. The card has the 10"
// art at the size it is shown (.cvh covers <= 240x320, .sch screenshots <= 960x600, .ich icons 72x96: k = 1). Without
// it the small S3 screens' art (icons 36x48, covers <= 120x160, screenshots <= 240x150) is enlarged by a whole number
// (nearest neighbour) when loaded.
#pragma once
#include <stdint.h>

#include <string>

#include "lvgl.h"

struct Pic {
  uint16_t *px = nullptr;
  int w = 0, h = 0;
  lv_image_dsc_t dsc{};  // lives as long as the pixels: LVGL's draw tasks keep a pointer to it
  void set(uint16_t *p, int width, int height);
  void release();
  bool ok() const { return px != nullptr; }
};

// Each pixel of src (w x h) becomes a k x k block. New buffer in PSRAM (free() it), nullptr if out of memory.
uint16_t *scaleUp(const uint16_t *src, int w, int h, int k);

// A baseline JPEG from the card, decoded by the P4's JPEG engine and enlarged k times. False if missing or bad.
bool loadJpeg(const std::string &path, int k, Pic &out);

// Half the size, each pixel the mean of four.
void halve(Pic &p);
