// The WHDLoad launch floppy, Launcher/whdlaunch.adf (whdlaunch.c): the "whd" shell command.
#ifndef WHDLAUNCH_H
#define WHDLAUNCH_H

typedef void (*whdlaunch_out_fn)(void *ctx, const char *s);

// whd <drawer> <slave> [<arg>...]: write that game's start line into the launch floppy (made if missing)
void whdlaunch_command(const char *args, whdlaunch_out_fn out, void *ctx);
// whddone <floppy>: "whddone: done|not done|unknown", the slave update floppy's done marker
void whdlaunch_done_command(const char *args, whdlaunch_out_fn out, void *ctx);

#endif
