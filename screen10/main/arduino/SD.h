// The Arduino SD calls the shared parts make, on this screen's card (mounted at SD_ROOT). Paths come as "/launcher/...".
#pragma once
#include <Arduino.h>
#include <sys/stat.h>
#include <unistd.h>

#include "sdcard.h"

constexpr const char *FILE_READ = "rb", *FILE_WRITE = "wb", *FILE_APPEND = "ab";
inline String sdPath(const String &p) { return p.startsWith(SD_ROOT) ? p : String(SD_ROOT) + p; }

class File {
 public:
  File(FILE *f = nullptr) : f_(f) {}
  explicit operator bool() const { return f_; }
  size_t size() { long at = ftell(f_); fseek(f_, 0, SEEK_END); long n = ftell(f_); fseek(f_, at, SEEK_SET); return n; }
  bool seek(size_t at) { return fseek(f_, (long)at, SEEK_SET) == 0; }
  size_t read(uint8_t *d, size_t n) { return fread(d, 1, n, f_); }
  size_t write(const uint8_t *d, size_t n) { return fwrite(d, 1, n, f_); }
  void close() { if (f_) fclose(f_); f_ = nullptr; }  // by whoever opened it: copies share the file

 private:
  FILE *f_;
};
struct SdShim {
  File open(const String &p, const char *mode = FILE_READ) { return File(fopen(sdPath(p).c_str(), !strcmp(mode, "r+") ? "r+b" : mode)); }
  bool exists(const String &p) { struct stat st; return stat(sdPath(p).c_str(), &st) == 0; }
  bool remove(const String &p) { return unlink(sdPath(p).c_str()) == 0; }
  bool rename(const String &a, const String &b) { return ::rename(sdPath(a).c_str(), sdPath(b).c_str()) == 0; }
  bool mkdir(const String &p) { return ::mkdir(sdPath(p).c_str(), 0777) == 0; }
};
inline SdShim SD;
