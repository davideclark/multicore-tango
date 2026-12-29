// Receiving one title's files from the web launcher (web/server.py, "Add / update title") over WiFi, into /launcher/.
// The same requests as the 10" screen (esp32p4/main/upload.h), HTTP on port 80, announced by mDNS as
// amiga-screen-c.local (capacitive JC3248W535) or amiga-screen-r.local (resistive JC4827W543):
//   GET  /info                            {"screen": ..., "uploads": true}; no key needed
//   PUT  /file?path=<p>[&offset=<n>]      the body is the file (written to <p>.up, then renamed into place), or with
//                                         offset the bytes at that position (an icon slot in a pack)
//   GET  /sum?path=<p>                    "<size> <crc32>" (zlib's CRC-32), to check what was sent
//   POST /reload?section=<dir>            read that section's index again and reopen its icon pack
// PUT, POST and /sum need the X-Key header (upload_key.h, tools/make_upload_key.py); paths stay inside /launcher/, and
// wifi.json and overrides.json (this screen's own) are never written. Requests are served from loop(), like the UI,
// so a reload happens at once and SD access takes the touch bus lock as everything else does.
#pragma once

void uploadTick();  // call every loop: starts the server once WiFi is up, then serves requests
