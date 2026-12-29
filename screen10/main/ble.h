// Bluetooth LE to the Pico through the ESP32-C6: NimBLE runs on the P4 and talks HCI to the C6's controller over the
// ESP-Hosted SDIO link (VHCI). The Pico offers the Nordic UART layout as "Amiga Tango Pico" (as in
// esp32/src/blelink.cpp, the S3 screens' client): write a command line to RX, the reply comes as TX notifications.
// pico.c puts the shell protocol on top.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Call after esp_hosted_connect_to_slave(). Starts the NimBLE host task and waits for it to sync with the C6.
bool ble_start(void);
bool ble_ready(void);

// Find the Pico (the cached address, else a scan for its service), connect, discover, subscribe.
// `want` may name an address ("88:a2:9e:5b:a9:f7") to use without scanning, or be NULL/"".
bool ble_connect(const char *want, char *err, size_t err_len);
bool ble_connected(void);
void ble_disconnect(void);

// Write to the Pico in MTU-sized pieces. False if the link is down or a write fails.
bool ble_write(const char *data, size_t len);
// Moves what has arrived so far to the end of `buf` (NUL-terminated, at most cap-1 bytes in all); returns the new length.
size_t ble_take(char *buf, size_t len, size_t cap);

// First-run setup: every Pico in range (the UART service), strongest first, from an active scan of `seconds`.
// Blocking; no command may run meanwhile (a connection is dropped first). Returns how many were put in `out`.
typedef struct {
  char address[18];
  char name[32];  // the scan response's name ("Amiga Tango Pico" if none came)
  bool named;     // the manufacturer data's flag; older Pico firmware has none: unnamed
  int rssi;
} ble_pico_ad_t;
int ble_scan_picos(ble_pico_ad_t *out, int max, int seconds);
// Talk to this Pico from now on (setup picked it): drops a connection to another one.
void ble_set_target(const char *address);

const char *ble_address(void);  // the Pico's address once known, "" before
// Timings of the last connect, for the log
typedef struct { uint32_t scan_ms, connect_ms, discover_ms; } ble_timing_t;
ble_timing_t ble_last_timing(void);

#ifdef __cplusplus
}
#endif
