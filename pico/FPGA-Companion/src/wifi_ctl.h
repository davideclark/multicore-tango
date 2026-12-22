/*
  wifi_ctl.h

  The 'wifi' command of the command shell (telnet now, Bluetooth later): look at the WiFi
  state, the saved networks and the networks in range. Output goes through a callback, not a
  socket, so any transport can use it. Nothing here writes to the Amiga's serial port.
*/

#ifndef WIFI_CTL_H
#define WIFI_CTL_H

#include <stdbool.h>

typedef void (*wifi_out_fn)(void *ctx, const char *s);

// args is the rest of the command line after the word "wifi" (leading spaces allowed).
// Every reply line ends in \r\n.
void wifi_ctl_command(const char *args, wifi_out_fn out, void *ctx);

// Once at WiFi start-up, before any shell command: the WiFi log and the join lock.
void wifi_ctl_init(void);

// The keeper: joins the strongest saved network in range now, and again whenever the link drops
// (after a grace period in which the chip may rejoin by itself), with growing pauses while none
// works. Started at boot when config.ini has saved networks, or by the first 'wifi join'. Safe to
// call twice.
void wifi_ctl_keeper_start(void);

// Set while a shell command waits for the keeper to stop; wifi_join() in mcu_hw.c gives up on it.
extern volatile bool wifi_ctl_join_abort;

// One line for the WiFi log ('wifi log', the last WIFI_LOG_LINES events in RAM, with the time of
// day once SNTP has set it); also printed on the debug port as "WiFi: ...".
void wifi_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#endif // WIFI_CTL_H
