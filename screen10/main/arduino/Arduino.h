// As much of the Arduino library as the parts shared with the small screens need (screen/src: machines, listfiles, multisync,
// play), on ESP-IDF. String is a std::string with Arduino's methods, so the 10" pages' own std::string code takes it as it is.
#pragma once
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "esp_heap_caps.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

class String : public std::string {
 public:
  String() {}
  String(const char *s) : std::string(s ? s : "") {}
  String(const std::string &s) : std::string(s) {}
  String(std::string &&s) : std::string(std::move(s)) {}
  explicit String(char c) : std::string(1, c) {}
  explicit String(int n) : std::string(std::to_string(n)) {}
  explicit String(unsigned n) : std::string(std::to_string(n)) {}
  explicit String(long n) : std::string(std::to_string(n)) {}
  explicit String(unsigned long n) : std::string(std::to_string(n)) {}
  explicit String(long long n) : std::string(std::to_string(n)) {}
  explicit String(unsigned long long n) : std::string(std::to_string(n)) {}

  int indexOf(char c, size_t from = 0) const { return at(find(c, from)); }
  int indexOf(const String &s, size_t from = 0) const { return at(find(s, from)); }
  int lastIndexOf(char c) const { return at(rfind(c)); }
  int lastIndexOf(const String &s) const { return at(rfind(s)); }
  bool startsWith(const String &s) const { return compare(0, s.size(), s) == 0; }
  bool endsWith(const String &s) const { return size() >= s.size() && compare(size() - s.size(), s.size(), s) == 0; }
  bool equalsIgnoreCase(const String &s) const { return strcasecmp(c_str(), s.c_str()) == 0; }
  String substring(size_t a) const { return substring(a, size()); }
  String substring(size_t a, size_t b) const {
    if (a > b) std::swap(a, b);
    a = std::min(a, size());
    return String(substr(a, std::min(b, size()) - a));
  }
  char charAt(size_t i) const { return i < size() ? (*this)[i] : 0; }
  long toInt() const { return atol(c_str()); }
  bool isEmpty() const { return empty(); }
  void trim() {
    size_t a = 0, b = size();
    while (a < b && isspace((unsigned char)(*this)[a])) a++;
    while (b > a && isspace((unsigned char)(*this)[b - 1])) b--;
    assign(substr(a, b - a));
  }
  void toLowerCase() { for (char &c : *this) c = tolower((unsigned char)c); }
  void toUpperCase() { for (char &c : *this) c = toupper((unsigned char)c); }
  void replace(const String &a, const String &b) {
    if (a.empty()) return;
    for (size_t i = 0; (i = find(a, i)) != npos; i += b.size()) std::string::replace(i, a.size(), b);
  }
  void remove(size_t i) { if (i < size()) erase(i); }
  void remove(size_t i, size_t n) { if (i < size()) erase(i, n); }
  bool concat(const char *s) { append(s); return true; }
  bool concat(const char *s, size_t n) { append(s, n); return true; }

  String &operator+=(const std::string &s) { append(s); return *this; }
  String &operator+=(const char *s) { append(s ? s : ""); return *this; }
  String &operator+=(char c) { push_back(c); return *this; }
  String &operator+=(int n) { append(std::to_string(n)); return *this; }
  String &operator+=(unsigned n) { append(std::to_string(n)); return *this; }
  String &operator+=(long n) { append(std::to_string(n)); return *this; }
  String &operator+=(unsigned long n) { append(std::to_string(n)); return *this; }
  String &operator+=(long long n) { append(std::to_string(n)); return *this; }
  String &operator+=(unsigned long long n) { append(std::to_string(n)); return *this; }

 private:
  static int at(size_t p) { return p == npos ? -1 : (int)p; }
};
// A String and anything += takes, either way round. One template: always an exact match, so never in doubt with std::string's own.
template <class T> concept IsString = std::is_same_v<std::remove_cvref_t<T>, String>;
template <class A, class B>
  requires((IsString<A> || IsString<B>) && requires(String s, A &&a, B &&b) { s += a; s += b; })
String operator+(A &&a, B &&b) {
  String o;
  o += a;
  o += b;
  return o;
}

inline uint32_t millis() { return (uint32_t)(esp_timer_get_time() / 1000); }
inline void delay(uint32_t ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }
inline void *ps_malloc(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM); }
inline void *ps_realloc(void *p, size_t n) { return heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM); }

struct SerialShim {
  template <class... A> void printf(const char *f, A... a) { ::printf(f, a...); }
  void println(const char *s) { puts(s); }
};
inline SerialShim Serial;
