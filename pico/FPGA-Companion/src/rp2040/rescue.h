// rescue.h: the rescue core, see rescue.c
#ifndef RESCUE_H
#define RESCUE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#define RESCUE_ID 0xc0          // its byte behind the status reply
bool rescue_enter(void);
bool rescue_here(void);
void rescue_text(int row, int col, const char *s);
int rescue_erase(uint32_t addr);
int rescue_write(uint32_t addr, const uint8_t page[256]);
int rescue_crc(uint32_t addr, uint32_t len, uint32_t *crc);
uint32_t rescue_crc32(uint32_t crc, const uint8_t *p, size_t n);
void usbstick_cmd(const char *args, char *out, int size);      // usbstick.c
void rescue_flash_cmd(const char *args, char *out, int size);
#endif
