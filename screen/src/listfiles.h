// Shared by the lists this screen copies (libsync.cpp: the Amiga's; multisync.cpp): reading the Pico's card,
// writing this screen's, and the lists' file formats. Whoever reads or sends holds a ListScope (one FTP connection,
// static buffers).
#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>
#include <algorithm>
#include <functional>
#include <map>
#include <vector>

#include "artsize.h"
#include "pico.h"

const size_t ICON_BYTES = ART_ICON_W * ART_ICON_H * 2;

struct Buf {
    char *p = nullptr;
    size_t n = 0, cap = 0;
    Buf() {}
    Buf(const Buf &) = delete;
    ~Buf() { free(p); }
    bool add(const void *d, size_t k) {
        if (n + k + 1 > cap) {
            size_t c = std::max(cap * 2, n + k + 1 + 4096);
            char *q = (char *)ps_realloc(p, c);
            if (!q) return false;
            p = q;
            cap = c;
        }
        memcpy(p + n, d, k);
        n += k;
        p[n] = 0;
        return true;
    }
    void clear() { n = 0; if (p) p[0] = 0; }
};

// Which list the calls below mean: the Amiga's unless a ListScope says otherwise.
struct ListPlace { const char *folder, *command; };
extern const ListPlace AMIGA_LIST, ACORN_LIST;
struct ListScope {
    explicit ListScope(const ListPlace &p, uint32_t waitMs = UINT32_MAX);    // one at a time: a Play saves too
    ~ListScope();
    const ListPlace *was;
    bool mine;                      // false: still in use after waitMs, don't go on
};
void listFilesBegin(Pico &pico);

enum ReadResult { RD_OK, RD_NOFILE, RD_NOLIST, RD_FAIL };
ReadResult remoteRead(const String &rel, Buf &out, size_t start = 0, size_t *total = nullptr);
ReadResult remoteReadFtp(const String &rel, Buf &out);       // a whole file by FTP only; RD_FAIL: no FTP now
bool writeFile(const String &path, const char *d, size_t n);
bool exists(const String &path);
bool writeIcon(const char *sec, uint16_t id, const char *d, size_t n);
String ascii(const char *s);
String squeeze(const String &s);
bool str(JsonVariantConst v);
struct Versions {
    long top = -1;
    std::map<String, long> keys;
};

void parseVersions(const char *t, Versions &v);
void writeVersions(const String &path, const Versions &v);
struct Line { uint16_t entry; long rev; const char *json; size_t len; };
void splitLines(char *t, std::vector<Line> &out);
// a record into the list, at the rev it was read at. r: the Pico's OK / ERROR line; false: not sent (err)
bool sendRecord(const char *section, uint16_t entry, char letter, const String &body, long rev, String &r, String &err);
// When only a few titles changed: each alone ("lib get"), patched into this screen's letter files under `loc`, which go
// to `process`. False: copy whole letter files instead.
bool quickSync(const char *loc, const Versions &remote, const Versions &local, size_t &logEnd,
               const std::function<void(const String &, Buf &)> &process);
