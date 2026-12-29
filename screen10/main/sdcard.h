#pragma once
#include <stdbool.h>
#include <stddef.h>

#ifndef SD_ROOT  // the PC test has its own (test/run.py)
#define SD_ROOT "/sdcard"
#endif

#ifdef __cplusplus
extern "C" {
#endif

// Mounts the microSD card at /sdcard (FAT, never formatted by us). shared: esp_hosted already set up the SDMMC
// controller for the C6 (call after esp_hosted_init()); false only when the C6 link failed. True if it mounted.
bool sd_mount(bool shared);
// -1 not tried yet, 0 failed, 1 mounted
int sd_status(void);
// One line for the screen: "SD: 29.7 GB, /launcher has 12 entries", or why it did not mount.
const char *sd_info(void);

#ifdef __cplusplus
}
#endif
