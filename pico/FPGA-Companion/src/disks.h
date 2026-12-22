// "My disks": the shell commands the touch screens use for named, saved floppy disks (disks.c).
#ifndef DISKS_H
#define DISKS_H

typedef void (*disks_out_fn)(void *ctx, const char *s);

// ls [<dir>]: the files in /sd/<dir> (default: the card's root), one per line, folders end in '/'
void disks_ls(const char *args, disks_out_fn out, void *ctx);
// drives: what each drive holds, "<n>: <path on the card>" or "<n>: -"
void disks_drives(disks_out_fn out, void *ctx);
// newdisk <name>: a new formatted, empty 880K floppy /sd/Saved/<name>.adf (volume name <name>)
void disks_new(const char *args, disks_out_fn out, void *ctx);

#endif
