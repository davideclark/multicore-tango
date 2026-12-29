#include "catalog.h"

#include <SD.h>

#include "touch.h"

char *slurp(const char *path, size_t &len) {
    File f;
    {
        TouchBusGuard g;
        f = SD.open(path);
        if (!f) return nullptr;
        len = f.size();
    }
    char *b = (char *)ps_malloc(len + 1);
    if (b) {
        // in chunks, so the touch task gets the bus between them
        for (size_t got = 0; got < len;) {
            TouchBusGuard g;
            size_t n = f.read((uint8_t *)b + got, min((size_t)4096, len - got));
            if (!n) break;
            got += n;
        }
        b[len] = 0;
    }
    TouchBusGuard g;
    f.close();
    return b;
}

String entryPath(const Section &s, uint16_t id, const char *ext) {
    char p[64];
    snprintf(p, sizeof p, "/launcher/%s/%02u/%04u%s", s.dir, id / 100, id, ext);
    return p;
}

bool loadSection(Section &s) {
    s.entries.clear();
    free(s.buf);
    s.buf = nullptr;
    size_t len;
    s.buf = slurp((String("/launcher/") + s.dir + ".idx").c_str(), len);
    if (!s.buf) return false;
    // id TAB title TAB flags TAB disks TAB folder, one entry per line
    for (char *p = s.buf; *p;) {
        char *eol = strchr(p, '\n');
        if (eol) *eol = 0;
        char *f[6] = {p, nullptr, nullptr, nullptr, nullptr, nullptr};
        int n = 1;
        for (char *q = p; n < 6 && (q = strchr(q, '\t')); ) { *q++ = 0; f[n++] = q; }
        if (n >= 5) s.entries.push_back({(uint16_t)atoi(f[0]), f[1], f[2], (uint16_t)atoi(f[3]), f[4], f[5] ? f[5] : ""});
        if (!eol) break;
        p = eol + 1;
    }
    return true;
}
