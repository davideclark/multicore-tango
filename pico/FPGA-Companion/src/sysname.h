#ifndef SYSNAME_H
#define SYSNAME_H

#include <stdbool.h>
#include <stddef.h>

// The system's name (docs/first-run-setup-design-2026-11-18.md in the amiga-tango repo): a display name the user
// gives on the screen ("Lounge Amiga", [NETWORK] NAME) and the hostname made from it (lounge-amiga, [NETWORK]
// HOSTNAME), answered as <hostname>.local and advertised over Bluetooth. Unnamed (no NAME) = "Amiga Tango Pico"
// and amiga-pico (or a HOSTNAME set by hand), as before.

#define SYSNAME_MAX 20        // display name, characters
#define SYSNAME_HOST_MAX 63   // a DNS label

// after config.ini has been read: take the name from it and advertise it
void sysname_load(void);

// copies of the current names; display is "" while unnamed. Any thread.
void sysname_get(char display[SYSNAME_MAX + 1], char host[SYSNAME_HOST_MAX + 1]);
bool sysname_named(void);

// check, save in config.ini (created if missing), apply to mDNS and Bluetooth at once.
// Returns 0, or -1 with a reason in err.
int sysname_set(const char *display, char *err, size_t err_len);

#endif
