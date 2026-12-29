#include "shared.hpp"

#include "../../screen/src/listfiles.h"
#include "../../screen/src/touch.h"
#include "../../screen/src/wifinet.h"
#include "net.h"
#include "pico.h"
#include "picocmd.hpp"
#include "picofavs.hpp"

Pico pico;

// ---- the small screens' Pico class, over this screen's link
void Pico::begin() {}
void Pico::close() { picoClose(); }
void Pico::retryBle() { pico_retry_ble(); }
bool Pico::command(const String &line, std::vector<String> &lines, String &err, uint32_t timeoutMs, const LineFn &onLine) {
  std::vector<std::string> l;
  std::string e;
  bool ok = picoCmd(line, l, e, timeoutMs, onLine ? [&](const std::string &s) { onLine(String(s)); } : ::LineFn());
  lines = toStrings(l);
  err = e;
  return ok;
}

std::vector<String> toStrings(const std::vector<std::string> &v) { return std::vector<String>(v.begin(), v.end()); }

// ---- the rest of what they call
bool wifiUp() { return net_up(); }
bool isFav(const String &title);  // screen/src/picofavs.h: its header and picofavs.hpp don't go together
bool isFav(const String &title) { return isFav(static_cast<const std::string &>(title)); }
void favsFetch(Pico &) { favsFetch(); }
void touchBusLock() {}          // the small screens' card and touch panel share a bus; not here
void touchBusUnlock() {}

AmigaListGuard::AmigaListGuard() : scope(new ListScope(AMIGA_LIST)) {}
AmigaListGuard::~AmigaListGuard() { delete static_cast<ListScope *>(scope); }

void sharedBegin() {
  machinesBegin(pico);
  listFilesBegin(pico);
  multisyncBegin();
}
