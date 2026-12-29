#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  NET_STARTING,     // waiting for the ESP32-C6 co-processor
  NET_NO_C6,        // the C6 did not answer (slave firmware missing or wrong version)
  NET_NO_NETWORKS,  // no wifi.json networks and no built-in one (see problem)
  NET_SCANNING,     // looking for a known network
  NET_CONNECTING,   // joining it
  NET_CONNECTED,    // have an IP address
} net_state_t;

typedef enum { NET_LINK_AUTO, NET_LINK_BLE, NET_LINK_WIFI } net_link_t;  // wifi.json "link"

typedef struct {
  net_state_t state;
  char ssid[33];     // the network joined or being joined
  char ip[16];
  char problem[64];  // what is wrong with wifi.json, if anything
  int8_t rssi;       // only valid when connected
} net_status_t;

// Starts the C6, mounts the SD card, reads /launcher/wifi.json and keeps the screen on the strongest known network,
// all in its own task.
void net_start(void);
void net_get_status(net_status_t *s);
bool net_up(void);
// The network the Pico reports it is on (wifi status). If the screen knows it (wifi.json) and is on another network,
// it switches, so the telnet fall-back can reach the Pico; a failed switch is not retried for 2 minutes.
void net_follow(const char *ssid);
net_link_t net_link_pref(void);

// First-run setup (docs/first-run-setup-design-2026-11-18.md): no /launcher/wifi.json = the setup pages, which write it.
bool net_has_config(void);         // the file is on the card now, and no other system is being set up (newsystem.hpp)
bool net_knows(const char *ssid);  // a network with its password in wifi.json
const char *net_former_name(void);  // while another system is set up: the one this screen belongs to
typedef struct {
  char ble[18], name[32], host[64], pico[16];  // pico: the Pico's IP for the telnet fall-back, "" if not known
  char ssid[33], pass[64];                     // the screen's own network, "" = skipped
} net_setup_t;
// Writes wifi.json (a temporary file, renamed, read back), keeping an existing file's networks (the old file becomes
// wifi.bak). The screen restarts to use it. False with the reason in err.
bool net_save_setup(const net_setup_t *s, char *err, size_t err_len);
// What the Pico said to `name` (the status fetch): ble_addr = the Pico that answered over Bluetooth, "" over telnet.
// A screen with no "ble" adopts that Pico; any screen follows a new name of its own Pico (wifi.json, mDNS).
void net_note_identity(const char *ble_addr, const char *name, const char *host);

#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
#include <string>
// This screen's system (wifi.json "name", "host", "ble"), "" if none; any task.
std::string netSystemName();
std::string netSystemHost();  // "" = unnamed: the mDNS name is amiga-screen-10
std::string netSystemBle();   // the Pico this screen belongs to, "" = none yet
#endif
