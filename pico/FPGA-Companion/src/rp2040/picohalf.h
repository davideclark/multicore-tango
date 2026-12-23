// picohalf.h: the two halves of the Pico's own flash (docs/pico-updates.md, tools/pico_partitions.json)
#ifndef PICOHALF_H
#define PICOHALF_H
#include <stdbool.h>
#include <stdint.h>
#define PICO_HALF_ROOM 0x1f0000u
// the half this firmware runs from: 0 A, 1 B, -1 the flash is not divided
int pico_half(void);
// checksum of the first len bytes of the running or the other half, as if the firmware there were confirmed (as it is in an update file)
uint32_t pico_half_crc(bool other, uint32_t len);
// the firmware there has a version; and is it still on trial (written, not confirmed)?
bool pico_half_version(bool other, int *major, int *minor);
bool pico_half_trial(bool other);
// the version of a firmware from its first 4096 bytes; false: not a firmware for these halves, or marked as on trial already
bool pico_image_version(const uint8_t *first, int *major, int *minor);
/* The chip's flash can't be read while it is changed, so everything stands still: 45 ms for erasing 4 KB, and USB devices, a stick too, go to
 * sleep after 3 ms without a sign of life. So: erase what isn't empty (true: something was; restart the Pico before using the stick), and
 * only then read the stick and write, a page (under 1 ms) at a time. */
bool pico_half_erase(uint32_t len, bool *failed, void (*progress)(uint32_t, uint32_t));
// 4096 bytes into the other, empty half, compared; the first piece is marked as on trial
bool pico_half_write(uint32_t at, uint8_t *data);
// the other half holds no firmware any more (without erasing)
bool pico_half_forget(void);
// restart into the other half, for a trial: unless it confirms itself in time, the next start is this half again
void pico_half_start(void);
// this firmware works: keep it. buf: 4096 bytes
bool pico_half_confirm(uint8_t *buf);
// for "version"
void pico_half_report(char *out, int size);
// a firmware broken on purpose for tests (tools/build_pico.py --fault): 1 hangs at once, 2 crashes, 3 never confirms itself; 0: none
int pico_half_fault(void);
#endif
