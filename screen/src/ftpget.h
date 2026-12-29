// Reading files from the Pico's FTP server (ftpd.c, port 21) over WiFi: whole files in one stream, far faster than
// `lib read`'s 3 KB base64 pieces over Bluetooth (a full list sync took hours that way, 2026-12-13).
#pragma once
#include <stddef.h>
#include <functional>
#include <string>

enum FtpResult { FTP_OK, FTP_NOFILE, FTP_FAIL };

// `path` from the card's root ("/Launcher/library/version.txt"). From byte `start`; sizeOnly: just the file's size.
// `sink` gets the data as it arrives (false stops with FTP_FAIL); `total` the file's size.
// `host`: the Pico's address. The control connection stays open between calls (ftpClose ends it). After a failed connect FTP is not tried again
// for a minute, so a Pico without WiFi costs one timeout, not one per file.
FtpResult ftpRead(const std::string &host, const std::string &path, size_t start, bool sizeOnly,
                  const std::function<bool(const void *, size_t)> &sink, size_t *total);
// The names of a folder's files, one LIST line each ("/C64"); FTP_NOFILE: no such folder.
FtpResult ftpList(const std::string &host, const std::string &path, std::string &out);
void ftpClose();
