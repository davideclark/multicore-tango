// Client for the Pico's command shell, the same text protocol as esp32/src/pico.cpp and web/server.py, over two links:
// Bluetooth LE (ble.c, needs no WiFi) and telnet (port 23). One command at a time; the Pico serves one client per link.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PICO_HOST_DEFAULT "amiga-pico.local"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  PICO_LINK_AUTO,  // Bluetooth first; telnet if the Pico cannot be reached over Bluetooth
  PICO_LINK_BLE,   // Bluetooth only
  PICO_LINK_WIFI,  // telnet only
} pico_link_t;

void pico_init(void);
// The telnet address; it differs per WiFi network (net.cpp sets it on each join).
void pico_set_host(const char *host);
// Which link to use (wifi.json "link"), and optionally the Pico's Bluetooth address (wifi.json "ble") to skip the scan.
void pico_set_link(pico_link_t link, const char *ble_address);
// The link the last command used, for the footer: "Bluetooth", "WiFi" or "" before any.
const char *pico_link_used(void);

// Sends `line`; `reply` gets the reply text (echo and prompt removed, lines separated by '\n').
// Returns false with the reason in `err` on a connection or timeout error. A command that may have reached the Pico is
// never resent (a repeated mount or reset is not harmless); only a failure before anything was sent is retried, or
// moved from Bluetooth to telnet.
bool pico_command(const char *line, char *reply, size_t reply_len, char *err, size_t err_len, uint32_t timeout_ms);

// The same, with each reply line passed to on_line as soon as it arrives (Bluetooth only; over telnet nothing comes
// early). `reply` still holds the whole reply. For long commands that report progress (a WiFi join's retries).
typedef void (*pico_line_fn)(const char *line, void *ctx);
bool pico_command_lines(const char *line, char *reply, size_t reply_len, char *err, size_t err_len, uint32_t timeout_ms,
                        pico_line_fn on_line, void *ctx);

// The Pico's network address as telnet would use it (the learned one, else the host name), for FTP.
void pico_address(char *out, size_t n);

// The address the Pico reported for itself (`wifi status` over Bluetooth): telnet uses it from then on.
void pico_learn_address(const char *ip);

// Holds the link for the calling task: a check and the command it is for go out together (picocmd.cpp).
void pico_lock(void);
void pico_unlock(void);

// After a change of machine: Bluetooth at once again, not telnet for the rest of the minute.
void pico_retry_ble(void);

// Hang up the Bluetooth session (the Pico serves one client at a time).
void pico_close(void);

#ifdef __cplusplus
}
#endif
