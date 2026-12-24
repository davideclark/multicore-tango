/* The master title list on the Tang's card (lib.c, amiga-tango 2026-12-07) */
#ifndef LIB_H
#define LIB_H

#include <stdbool.h>
#include <stddef.h>

typedef void (*lib_out_fn)(void *ctx, const char *s);

/* the shell's "lib ..." (args: everything after "lib") */
void lib_command(const char *args, lib_out_fn out, void *ctx);

/* at power-on, after the card is mounted: finishes or drops a change a power cut interrupted */
void lib_boot(void);              /* the Amiga's list */
void lib_boot_acorn(void);

/* the title a floppy image belongs to ("games/1583"), from the list: 1 found, 0 not in the list,
   -1 there is no list on the card (the caller may use something older) */
int lib_disk_title(const char *path, char *title, size_t n);

#endif
