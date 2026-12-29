// Per-board hardware: display, touch source and SD card. Each board has its own
// board_<name>.cpp (picked by the PlatformIO environment); everything above it
// (ui, catalog, play, pico) is shared. The UI draws in landscape at BOARD_W x BOARD_H.
#pragma once
#include <Arduino_GFX_Library.h>

#if defined(BOARD_JC4827W543)
// Guition JC4827W543: 4.3" 480x272 NV3041A, XPT2046 resistive touch
constexpr int BOARD_W = 480, BOARD_H = 272;
#elif defined(BOARD_JC3248W535)
// Guition JC3248W535: 3.5" 320x480 AXS15231B (native portrait, run rotated), capacitive touch
constexpr int BOARD_W = 480, BOARD_H = 320;
#else
#error "define BOARD_JC4827W543 or BOARD_JC3248W535 (see platformio.ini)"
#endif

// Bring up display, touch and SD. Returns true if the SD card mounted.
// A resistive board calibrates here on first boot (or if the screen is held at power-up).
bool boardBegin();

// The drawing surface (BOARD_W x BOARD_H); flush() pushes it to the panel.
Arduino_Canvas *boardCanvas();

// Touch source for the sampling task: true while pressed, x/y in canvas pixels.
bool boardTouchPoll(int &x, int &y);

// Redo the touch calibration (resistive boards; a no-op where touch needs none).
void boardCalibrate();
