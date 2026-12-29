// Receiving one title's files from the web launcher (web/server.py, "Add / update title") over WiFi, into
// /sdcard/launcher/. HTTP on port 80, announced by mDNS as amiga-screen-10.local:
//   GET  /info                            {"screen": ..., "uploads": true|false}; no key needed
//   PUT  /file?path=<p>[&offset=<n>]      the body is the file (written to <p>.up, then renamed into place), or with
//                                         offset the bytes at that position (an icon slot in a pack)
//   GET  /sum?path=<p>                    "<size> <crc32>" (zlib's CRC-32), to check what was sent
//   POST /reload?section=<dir>            read that section's index again and reopen its icon packs
// PUT, POST and /sum need the X-Key header (esp32/src/upload_key.h, tools/make_upload_key.py); paths stay inside
// /launcher/, and wifi.json and overrides.json (this screen's own) are never written.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

void upload_start(void);

#ifdef __cplusplus
}
#endif
