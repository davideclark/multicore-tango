// WiFi through the ESP32-C6 co-processor (ESP-Hosted over SDIO gives the P4 the standard esp_wifi API; never flash
// the C6). The networks come from /launcher/wifi.json on the SD card, as on the S3 screens (esp32/src/wifinet.cpp):
//
//   { "pico": "amiga-pico.local",                       default address of the Pico (optional)
//     "link": "auto" | "ble" | "wifi",                  how to reach the Pico (stage 3)
//     "networks": [ { "ssid": "home", "password": "secret" },
//                   { "ssid": "work", "password": "secret", "pico": "10.0.0.42" } ] }
//
// Scans, joins the strongest known network in range, and scans again when a join fails or the link drops.
// It follows the Pico: once the Pico reports its network (net_follow), that network beats a stronger one, so the
// telnet fall-back can reach the Pico (e.g. the Pico moved to the phone hotspot while the screen was on home WiFi).
// Without a wifi.json it falls back to the network in the git-ignored secrets.h, if that file exists.
#include "net.h"
#include "newsystem.hpp"

#include <ArduinoJson.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include <string>
#include <vector>

#include "esp_event.h"
#include "esp_hosted.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mdns.h"
#include "upload.h"
#include "ble.h"
#include "nvs_flash.h"
#include "pico.h"
#include "sdcard.h"

#if __has_include("secrets.h")
#include "secrets.h"  // optional built-in fallback network (WIFI_SSID, WIFI_PASSWORD)
#endif

static const char *TAG = "net";

namespace {
struct KnownNet {
  std::string ssid, pass, pico;
};
std::vector<KnownNet> nets;
std::string pico_default = PICO_HOST_DEFAULT, problem, ble_addr;
std::string sys_name, sys_host;  // wifi.json "name" and "host" (first-run setup), "" if not there
std::string sys_ble;             // wifi.json "ble": the Pico this screen belongs to ("" = adopted on first contact)
SemaphoreHandle_t sys_mu;        // the three above: read by the footer, /info and the System page, written by the
                                 // status fetch (net_note_identity)
bool have_config;                // wifi.json was read at start
std::string former;              // see net_former_name()
net_link_t link_pref = NET_LINK_AUTO;

volatile net_state_t state = NET_STARTING;
volatile int cur = -1;  // index into nets of the network joined or being joined
char ip_str[16];
EventGroupHandle_t events;
constexpr EventBits_t GOT_IP = 1, LOST = 2, FOLLOW = 4;

// The Pico's network (net_follow), and when a switch to it last failed (no retry for FOLLOW_BACKOFF_MS)
portMUX_TYPE follow_mux = portMUX_INITIALIZER_UNLOCKED;
char pico_ssid[33];
int64_t follow_failed_at = -1;
std::string follow_failed_ssid;
constexpr int64_t FOLLOW_BACKOFF_MS = 120000;

std::string want_ssid() {
  char c[33];
  taskENTER_CRITICAL(&follow_mux);
  memcpy(c, pico_ssid, sizeof(c));
  taskEXIT_CRITICAL(&follow_mux);
  return c;
}

int known_index(const std::string &ssid) {
  for (size_t i = 0; i < nets.size(); i++)
    if (nets[i].ssid == ssid) return i;
  return -1;
}

int64_t now_ms() { return esp_timer_get_time() / 1000; }

// The Pico's network, if the screen knows it and a recent switch to it did not fail; else ""
std::string follow_target() {
  std::string w = want_ssid();
  if (w.empty() || known_index(w) < 0) return "";
  if (w == follow_failed_ssid && follow_failed_at >= 0 && now_ms() - follow_failed_at < FOLLOW_BACKOFF_MS) return "";
  return w;
}

constexpr int SCAN_RETRY_MS = 8000;  // nothing known in range: look again
constexpr int JOIN_TIMEOUT_MS = 20000;

const std::string &host_for(const KnownNet &n) { return n.pico.empty() ? pico_default : n.pico; }

void load() {
  nets.clear();
  problem.clear();
  FILE *f = fopen(SD_ROOT "/launcher/wifi.json", "rb");
  if (f) {
    std::string text;
    char buf[512];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
    fclose(f);
    JsonDocument d;
    DeserializationError e = deserializeJson(d, text);
    if (e) {
      problem = std::string("wifi.json: ") + e.c_str();
      return;
    }
    if (newSystemAsked()) {  // only the networks: nothing may reach the old system's Pico, so no address, and Bluetooth only
      former = d["name"] | "";
      link_pref = NET_LINK_BLE;
      for (JsonObject o : d["networks"].as<JsonArray>()) {
        KnownNet k{o["ssid"] | "", o["password"] | "", ""};
        if (!k.ssid.empty()) nets.push_back(k);
      }
      return;
    }
    const char *p = d["pico"] | "";
    if (*p) pico_default = p;
    std::string link = d["link"] | "auto";
    link_pref = link == "ble" ? NET_LINK_BLE : link == "wifi" ? NET_LINK_WIFI : NET_LINK_AUTO;
    ble_addr = d["ble"] | "";  // optional: the Pico's Bluetooth address, skips the scan
    sys_name = d["name"] | "";
    sys_host = d["host"] | "";
    sys_ble = d["ble"] | "";
    have_config = true;
    for (JsonObject o : d["networks"].as<JsonArray>()) {
      KnownNet k{o["ssid"] | "", o["password"] | "", o["pico"] | ""};
      if (!k.ssid.empty()) nets.push_back(k);
    }
    if (nets.empty() && link_pref != NET_LINK_BLE) problem = "wifi.json has no networks";
    return;
  }
#ifdef WIFI_SSID
  nets.push_back({WIFI_SSID, WIFI_PASSWORD, ""});  // no file: the built-in network (its PICO_HOST is out of date)
#else
  problem = "not set up yet";
#endif
}

void event_cb(void *, esp_event_base_t base, int32_t id, void *data) {
  if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
    auto *d = static_cast<wifi_event_sta_disconnected_t *>(data);
    ESP_LOGW(TAG, "disconnected (reason %d)", d->reason);
    ip_str[0] = 0;
    xEventGroupSetBits(events, LOST);
  } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
    auto *e = static_cast<ip_event_got_ip_t *>(data);
    snprintf(ip_str, sizeof(ip_str), IPSTR, IP2STR(&e->ip_info.ip));
    xEventGroupSetBits(events, GOT_IP);
  }
}

// A blocking scan (a few seconds); returns the index of the network to join: the Pico's (follow_target) if it is in
// range, else the strongest known one; -1 if none is in range, -2 if the scan could not run (try again soon).
int scan_best(int *rssi_out) {
  wifi_scan_config_t sc = {};
  esp_err_t err = esp_wifi_scan_start(&sc, true);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "scan failed: %s", esp_err_to_name(err));
    return -2;
  }
  uint16_t n = 0;
  esp_wifi_scan_get_ap_num(&n);
  std::vector<wifi_ap_record_t> aps(n);
  if (n) esp_wifi_scan_get_ap_records(&n, aps.data());
  std::string follow = follow_target();
  int best = -1, rssi = -1000, known = 0, fidx = -1, frssi = -1000;
  for (int i = 0; i < n; i++)
    for (size_t k = 0; k < nets.size(); k++)
      if (nets[k].ssid == reinterpret_cast<const char *>(aps[i].ssid)) {
        known++;
        if (aps[i].rssi > rssi) best = k, rssi = aps[i].rssi;
        if (nets[k].ssid == follow && aps[i].rssi > frssi) fidx = k, frssi = aps[i].rssi;
      }
  ESP_LOGI(TAG, "scan: %d network(s), %d of them known%s%s%s", n, known, follow.empty() ? "" : ", the Pico's ('",
           follow.c_str(), follow.empty() ? "" : fidx >= 0 ? "') in range" : "') not in range");
  if (fidx >= 0) best = fidx, rssi = frssi;
  else if (!follow.empty()) {  // the Pico's network is out of the screen's range: do not leave this one for it again soon
    follow_failed_ssid = follow;
    follow_failed_at = now_ms();
  }
  *rssi_out = rssi;
  return best;
}

void set_sta_config(const KnownNet &k) {
  wifi_config_t cfg = {};
  strlcpy(reinterpret_cast<char *>(cfg.sta.ssid), k.ssid.c_str(), sizeof(cfg.sta.ssid));
  strlcpy(reinterpret_cast<char *>(cfg.sta.password), k.pass.c_str(), sizeof(cfg.sta.password));
  esp_wifi_set_config(WIFI_IF_STA, &cfg);
}

// The network that worked last time (P4 NVS), else the first one in wifi.json.
int first_guess() {
  nvs_handle_t h;
  char last[33] = "";
  size_t len = sizeof(last);
  if (nvs_open("net", NVS_READONLY, &h) == ESP_OK) {
    nvs_get_str(h, "last", last, &len);
    nvs_close(h);
  }
  for (size_t i = 0; i < nets.size(); i++)
    if (nets[i].ssid == last) return i;
  return 0;
}

void remember(const KnownNet &k) {
  nvs_handle_t h;
  if (nvs_open("net", NVS_READWRITE, &h) != ESP_OK) return;
  char last[33] = "";
  size_t len = sizeof(last);
  if (nvs_get_str(h, "last", last, &len) != ESP_OK || k.ssid != last) {
    nvs_set_str(h, "last", k.ssid.c_str());
    nvs_commit(h);
  }
  nvs_close(h);
}

// Waits for the join started on nets[idx]; on success stays here until the link drops or the Pico is on another
// network the screen knows. Returns false if the join failed.
bool wait_join_and_stay(int idx) {
  const KnownNet &k = nets[idx];
  EventBits_t b = xEventGroupWaitBits(events, GOT_IP | LOST, pdFALSE, pdFALSE, pdMS_TO_TICKS(JOIN_TIMEOUT_MS));
  if (!(b & GOT_IP)) {
    ESP_LOGW(TAG, "could not join '%s'", k.ssid.c_str());
    if (k.ssid == want_ssid()) {  // a switch to the Pico's network failed: stay with what works for a while
      follow_failed_ssid = k.ssid;
      follow_failed_at = now_ms();
    }
    return false;
  }
  pico_set_host(host_for(k).c_str());
  ESP_LOGI(TAG, "up on '%s', %s (Pico default address %s; the one it reports wins)", k.ssid.c_str(), ip_str,
           host_for(k).c_str());
  remember(k);
  state = NET_CONNECTED;
  xEventGroupClearBits(events, LOST);
  for (;;) {
    std::string f = follow_target();
    if (!f.empty() && f != k.ssid) {
      ESP_LOGI(TAG, "the Pico is on '%s': following it", f.c_str());
      return true;
    }
    b = xEventGroupWaitBits(events, LOST | FOLLOW, pdTRUE, pdFALSE, pdMS_TO_TICKS(30000));
    if (b & LOST) break;
  }
  ESP_LOGW(TAG, "link lost, looking again");
  return true;
}

// After the first try: scan, join the strongest known network in range, repeat whenever the link drops.
void wifi_loop() {
  for (;;) {
    esp_wifi_disconnect();
    vTaskDelay(pdMS_TO_TICKS(1000));
    state = NET_SCANNING;
    int rssi, best = scan_best(&rssi);
    if (best < 0) {
      vTaskDelay(pdMS_TO_TICKS(best == -2 ? 1000 : SCAN_RETRY_MS));
      continue;
    }
    cur = best;
    ESP_LOGI(TAG, "joining '%s' (%d dBm)", nets[best].ssid.c_str(), rssi);
    set_sta_config(nets[best]);
    xEventGroupClearBits(events, GOT_IP | LOST);
    state = NET_CONNECTING;
    esp_wifi_connect();
    wait_join_and_stay(best);
  }
}

void net_task(void *) {
  esp_err_t err = nvs_flash_init();
  if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    nvs_flash_erase();
    err = nvs_flash_init();
  }
  ESP_ERROR_CHECK(err);

  int rc = esp_hosted_init();
  if (rc == 0) rc = esp_hosted_connect_to_slave();
  if (rc != 0) {
    ESP_LOGE(TAG, "ESP32-C6 did not answer (%d): is the ESP-Hosted slave firmware on it, and a matching version?", rc);
    state = NET_NO_C6;
    sd_mount(false);  // no C6 link: the card gets the SDMMC controller to itself
    vTaskDelete(nullptr);
  }
  ESP_LOGI(TAG, "ESP32-C6 connected");
  sd_mount(true);  // the SD card shares the SDMMC controller esp_hosted has just set up
  ble_start();  // Bluetooth through the C6; the Pico client uses it first (pico.c)
  load();
  ESP_LOGI(TAG, "%u known network(s), Pico default %s%s%s", (unsigned)nets.size(), pico_default.c_str(),
           problem.empty() ? "" : ", ", problem.c_str());
  pico_set_host(pico_default.c_str());
  pico_set_link(link_pref == NET_LINK_BLE ? PICO_LINK_BLE : link_pref == NET_LINK_WIFI ? PICO_LINK_WIFI : PICO_LINK_AUTO,
                ble_addr.c_str());

  ESP_ERROR_CHECK(esp_netif_init());
  ESP_ERROR_CHECK(esp_event_loop_create_default());
  esp_netif_create_default_wifi_sta();
  ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, event_cb, nullptr));
  ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, event_cb, nullptr));
  ESP_ERROR_CHECK(mdns_init());  // for amiga-pico.local, and this screen's name for the web launcher (upload.cpp)
  // the name the web launcher pushes to: <host>-screen-10 once the system is named (first-run setup)
  std::string screen = (sys_host.empty() ? std::string("amiga") : sys_host) + "-screen-10";
  mdns_hostname_set(screen.c_str());
  ESP_LOGI(TAG, "this screen is %s.local%s%s", screen.c_str(), sys_name.empty() ? "" : ", system ", sys_name.c_str());
  mdns_service_add(nullptr, "_http", "_tcp", 80, nullptr, 0);
  upload_start();  // the web launcher's "Add / update title" sends files here; needs lwIP, so not before this point

  wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_wifi_init(&init));
  ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
  if (nets.empty()) {
    state = NET_NO_NETWORKS;
    vTaskDelete(nullptr);
  }
  // The C6 joins the configured network by itself as soon as WiFi starts, and a scan or a second join started meanwhile
  // collides with it ("WiFi internal state error", failed joins; measured 2026-11-05). So the first try goes straight
  // to the network that worked last time without a scan (~4 s to an address); only if that fails do we scan.
  int guess = first_guess();
  cur = guess;
  set_sta_config(nets[guess]);
  ESP_LOGI(TAG, "joining '%s' (worked last time / first in the list)", nets[guess].ssid.c_str());
  xEventGroupClearBits(events, GOT_IP | LOST);
  state = NET_CONNECTING;
  ESP_ERROR_CHECK(esp_wifi_start());
  esp_wifi_set_ps(WIFI_PS_NONE);  // modem sleep delays every incoming packet by tens to hundreds of ms
  esp_wifi_connect();
  wait_join_and_stay(guess);
  wifi_loop();
}
}  // namespace

void net_start(void) {
  events = xEventGroupCreate();
  sys_mu = xSemaphoreCreateMutex();
  xTaskCreate(net_task, "net", 8 * 1024, nullptr, 5, nullptr);
}

bool net_up(void) { return state == NET_CONNECTED; }

void net_follow(const char *ssid) {
  if (!ssid || !*ssid) return;
  bool changed;
  taskENTER_CRITICAL(&follow_mux);
  changed = strncmp(pico_ssid, ssid, sizeof(pico_ssid)) != 0;
  if (changed) strlcpy(pico_ssid, ssid, sizeof(pico_ssid));
  taskEXIT_CRITICAL(&follow_mux);
  if (!changed) return;
  bool known = false;
  for (const KnownNet &k : nets) known |= k.ssid == ssid;  // nets is only written before the WiFi starts
  if (known) ESP_LOGI(TAG, "the Pico is on '%s'", ssid);
  else ESP_LOGW(TAG, "the Pico is on '%s', which is not in wifi.json: the screen cannot follow it", ssid);
  if (events) xEventGroupSetBits(events, FOLLOW);
}

net_link_t net_link_pref(void) { return link_pref; }

void net_get_status(net_status_t *s) {
  s->state = state;
  strlcpy(s->ip, ip_str, sizeof(s->ip));
  int c = cur;
  strlcpy(s->ssid, c >= 0 ? nets[c].ssid.c_str() : "", sizeof(s->ssid));
  strlcpy(s->problem, problem.c_str(), sizeof(s->problem));
  s->rssi = 0;
  wifi_ap_record_t ap;
  if (state == NET_CONNECTED && esp_wifi_sta_get_ap_info(&ap) == ESP_OK) s->rssi = ap.rssi;
}

bool net_has_config(void) {
  FILE *f = fopen(SD_ROOT "/launcher/wifi.json", "rb");
  if (f) fclose(f);
  return f != nullptr && !newSystemAsked();
}

bool net_knows(const char *ssid) {  // nets is only written before the WiFi starts
  for (const KnownNet &k : nets)
    if (k.ssid == ssid) return true;
  return false;
}

const char *net_former_name(void) { return former.c_str(); }

std::string netSystemName() {
  xSemaphoreTake(sys_mu, portMAX_DELAY);
  std::string s = sys_name;
  xSemaphoreGive(sys_mu);
  return s;
}
std::string netSystemHost() {
  xSemaphoreTake(sys_mu, portMAX_DELAY);
  std::string s = sys_host;
  xSemaphoreGive(sys_mu);
  return s;
}
std::string netSystemBle() {
  xSemaphoreTake(sys_mu, portMAX_DELAY);
  std::string s = sys_ble;
  xSemaphoreGive(sys_mu);
  return s;
}

// wifi.json from a document: a temporary file, renamed (the old one becomes wifi.bak), read back
static bool write_config(JsonDocument &d, char *err, size_t err_len) {
  const char *path = SD_ROOT "/launcher/wifi.json", *tmp = SD_ROOT "/launcher/wifi.tmp", *bak = SD_ROOT "/launcher/wifi.bak";
  std::string out;
  serializeJsonPretty(d, out);
  FILE *f = fopen(tmp, "wb");
  if (!f) return snprintf(err, err_len, "cannot write to the card"), false;
  bool ok = fwrite(out.data(), 1, out.size(), f) == out.size();
  ok = fclose(f) == 0 && ok;
  if (!ok) return remove(tmp), snprintf(err, err_len, "card full?"), false;
  if (FILE *g = fopen(path, "rb")) {
    fclose(g);
    remove(bak);
    rename(path, bak);
  }
  if (rename(tmp, path) != 0) return snprintf(err, err_len, "cannot rename the new wifi.json"), false;
  std::string back;  // read back what is on the card
  if (FILE *g = fopen(path, "rb")) {
    char buf[512];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), g)) > 0) back.append(buf, n);
    fclose(g);
  }
  if (back != out) return snprintf(err, err_len, "wifi.json did not read back the same"), false;
  return true;
}

// The Pico's answer to `name` (from the status fetch). A screen with no "ble" (a wifi.json from before first-run setup)
// adopts the Pico that answered over Bluetooth; one with a "ble" only takes a new name from that same Pico (or over
// telnet). Never another system's Pico. The mDNS name follows at once.
void net_note_identity(const char *ble_addr, const char *name_in, const char *host_in) {
  if (!have_config || !sys_mu) return;
  std::string addr = ble_addr ? ble_addr : "", name = name_in ? name_in : "", host = host_in ? host_in : "";
  if (name == "(none)") name.clear();
  if (host == "amiga-pico") host.clear();  // unnamed: the mDNS name stays amiga-screen-10
  xSemaphoreTake(sys_mu, portMAX_DELAY);
  std::string ble = sys_ble.empty() ? addr : sys_ble;
  bool other = !addr.empty() && !sys_ble.empty() && strcasecmp(addr.c_str(), sys_ble.c_str()) != 0;
  bool same = ble == sys_ble && name == sys_name && host == sys_host;
  bool adopted = sys_ble.empty() && !ble.empty();
  xSemaphoreGive(sys_mu);
  if (other || same) return;
  FILE *f = fopen(SD_ROOT "/launcher/wifi.json", "rb");
  if (!f) return;
  std::string text;
  char buf[512];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
  fclose(f);
  JsonDocument d;
  if (deserializeJson(d, text)) return;
  if (!ble.empty()) d["ble"] = ble;
  d["name"] = name;
  d["host"] = host;
  char err[64];
  if (!write_config(d, err, sizeof err)) {
    ESP_LOGW(TAG, "could not note the system in wifi.json: %s", err);
    return;
  }
  xSemaphoreTake(sys_mu, portMAX_DELAY);
  sys_ble = ble, sys_name = name, sys_host = host;
  xSemaphoreGive(sys_mu);
  std::string screen = (host.empty() ? std::string("amiga") : host) + "-screen-10";
  mdns_hostname_set(screen.c_str());
  if (adopted) pico_set_link(link_pref == NET_LINK_BLE ? PICO_LINK_BLE : link_pref == NET_LINK_WIFI ? PICO_LINK_WIFI : PICO_LINK_AUTO,
                             ble.c_str());
  ESP_LOGI(TAG, "%s '%s' (%s): this screen is now %s.local", adopted ? "adopted the Pico of" : "this system is now",
           name.c_str(), ble.c_str(), screen.c_str());
}

bool net_save_setup(const net_setup_t *s, char *err, size_t err_len) {
  const char *path = SD_ROOT "/launcher/wifi.json";
  JsonDocument d;
  std::string was;
  if (FILE *f = fopen(path, "rb")) {  // switching system: keep the networks the screen already knows
    std::string text;
    char buf[512];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
    fclose(f);
    JsonDocument old;
    if (!deserializeJson(old, text)) d["networks"] = old["networks"], was = old["ble"] | "";
    for (JsonObject o : d["networks"].as<JsonArray>()) o.remove("pico");  // the old system's address in that network
    if (!newSystemMoved(was, s->ble)) return snprintf(err, err_len, "cannot write to the card"), false;
  }
  d["link"] = "auto";
  d["ble"] = s->ble;
  d["name"] = s->name;
  d["host"] = s->host;
  if (s->pico[0]) d["pico"] = s->pico;
  if (!d["networks"].is<JsonArray>()) d["networks"].to<JsonArray>();
  JsonArray list = d["networks"].as<JsonArray>();
  if (s->ssid[0]) {
    bool found = false;
    for (JsonObject o : list)
      if (strcmp(o["ssid"] | "", s->ssid) == 0) o["password"] = s->pass, found = true;
    if (!found) {
      JsonObject o = list.add<JsonObject>();
      o["ssid"] = s->ssid;
      o["password"] = s->pass;
    }
  }
  if (!write_config(d, err, err_len)) return false;
  newSystemCancel();  // done: the next start is with the new system
  ESP_LOGI(TAG, "wrote wifi.json for '%s' (%s), %u network(s)", s->name, s->ble, (unsigned)list.size());
  return true;
}


