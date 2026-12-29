#include "ble.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_hosted.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"

static const char *TAG = "ble";

// 6e40000x-b5a3-f393-e0a9-e50e24dcca9e, little-endian as NimBLE stores it; x = 1 service, 2 RX (to Pico), 3 TX (from)
#define NUS_UUID(x) BLE_UUID128_INIT(0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, x, 0x00, 0x40, 0x6e)
static const ble_uuid128_t SVC_UUID = NUS_UUID(0x01), RX_UUID = NUS_UUID(0x02), TX_UUID = NUS_UUID(0x03);

#define SCAN_MS 4000
#define CONNECT_TIMEOUT_MS 6000
#define STEP_TIMEOUT_MS 5000
#define INBOX_MAX 8192

static SemaphoreHandle_t synced, done, inbox_mu;
static volatile bool ready;
static uint8_t own_addr_type;

static volatile uint16_t conn = BLE_HS_CONN_HANDLE_NONE;
static ble_addr_t pico_addr;
static bool have_addr;
static char addr_str[18];
static uint16_t svc_start, svc_end, rx_handle, tx_handle, cccd_handle;
static volatile int step_status;  // result of the GATT/GAP step being waited for
static ble_timing_t timing;

static char inbox[INBOX_MAX];
static size_t inbox_len;

static uint32_t ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

static void addr_to_str(const ble_addr_t *a, char *out) {
  snprintf(out, 18, "%02x:%02x:%02x:%02x:%02x:%02x", a->val[5], a->val[4], a->val[3], a->val[2], a->val[1], a->val[0]);
}

static bool str_to_addr(const char *s, ble_addr_t *a) {
  unsigned v[6];
  if (sscanf(s, "%x:%x:%x:%x:%x:%x", &v[5], &v[4], &v[3], &v[2], &v[1], &v[0]) != 6) return false;
  a->type = BLE_ADDR_PUBLIC;
  for (int i = 0; i < 6; i++) a->val[i] = (uint8_t)v[i];
  return true;
}

static void on_sync(void) {
  ble_hs_util_ensure_addr(0);
  ble_hs_id_infer_auto(0, &own_addr_type);
  ready = true;
  ESP_LOGI(TAG, "host synced with the C6's controller");
  xSemaphoreGive(synced);
}

static void on_reset(int reason) {
  ESP_LOGW(TAG, "host reset, reason %d", reason);
  ready = false;
}

static void host_task(void *arg) {
  nimble_port_run();
  nimble_port_freertos_deinit();
}

bool ble_start(void) {
  // The C6's slave firmware 2.3.2 (shipped, not to be flashed) does not know these RPCs; its controller is started at
  // boot by itself (it reports "HCI over SDIO, BLE only"), so carry on if they fail.
  esp_err_t e1 = esp_hosted_bt_controller_init();
  esp_err_t e2 = e1 == ESP_OK ? esp_hosted_bt_controller_enable() : e1;
  if (e2 != ESP_OK) ESP_LOGI(TAG, "controller init/enable RPC: %s (expected with slave fw 2.3.2)", esp_err_to_name(e2));
  if (nimble_port_init() != ESP_OK) {
    ESP_LOGE(TAG, "NimBLE init failed");
    return false;
  }
  synced = xSemaphoreCreateBinary();
  done = xSemaphoreCreateBinary();
  inbox_mu = xSemaphoreCreateMutex();
  ble_hs_cfg.sync_cb = on_sync;
  ble_hs_cfg.reset_cb = on_reset;
  nimble_port_freertos_init(host_task);
  if (xSemaphoreTake(synced, pdMS_TO_TICKS(5000)) != pdTRUE) {
    ESP_LOGE(TAG, "NimBLE did not sync with the C6's controller within 5 s");
    return false;
  }
  return true;
}

bool ble_ready(void) { return ready; }
bool ble_connected(void) { return conn != BLE_HS_CONN_HANDLE_NONE && cccd_handle != 0; }
const char *ble_address(void) { return addr_str; }
ble_timing_t ble_last_timing(void) { return timing; }

static bool wait_step(int timeout_ms) {
  if (xSemaphoreTake(done, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) {
    step_status = BLE_HS_ETIMEOUT;
    return false;
  }
  return step_status == 0;
}

// ---- GAP: scanning, connection, notifications ----

static bool advertises_pico(const struct ble_hs_adv_fields *f) {
  for (int i = 0; i < f->num_uuids128; i++)
    if (ble_uuid_cmp(&f->uuids128[i].u, &SVC_UUID.u) == 0) return true;
  return false;
}

static int gap_cb(struct ble_gap_event *e, void *arg) {
  switch (e->type) {
    case BLE_GAP_EVENT_DISC: {
      struct ble_hs_adv_fields f;
      if (have_addr || ble_hs_adv_parse_fields(&f, e->disc.data, e->disc.length_data) != 0 || !advertises_pico(&f))
        return 0;
      pico_addr = e->disc.addr;
      have_addr = true;
      ble_gap_disc_cancel();
      step_status = 0;
      xSemaphoreGive(done);
      return 0;
    }
    case BLE_GAP_EVENT_DISC_COMPLETE:
      step_status = have_addr ? 0 : BLE_HS_ENOENT;
      xSemaphoreGive(done);
      return 0;
    case BLE_GAP_EVENT_CONNECT:
      step_status = e->connect.status;
      if (e->connect.status == 0) conn = e->connect.conn_handle;
      xSemaphoreGive(done);
      return 0;
    case BLE_GAP_EVENT_DISCONNECT:
      ESP_LOGI(TAG, "disconnected (reason 0x%x)", e->disconnect.reason);
      conn = BLE_HS_CONN_HANDLE_NONE;
      cccd_handle = 0;
      return 0;
    case BLE_GAP_EVENT_NOTIFY_RX:
      if (e->notify_rx.attr_handle == tx_handle) {
        xSemaphoreTake(inbox_mu, portMAX_DELAY);
        uint16_t n = OS_MBUF_PKTLEN(e->notify_rx.om);
        if (inbox_len + n > INBOX_MAX) n = INBOX_MAX - inbox_len;
        os_mbuf_copydata(e->notify_rx.om, 0, n, inbox + inbox_len);
        inbox_len += n;
        xSemaphoreGive(inbox_mu);
      }
      return 0;
    case BLE_GAP_EVENT_CONN_UPDATE: {
      struct ble_gap_conn_desc d;
      if (ble_gap_conn_find(e->conn_update.conn_handle, &d) == 0)
        ESP_LOGI(TAG, "connection interval now %d.%02d ms (status %d)", d.conn_itvl * 125 / 100, d.conn_itvl * 125 % 100,
                 e->conn_update.status);
      return 0;
    }
    case BLE_GAP_EVENT_MTU:
      ESP_LOGI(TAG, "MTU %d", e->mtu.value);
      return 0;
    default:
      return 0;
  }
}

// ---- GATT discovery ----

static int svc_cb(uint16_t c, const struct ble_gatt_error *err, const struct ble_gatt_svc *svc, void *arg) {
  if (err->status == 0 && svc) {
    svc_start = svc->start_handle;
    svc_end = svc->end_handle;
    return 0;
  }
  step_status = err->status == BLE_HS_EDONE ? (svc_end ? 0 : BLE_HS_ENOENT) : err->status;
  xSemaphoreGive(done);
  return 0;
}

static int chr_cb(uint16_t c, const struct ble_gatt_error *err, const struct ble_gatt_chr *chr, void *arg) {
  if (err->status == 0 && chr) {
    if (ble_uuid_cmp(&chr->uuid.u, &RX_UUID.u) == 0) rx_handle = chr->val_handle;
    if (ble_uuid_cmp(&chr->uuid.u, &TX_UUID.u) == 0) tx_handle = chr->val_handle;
    return 0;
  }
  step_status = err->status == BLE_HS_EDONE ? (rx_handle && tx_handle ? 0 : BLE_HS_ENOENT) : err->status;
  xSemaphoreGive(done);
  return 0;
}

static int dsc_cb(uint16_t c, const struct ble_gatt_error *err, uint16_t chr_val_handle, const struct ble_gatt_dsc *dsc,
                  void *arg) {
  if (err->status == 0 && dsc) {
    if (ble_uuid_u16(&dsc->uuid.u) == BLE_GATT_DSC_CLT_CFG_UUID16 && dsc->handle > tx_handle && !cccd_handle)
      cccd_handle = dsc->handle;
    return 0;
  }
  step_status = err->status == BLE_HS_EDONE ? (cccd_handle ? 0 : BLE_HS_ENOENT) : err->status;
  xSemaphoreGive(done);
  return 0;
}

static int write_cb(uint16_t c, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg) {
  step_status = err->status;
  xSemaphoreGive(done);
  return 0;
}

static bool fail(char *err, size_t err_len, const char *what, int rc) {
  snprintf(err, err_len, "%s (NimBLE %d)", what, rc);
  return false;
}

bool ble_connect(const char *want, char *err, size_t err_len) {
  if (!ready) {
    snprintf(err, err_len, "Bluetooth is not running");
    return false;
  }
  if (ble_connected()) return true;
  if (conn != BLE_HS_CONN_HANDLE_NONE) ble_disconnect();
  timing = (ble_timing_t){0};
  xSemaphoreTake(done, 0);

  if (!have_addr && want && *want && str_to_addr(want, &pico_addr)) have_addr = true;
  if (!have_addr) {
    uint32_t t = ms();
    struct ble_gap_disc_params p = {.itvl = 72, .window = 48, .passive = 0, .filter_duplicates = 1};  // 45/30 ms
    int rc = ble_gap_disc(own_addr_type, SCAN_MS, &p, gap_cb, NULL);
    if (rc != 0) return fail(err, err_len, "Bluetooth scan did not start", rc);
    wait_step(SCAN_MS + 1000);
    timing.scan_ms = ms() - t;
    if (!have_addr) {
      snprintf(err, err_len, "Pico not found over Bluetooth (is it on, and is a BLE session already open?)");
      return false;
    }
  }
  addr_to_str(&pico_addr, addr_str);

  uint32_t t = ms();
  // 7.5 to 15 ms intervals: service discovery is a chain of round trips
  struct ble_gap_conn_params cp = {.scan_itvl = 0x10, .scan_window = 0x10, .itvl_min = 6, .itvl_max = 12,
                                   .latency = 0, .supervision_timeout = 200, .min_ce_len = 0, .max_ce_len = 0};
  int rc = ble_gap_connect(own_addr_type, &pico_addr, CONNECT_TIMEOUT_MS, &cp, gap_cb, NULL);
  if (rc != 0 || !wait_step(CONNECT_TIMEOUT_MS + 1000)) {
    have_addr = false;  // the address may have changed (or the Pico is gone): scan again next time
    if (rc == 0) ble_gap_conn_cancel();
    return fail(err, err_len, "cannot connect to the Pico over Bluetooth", rc ? rc : step_status);
  }
  timing.connect_ms = ms() - t;

  t = ms();
  ble_gattc_exchange_mtu(conn, NULL, NULL);  // asks for CONFIG_BT_NIMBLE_ATT_PREFERRED_MTU; the Pico sends <= 180 B
  svc_start = svc_end = rx_handle = tx_handle = cccd_handle = 0;
  if ((rc = ble_gattc_disc_svc_by_uuid(conn, &SVC_UUID.u, svc_cb, NULL)) != 0 || !wait_step(STEP_TIMEOUT_MS) ||
      (rc = ble_gattc_disc_all_chrs(conn, svc_start, svc_end, chr_cb, NULL)) != 0 || !wait_step(STEP_TIMEOUT_MS) ||
      (rc = ble_gattc_disc_all_dscs(conn, tx_handle, svc_end, dsc_cb, NULL)) != 0 || !wait_step(STEP_TIMEOUT_MS)) {
    ble_disconnect();
    return fail(err, err_len, "the Bluetooth device is not the Pico's serial service", rc ? rc : step_status);
  }
  uint16_t cccd_handle_found = cccd_handle;
  cccd_handle = 0;  // not "connected" until notifications are on
  uint8_t on[2] = {1, 0};
  if ((rc = ble_gattc_write_flat(conn, cccd_handle_found, on, sizeof(on), write_cb, NULL)) != 0 ||
      !wait_step(STEP_TIMEOUT_MS)) {
    ble_disconnect();
    return fail(err, err_len, "could not subscribe to the Pico's replies", rc ? rc : step_status);
  }
  cccd_handle = cccd_handle_found;
  timing.discover_ms = ms() - t;
  // Discovery wanted 7.5-15 ms intervals; for shell text 30-50 ms is plenty and leaves the C6's shared radio more time
  // for WiFi (joins failed more often while a 7.5 ms connection was up, 2026-11-05).
  struct ble_gap_upd_params up = {.itvl_min = 24, .itvl_max = 40, .latency = 0, .supervision_timeout = 400,
                                  .min_ce_len = 0, .max_ce_len = 0};
  rc = ble_gap_update_params(conn, &up);
  if (rc != 0) ESP_LOGW(TAG, "connection parameter update not started (%d)", rc);
  return true;
}

void ble_disconnect(void) {
  uint16_t c = conn;
  if (c != BLE_HS_CONN_HANDLE_NONE) {
    ble_gap_terminate(c, BLE_ERR_REM_USER_CONN_TERM);
    for (int i = 0; i < 50 && conn != BLE_HS_CONN_HANDLE_NONE; i++) vTaskDelay(pdMS_TO_TICKS(20));
  }
  conn = BLE_HS_CONN_HANDLE_NONE;
  cccd_handle = 0;
}

bool ble_write(const char *data, size_t len) {
  if (!ble_connected()) return false;
  uint16_t mtu = ble_att_mtu(conn);
  size_t chunk = mtu > 23 ? mtu - 3 : 20;
  for (size_t i = 0; i < len; i += chunk) {
    size_t n = len - i < chunk ? len - i : chunk;
    int rc, tries = 0;
    // without response, as the S3 screens do; out of buffers (ENOMEM) means "wait a moment"
    while ((rc = ble_gattc_write_no_rsp_flat(conn, rx_handle, data + i, n)) == BLE_HS_ENOMEM && ++tries < 50)
      vTaskDelay(pdMS_TO_TICKS(10));
    if (rc != 0) {
      ESP_LOGW(TAG, "write failed (%d)", rc);
      return false;
    }
  }
  return true;
}

size_t ble_take(char *buf, size_t len, size_t cap) {
  xSemaphoreTake(inbox_mu, portMAX_DELAY);
  size_t n = inbox_len;
  if (len + n > cap - 1) n = cap - 1 - len;
  memcpy(buf + len, inbox, n);
  memmove(inbox, inbox + n, inbox_len - n);
  inbox_len -= n;
  xSemaphoreGive(inbox_mu);
  buf[len + n] = 0;
  return len + n;
}

// ---- first-run setup: every Pico in range, with its name and the "named" flag ----
// The UART service UUID is in the advertisement, the name in the scan response (a separate report), and the flag in
// the manufacturer data (company 0xFFFF, 'T', flags bit 0 = named). Reports are merged by address.

#define SCAN_SEEN_MAX 48
typedef struct {
  ble_addr_t addr;
  bool pico;
  ble_pico_ad_t ad;
} seen_t;
static seen_t *seen;
static int seen_n;

static int scan_cb(struct ble_gap_event *e, void *arg) {
  if (e->type == BLE_GAP_EVENT_DISC_COMPLETE) {
    xSemaphoreGive(done);
    return 0;
  }
  if (e->type != BLE_GAP_EVENT_DISC) return 0;
  struct ble_hs_adv_fields f;
  if (ble_hs_adv_parse_fields(&f, e->disc.data, e->disc.length_data) != 0) return 0;
  seen_t *s = NULL;
  for (int i = 0; i < seen_n; i++)
    if (ble_addr_cmp(&seen[i].addr, &e->disc.addr) == 0) s = &seen[i];
  if (!s) {
    if (seen_n >= SCAN_SEEN_MAX) return 0;
    s = &seen[seen_n++];
    memset(s, 0, sizeof(*s));
    s->addr = e->disc.addr;
    addr_to_str(&e->disc.addr, s->ad.address);
  }
  s->ad.rssi = e->disc.rssi;
  if (advertises_pico(&f)) s->pico = true;
  if (f.name && f.name_len) snprintf(s->ad.name, sizeof(s->ad.name), "%.*s", f.name_len, (const char *)f.name);
  if (f.mfg_data && f.mfg_data_len >= 4 && f.mfg_data[0] == 0xff && f.mfg_data[1] == 0xff && f.mfg_data[2] == 'T')
    s->ad.named = (f.mfg_data[3] & 1) != 0;
  return 0;
}

int ble_scan_picos(ble_pico_ad_t *out, int max, int seconds) {
  if (!ready) return 0;
  if (conn != BLE_HS_CONN_HANDLE_NONE) ble_disconnect();
  seen = calloc(SCAN_SEEN_MAX, sizeof(seen_t));
  if (!seen) return 0;
  seen_n = 0;
  xSemaphoreTake(done, 0);
  struct ble_gap_disc_params p = {.itvl = 72, .window = 48, .passive = 0, .filter_duplicates = 0};
  int rc = ble_gap_disc(own_addr_type, seconds * 1000, &p, scan_cb, NULL);
  if (rc == 0) xSemaphoreTake(done, pdMS_TO_TICKS(seconds * 1000 + 1500));
  else ESP_LOGW(TAG, "Pico scan did not start (%d)", rc);
  int n = 0;
  for (int i = 0; i < seen_n && n < max; i++) {
    if (!seen[i].pico) continue;
    out[n] = seen[i].ad;
    if (!out[n].name[0]) strlcpy(out[n].name, "Amiga Tango Pico", sizeof(out[n].name));
    n++;
  }
  free(seen);
  seen = NULL;
  for (int i = 1; i < n; i++)  // strongest first
    for (int j = i; j > 0 && out[j].rssi > out[j - 1].rssi; j--) {
      ble_pico_ad_t t = out[j];
      out[j] = out[j - 1];
      out[j - 1] = t;
    }
  ESP_LOGI(TAG, "Pico scan: %d device(s) heard, %d Pico(s)", seen_n, n);
  return n;
}

void ble_set_target(const char *address) {
  ble_addr_t a;
  if (!str_to_addr(address, &a)) return;
  if (conn != BLE_HS_CONN_HANDLE_NONE && ble_addr_cmp(&a, &pico_addr) != 0) ble_disconnect();
  pico_addr = a;
  have_addr = true;
  addr_to_str(&pico_addr, addr_str);
}
