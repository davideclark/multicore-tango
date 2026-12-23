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
void rescue_advice(const char *a, const char *b, const char *c);
int rescue_erase(uint32_t addr);
int rescue_write(uint32_t addr, const uint8_t page[256]);
int rescue_crc(uint32_t addr, uint32_t len, uint32_t *crc);
uint32_t rescue_crc32(uint32_t crc, const uint8_t *p, size_t n);
// usbstick.c. mount: afresh if again (another stick may be in)
int usbstick_mount(bool again);
// len bytes of an open file (from where it stands) into the flash, 64 KB at a time: erase, write, compare; buf 4096 bytes. NULL or what went wrong
const char *usbstick_put(void *file, uint32_t addr, uint32_t len, uint8_t *buf, uint32_t *crc, void (*progress)(uint32_t done, uint32_t len));
// update.c: "update", "update start <release>"; true: go to the rescue core now
bool update_cmd(const char *args, char *out, int size);
// what is on the stick, for the menu (text: 81 bytes); NULL or what is wrong with it
const char *update_look(int *release, char *text);
void update_run(void *);        // a task, in the rescue core
bool update_busy(void);
void usbstick_cmd(const char *args, char *out, int size);      // usbstick.c
void rescue_flash_cmd(const char *args, char *out, int size);
#endif
