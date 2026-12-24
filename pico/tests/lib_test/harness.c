/* tools/lib_test: drives lib.c (and favs.c) on the PC with commands on stdin, prints what they do. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lib.h"
#include "favs.h"
#include "sdc.h"

int stub_fail_write = 0;

static void out(void *ctx, const char *s) { (void)ctx; for(; *s; s++) if(*s != '\r') putchar(*s == '\t' ? '|' : *s); }

/* "\t" and "\n" in a script line stand for a tab and a line end */
static void unescape(char *s) {
  char *d = s;
  for(; *s; s++) {
    if(s[0] == '\\' && s[1] == 't') { *d++ = '\t'; s++; }
    else if(s[0] == '\\' && s[1] == 'n') { *d++ = '\n'; s++; }
    else *d++ = *s;
  }
  *d = 0;
}

int main(void) {
  static char line[70000];
  while(fgets(line, sizeof line, stdin)) {
    line[strcspn(line, "\r\n")] = 0;
    if(!line[0] || line[0] == '#') continue;
    printf("> %.100s\n", line);
    char a[512];
    unsigned n;
    if(!strncmp(line, "lib", 3)) lib_command(line + 3, out, NULL);
    else if(!strncmp(line, "fav", 3)) favs_command(line + 3, out, NULL);
    else if(!strcmp(line, "boot")) lib_boot();
    else if(!strcmp(line, "boot acorn")) lib_boot_acorn();
    else if(!strncmp(line, "disk ", 5)) {
      char t[32];
      int r = lib_disk_title(line + 5, t, sizeof t);
      if(r == 1) printf("TITLE %s\n", t); else printf("NONE %d\n", r);
    } else if(sscanf(line, "mkdir %511s", a) == 1) f_mkdir(a);
    else if(sscanf(line, "write %511s", a) == 1) {            /* write <path> <content...> */
      char *c = line + 6 + strlen(a);
      if(*c == ' ') c++;
      unescape(c);
      FILE *f = fopen(a, "wb");
      if(!f) puts("CANNOT WRITE"); else { fputs(c, f); fclose(f); }
    } else if(sscanf(line, "cat %511s", a) == 1) {
      FILE *f = fopen(a, "rb");
      if(!f) puts("NO FILE");
      else { int ch; while((ch = fgetc(f)) != EOF) putchar(ch == '\t' ? '|' : ch); fclose(f); }
    } else if(sscanf(line, "exists %511s", a) == 1) {
      FILINFO fi;
      puts(f_stat(a, &fi) == FR_OK ? "YES" : "NO");
    } else if(sscanf(line, "failwrite %u", &n) == 1) stub_fail_write = (int)n;
    else printf("?? %s\n", line);
  }
  return 0;
}
