// Guition JC3248W535: ESP32-S3 (16MB flash, 8MB octal PSRAM), 3.5" 320x480 AXS15231B over
// QSPI (native portrait, drawn rotated to landscape), capacitive touch on I2C 0x3B, microSD.
// Pin map confirmed on hardware, 2026-11-02; the factory firmware is backed up
// (docs/jc3248w535-factory-backup.md).
#ifdef BOARD_JC3248W535
#include "board.h"

#include <SD.h>
#include <SPI.h>
#include <Wire.h>

#include "touch.h"

// Which way is up. 1: panel's native top edge on the left; 3: on the right.
// (Arduino_GFX rotation numbers.) Change it if the picture is upside down.
#ifndef BOARD_ROTATION
#define BOARD_ROTATION 1
#endif

namespace {
constexpr int PIN_BL = 1;
constexpr int PIN_SDA = 4, PIN_SCL = 8;
constexpr int PIN_SD_CS = 10, PIN_SD_SCK = 12, PIN_SD_MISO = 13, PIN_SD_MOSI = 11;
constexpr uint8_t TOUCH_ADDR = 0x3B;
constexpr int NATIVE_W = 320, NATIVE_H = 480;
// Display QSPI clock. The AXS15231B datasheet (V0.5, 5.4.4) allows a 11 ns write cycle
// (about 90 MHz), but the ESP32-S3 only supports up to 40 MHz on pins routed through the GPIO
// matrix (ESP-IDF spi_master docs), and this board's display pins are not the dedicated
// SPI2 pins (10-14, 9). So 40 MHz is the ceiling; the library default is 32 MHz.
#ifndef BOARD_QSPI_HZ
#define BOARD_QSPI_HZ 40000000
#endif

Arduino_DataBus *bus = new Arduino_ESP32QSPI(45 /*cs*/, 47 /*sck*/, 21 /*d0*/, 48 /*d1*/, 40 /*d2*/, 39 /*d3*/);
Arduino_GFX *panel = new Arduino_AXS15231B(bus, GFX_NOT_DEFINED /*rst*/, 0 /*rotation*/, false /*ips*/, NATIVE_W, NATIVE_H);
// This panel needs a full-frame canvas; the canvas does the rotation to landscape.
Arduino_Canvas *canvas = new Arduino_Canvas(NATIVE_W, NATIVE_H, panel, 0, 0, 0);
SPIClass sdSpi(HSPI);       // the display's QSPI driver owns FSPI
}  // namespace

bool boardBegin() {
    touchInit();
    pinMode(PIN_BL, OUTPUT);
    digitalWrite(PIN_BL, HIGH);
    if (!canvas->begin(BOARD_QSPI_HZ)) Serial.println("display init failed");
    canvas->setRotation(BOARD_ROTATION);
    canvas->fillScreen(BLACK);
    canvas->flush();

    Wire.begin(PIN_SDA, PIN_SCL, 400000);
    sdSpi.begin(PIN_SD_SCK, PIN_SD_MISO, PIN_SD_MOSI, -1);
    return SD.begin(PIN_SD_CS, sdSpi, 20000000);
}

Arduino_Canvas *boardCanvas() { return canvas; }

// The panel controller reports touches in native portrait coordinates (x 0..319, y 0..479);
// map them into the rotated landscape canvas.
bool boardTouchPoll(int &x, int &y) {
    static const uint8_t cmd[8] = {0xB5, 0xAB, 0xA5, 0x5A, 0x00, 0x00, 0x00, 0x08};
    Wire.beginTransmission(TOUCH_ADDR);
    Wire.write(cmd, sizeof cmd);
    if (Wire.endTransmission() != 0) return false;
    if (Wire.requestFrom((int)TOUCH_ADDR, 8) != 8) return false;
    uint8_t raw[8];
    for (int i = 0; i < 8; i++) raw[i] = Wire.read();
    if (raw[1] == 0 || raw[1] > 5) return false;                    // number of touch points
    int nx = constrain(((raw[2] & 0x0F) << 8) | raw[3], 0, NATIVE_W - 1);
    int ny = constrain(((raw[4] & 0x0F) << 8) | raw[5], 0, NATIVE_H - 1);
#if BOARD_ROTATION == 1
    x = ny;
    y = NATIVE_W - 1 - nx;
#elif BOARD_ROTATION == 3
    x = NATIVE_H - 1 - ny;
    y = nx;
#else
#error "BOARD_ROTATION must be 1 or 3 (landscape)"
#endif
    return true;
}

void boardCalibrate() {}    // capacitive: nothing to calibrate
#endif  // BOARD_JC3248W535
