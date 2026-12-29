#include <ctype.h>
#include "picofetch.hpp"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include <string.h>

#include "ble.h"
#include "net.h"
#include "pico.h"
#include "picocmd.hpp"
#include "play.hpp"

namespace {
SemaphoreHandle_t lock_;
void initLock() {
  if (!lock_) lock_ = xSemaphoreCreateMutex();
}

// ---- WiFi ----
volatile FetchState wState = FETCH_IDLE;
volatile bool wScanning = false;
PicoWifi wData;
bool wantScan;
std::string network;

void wifiTask(void *) {
  std::vector<std::string> lines;
  std::string err;
  PicoWifi next;
  bool ok = true;
  // who the Pico is (`name`; older firmware: unknown command, ignored): adopt it, or follow its new name
  if (picoCmd("name", lines, err)) {
    std::string nm, host;
    for (const std::string &l : lines) {
      if (startsWith(l, "name: ")) nm = l.substr(6);
      else if (startsWith(l, "host: ")) host = l.substr(6);
    }
    if (!host.empty()) net_note_identity(strcmp(pico_link_used(), "Bluetooth") == 0 ? ble_address() : "", nm.c_str(), host.c_str());
  } else ok = false;
  if (ok && picoCmd("wifi status", lines, err)) {
    next.status = wifiparse::parseStatus(lines);
    next.haveStatus = next.status.known;
  } else ok = false;
  if (ok && picoCmd("wifi list", lines, err)) {
    next.saved = wifiparse::parseList(lines);
    next.haveSaved = true;
  } else ok = false;
  if (ok && wantScan) {
    if (picoCmd("wifi scan", lines, err, 20000)) {
      next.found = wifiparse::parseScan(lines);
      next.haveScan = true;
    } else ok = false;
  }
  picoClose();  // free the Pico's single Bluetooth/telnet slot, like every other operation
  // its address for the telnet fall-back (it gets its own DHCP lease on every network), as the S3 screens learn it
  if (next.haveStatus && next.status.connected && !next.status.ip.empty()) pico_learn_address(next.status.ip.c_str());
  // and the screen's own WiFi follows the Pico's network when it knows it
  if (next.haveStatus && next.status.connected && !next.status.ssid.empty()) net_follow(next.status.ssid.c_str());

  xSemaphoreTake(lock_, portMAX_DELAY);
  // the footer's network needs only the status, so a later command that failed does not keep it stale
  if (next.haveStatus) network = next.status.connected ? next.status.ssid : "no WiFi";
  if (ok) {
    if (!next.haveScan && wData.haveScan) {  // keep the scan of an earlier fetch when this one did not ask for one
      next.found = wData.found;
      next.haveScan = true;
    }
    wData = next;
  } else {
    wData.error = err.empty() ? std::string("the Pico did not answer") : err;
  }
  if (ok)
    ESP_LOGI("picofetch", "wifi: the Pico is %s%s", next.haveStatus && next.status.connected ? "on " : "",
             next.haveStatus ? (next.status.connected ? next.status.ssid.c_str() : "not connected") : "(no status)");
  else
    ESP_LOGW("picofetch", "wifi fetch failed (%s): %s", next.haveStatus ? "status read" : "no status",
             wData.error.c_str());
  wScanning = false;
  wState = ok ? FETCH_DONE : FETCH_FAILED;
  xSemaphoreGive(lock_);
  vTaskDelete(nullptr);
}

// ---- controllers ----
volatile FetchState pState = FETCH_IDLE;
PicoPads pData;

void padsTask(void *) {
  std::vector<std::string> lines;
  std::string err;
  bool ok = picoCmd("bt list", lines, err);
  picoClose();
  padparse::List l;
  if (ok) {
    l = padparse::parseList(lines);
    if (!l.answered) {
      ok = false;
      err = "the Pico does not know 'bt list' (older firmware?)";
    }
  }
  xSemaphoreTake(lock_, portMAX_DELAY);
  if (ok) {
    pData.list = l;
    pData.have = true;
    pData.error.clear();
  } else {
    pData.error = err.empty() ? std::string("the Pico did not answer") : err;
  }
  pState = ok ? FETCH_DONE : FETCH_FAILED;
  xSemaphoreGive(lock_);
  vTaskDelete(nullptr);
}

// ---- My disks ----
volatile FetchState dState = FETCH_IDLE;
PicoDisks dData;

void disksTask(void *) {
  std::vector<std::string> lines;
  std::string err;
  diskparse::Listing l;
  diskparse::Drives d;
  bool ok = picoCmd(std::string("ls ") + diskparse::SAVED_DIR, lines, err);
  if (ok) {
    l = diskparse::parseLs(lines);
    if (!l.answered) {
      ok = false;
      err = lines.empty() ? std::string("no reply") : lines.back();  // an older Pico: "ERROR: unknown command"
    }
  }
  if (ok && picoCmd("drives", lines, err)) {
    d = diskparse::parseDrives(lines);
    if (!d.answered) ok = false, err = "the Pico does not know 'drives' (older firmware?)";
  } else ok = false;
  int wp = -1;  // a bare `set` lists the options: "... P=1 ..."
  if (ok && picoCmd("set", lines, err))
    for (const std::string &s : lines)
      for (size_t at = s.find("P="); at != std::string::npos; at = s.find("P=", at + 2))
        if ((at == 0 || s[at - 1] == ' ') && at + 2 < s.size()) wp = s[at + 2] == '0' ? 0 : 1;
  int nd = -1;  // ... "D=1 ...": the drives the Amiga has now
  if (ok)
    for (const std::string &s : lines)
      for (size_t at = s.find("D="); at != std::string::npos; at = s.find("D=", at + 2))
        if ((at == 0 || s[at - 1] == ' ') && at + 2 < s.size() && isdigit((unsigned char)s[at + 2])) nd = s[at + 2] - '0' + 1;
  picoClose();
  xSemaphoreTake(lock_, portMAX_DELAY);
  if (ok) {
    dData.list = l;
    dData.drives = d;
    dData.writeProtect = wp;
    dData.driveCount = nd;
    dData.have = true;
    dData.error.clear();
  } else {
    dData.error = err.empty() ? std::string("the Pico did not answer") : err;
  }
  dState = ok ? FETCH_DONE : FETCH_FAILED;
  xSemaphoreGive(lock_);
  vTaskDelete(nullptr);
}

// ---- a title's pad mapping ----
volatile FetchState mState = FETCH_IDLE;
PicoPadmap mData;
std::string mTitle, mEdit;

void padmapTask(void *) {
  std::vector<std::string> lines;
  std::string err;
  bool ok = true;
  if (!mEdit.empty()) {
    ok = picoCmd(mEdit, lines, err);
    for (const std::string &l : lines)
      if (startsWith(l, "ERROR")) ok = false, err = l;
  }
  PicoPadmap next;
  next.title = mTitle;
  if (ok && picoCmd("padmap show " + mTitle, lines, err)) {
    for (const std::string &l : lines) {
      // before ble2b35 "unknown command"; ble2b35 answers `padmap show` with its usage
      if (l.find("unknown command") != std::string::npos || startsWith(l, "usage")) next.supported = false;
      else if (startsWith(l, "ERROR")) ok = false, err = l;
      else if (startsWith(l, "padmap: ")) next.live = l.size() >= 6 && l.compare(l.size() - 6, 6, "(live)") == 0;
      else if (l.size() > 3 && (l[0] == '1' || l[0] == '2') && l[1] == '.') {
        size_t eq = l.find('=');
        if (eq != std::string::npos) next.map[l[0] - '1'].push_back({l.substr(2, eq - 2), l.substr(eq + 1)});
      }
    }
    next.have = ok;
    // the left stick's own inputs: only when the Pico's usage (any unknown subcommand) lists them (ble2b38+)
    if (ok && next.supported && picoCmd("padmap help", lines, err))
      for (const std::string &l : lines)
        if (l.find("inputs") != std::string::npos && (l + " ").find(" lup ") != std::string::npos) next.stick = true;
  } else ok = false;
  picoClose();
  xSemaphoreTake(lock_, portMAX_DELAY);
  if (ok) mData = next;
  else {
    if (mData.title != mTitle) mData = PicoPadmap(), mData.title = mTitle;
    mData.error = err.empty() ? std::string("the Pico did not answer") : err;
  }
  mState = ok ? FETCH_DONE : FETCH_FAILED;
  xSemaphoreGive(lock_);
  vTaskDelete(nullptr);
}

// ---- a slave update floppy's done marker ----
volatile FetchState uState = FETCH_IDLE;
PicoWhdDone uData;
std::string uAdf;

void whdDoneTask(void *) {
  std::vector<std::string> lines;
  std::string err;
  PicoWhdDone next;
  next.adf = uAdf;
  bool ok = picoCmd("whddone \"" + uAdf + "\"", lines, err);
  if (ok)
    for (const std::string &l : lines) {
      if (l == "whddone: done") next.state = 1;
      else if (l == "whddone: not done") next.state = 0;
    }
  picoClose();
  xSemaphoreTake(lock_, portMAX_DELAY);
  uData = next;
  uState = ok ? FETCH_DONE : FETCH_FAILED;
  xSemaphoreGive(lock_);
  vTaskDelete(nullptr);
}

bool anyBusy() {
  return wState == FETCH_BUSY || pState == FETCH_BUSY || dState == FETCH_BUSY || mState == FETCH_BUSY ||
         uState == FETCH_BUSY || playState() == PLAY_RUNNING;
}
}  // namespace

bool picoWhdDoneFetch(const std::string &adf) {
  initLock();
  if (anyBusy()) return false;
  uAdf = adf;
  uState = FETCH_BUSY;
  if (xTaskCreate(whdDoneTask, "whddone", 4096, nullptr, 2, nullptr) != pdPASS) {
    uState = FETCH_FAILED;
    return false;
  }
  return true;
}

FetchState picoWhdDoneState() { return uState; }

PicoWhdDone picoWhdDoneSnapshot() {
  initLock();
  xSemaphoreTake(lock_, portMAX_DELAY);
  PicoWhdDone copy = uData;
  xSemaphoreGive(lock_);
  return copy;
}

bool picoPadmapFetch(const std::string &title, const std::string &edit) {
  initLock();
  if (anyBusy()) return false;
  xSemaphoreTake(lock_, portMAX_DELAY);
  if (mData.title != title) mData = PicoPadmap(), mData.title = title;  // another title: nothing to show yet
  mData.error.clear();
  xSemaphoreGive(lock_);
  mTitle = title;
  mEdit = edit;
  mState = FETCH_BUSY;
  if (xTaskCreate(padmapTask, "padmapfetch", 6144, nullptr, 2, nullptr) != pdPASS) {
    mState = FETCH_FAILED;
    return false;
  }
  return true;
}

FetchState picoPadmapState() { return mState; }

PicoPadmap picoPadmapSnapshot() {
  initLock();
  xSemaphoreTake(lock_, portMAX_DELAY);
  PicoPadmap copy = mData;
  xSemaphoreGive(lock_);
  return copy;
}

bool picoWifiFetch(bool scan) {
  initLock();
  if (anyBusy()) return false;
  wantScan = scan;
  wScanning = scan;
  wState = FETCH_BUSY;
  if (xTaskCreate(wifiTask, "wififetch", 8192, nullptr, 2, nullptr) != pdPASS) {
    wState = FETCH_FAILED;
    wScanning = false;
    return false;
  }
  return true;
}

FetchState picoWifiState() { return wState; }
bool picoWifiScanning() { return wScanning; }

PicoWifi picoWifiSnapshot() {
  initLock();
  xSemaphoreTake(lock_, portMAX_DELAY);
  PicoWifi copy = wData;
  xSemaphoreGive(lock_);
  return copy;
}

std::string picoNetwork() {
  initLock();
  xSemaphoreTake(lock_, portMAX_DELAY);
  std::string n = network;
  xSemaphoreGive(lock_);
  return n;
}

bool picoPadsFetch() {
  initLock();
  if (anyBusy()) return false;
  pState = FETCH_BUSY;
  if (xTaskCreate(padsTask, "padsfetch", 6144, nullptr, 2, nullptr) != pdPASS) {
    pState = FETCH_FAILED;
    return false;
  }
  return true;
}

FetchState picoPadsState() { return pState; }

PicoPads picoPadsSnapshot() {
  initLock();
  xSemaphoreTake(lock_, portMAX_DELAY);
  PicoPads copy = pData;
  xSemaphoreGive(lock_);
  return copy;
}

bool picoDisksFetch() {
  initLock();
  if (anyBusy()) return false;
  dState = FETCH_BUSY;
  if (xTaskCreate(disksTask, "diskfetch", 6144, nullptr, 2, nullptr) != pdPASS) {
    dState = FETCH_FAILED;
    return false;
  }
  return true;
}

FetchState picoDisksState() { return dState; }

PicoDisks picoDisksSnapshot() {
  initLock();
  xSemaphoreTake(lock_, portMAX_DELAY);
  PicoDisks copy = dData;
  xSemaphoreGive(lock_);
  return copy;
}
