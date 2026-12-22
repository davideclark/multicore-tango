// favs.h: favourite titles, one list per system on the Tang's card, shared by every client (amiga-tango).
#ifndef FAVS_H
#define FAVS_H

#include <stdbool.h>

typedef void (*favs_out_fn)(void *ctx, const char *s);

// the shell command: fav, fav add|remove <section>/<number>; args is the rest of the line after "fav"
void favs_command(const char *args, favs_out_fn out, void *ctx);

#endif
