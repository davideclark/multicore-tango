/*
  bluetooth.c

  Raspberry Pi Pico specific bluetooth HID driver for MiSTle

  We are running RTOS in single core mode. The pico btstack uses flash
  to store known bluetooth keys. Thus 
     PICO_FLASH_ASSUME_CORE1_SAFE
  has to be set in CMakeList.txt to make sure the flash wrapper know that
  the second core #1 is unused and that the flash routines can ignore the
  second core.
     
  Based on:
  https://github.com/bluekitchen/btstack/tree/master/example/spp_streamer_client.c
  https://github.com/bluekitchen/btstack/tree/master/example/hid_host_demo.c
*/

//  /opt/pico-sdk/src/rp2_common/pico_btstack/btstack_flash_bank.c
// flash_safe_execute -> PICO_ERROR_NOT_PERMITTED

#include "../debug.h"
#include "../menu.h"
#include "../hid.h"
#include "../hidparser.h"
#include "../bluetooth.h"

#include "btstack_config.h"
#include "ble_link.h"
#include <btstack.h>
#include "pico/time.h"
#include <stdlib.h>
#include "pico/cyw43_arch.h"
#include "FreeRTOS.h"
#include "task.h"

// #define  ENABLE_BTSTACK_LOGGING

// storage for the HID descriptors of all connected devices together (BTstack's hid_host keeps them here).
// A PS4 controller's descriptor alone is several hundred bytes: with 300 it was refused (status 0x07,
// memory capacity exceeded) and disconnected. The Pico 2 W has room for two of them.
#if defined(PICO_RP2350) && PICO_RP2350
#define MAX_ATTRIBUTE_VALUE_SIZE 2048
#else
#define MAX_ATTRIBUTE_VALUE_SIZE 300
#endif

#define MAX_BT_HID_DEVICES  2
// log every input report (a hexdump each): a PS4 controller sends about 130 a second, and printing them
// all from the Bluetooth stack's thread may hold it up (the controller hung up after about 2.4 s)
#define BT_REPORT_DEBUG     0
#define MAX_BT_HID_REPORTS  4  // up to four different resports per device supported

typedef enum {
    DEV_UNUSED,
    DEV_DETECTED,
    DEV_CONNECTING
} bt_device_state_t;

static struct bt_hid_device_S {
  bt_device_state_t dev_state;
  bd_addr_t bd_addr;
  uint16_t hid_host_cid;
  hid_state_t state[MAX_BT_HID_REPORTS];
  hid_report_t rep[MAX_BT_HID_REPORTS];
  bool ds4;                    // a PS4 controller: its full reports (0x11) are read as the basic ones (0x01)
  bool up;                     // descriptor parsed, reports flowing (for "bt list")
  bool battery_valid;
  uint8_t battery_raw;         // DS4 status byte: level 0-10 (11 = full) in the low nibble, 0x10 = cable plugged in  
  volatile int8_t on_cable;    // the same pad is USB pad u<n> too: its input here is ignored (the cable wins); -1 not
  // report timing for "bt stats" (2026-12-05: taps over Bluetooth arrived late and in bunches, wired was steady)
  hci_con_handle_t con_handle; // the ACL link, for "bt qos"
  // for "bt info" and the model check (2026-12-05: Steve's first-model DS4, CUH-ZCT1, showed as "Gamepad" with
  // no input over Bluetooth; only the second model, 054c:09cc, had been tried)
  uint16_t desc_len;           // the HID descriptor's length, and whether it declares report 0x11 (is_ds4()'s test)
  bool desc_has_11;
  bool pnp_done;               // the Device ID record (SDP) was read: vendor, product, version (0 = not given)
  uint16_t pnp_vid, pnp_pid, pnp_ver;
  uint32_t rep_n01, rep_n11, rep_nother;   // input reports by id: 0x01 (basic), 0x11 (DS4 full), others
  uint8_t last_id, last[12];   // the last input report: id, length, first bytes after the id
  uint16_t last_len;
  uint32_t st_last_us, st_n, st_max_us;
  uint32_t st_hist[7];         // gaps <5, <10, <20, <50, <100, <500, >=500 ms
} bt_hid_device[MAX_BT_HID_DEVICES];

static uint32_t bt_mode_changes;          // HCI mode change events (active <-> sniff), with the last one's details
static uint8_t bt_last_mode;              // 0 active, 1 hold, 2 sniff
static uint16_t bt_last_interval;         // in 0.625 ms slots
static uint32_t bt_since_us;              // when the stats were last cleared
static uint32_t bt_qos_latency;           // the controller's answer to the last "bt qos" (us), and its status
static uint8_t bt_qos_status = 0xff;

/* WiFi/Bluetooth sharing of the one radio (amiga-tango, 2026-12-05). The CYW43439 time-shares its antenna
   (btc_mode 1); with its default btc_params[8] = 45000 a PS4 controller's reports reached us in bunches with
   50-130 ms pauses (taps uneven in Pinball Dreams; wired was steady). Measured on Amiga-1, controller still,
   15 s each: 45000 -> longest gap 132 ms, ~300 gaps of 50-100 ms, ping 18 ms; 10000 -> 58 ms, 6, ping 41 ms,
   no loss; 5000 -> 46 ms but ping 74 ms; btc_mode 0 (no sharing) -> 38 ms but 40% WiFi loss. The meaning of
   [8] is undocumented (likely a WiFi period in us). User: "a vast improvement". "bt btcp 8 <v>" to retune.
   Then measured in play: btc_mode 0 -> ~144 reports/s, 81 pauses over 100 ms (max 267 ms), WiFi 50% loss;
   2500 -> ~200 reports/s, none over 100 ms (max 81 ms), WiFi no loss but ~90-140 ms. So: 2500 while a Bluetooth
   controller is connected, the chip's own 45000 (full-speed WiFi) when none is. */
#define BTC_PARAM8_PAD_US  2500
#define BTC_PARAM8_IDLE_US 45000
/* FTP sessions open now (bluetooth_wifi_first()). 2026-12-10, measured from a Mac with a PS4 pad connected (2500):
   ping 489 ms average, 20% lost, an 880K FTP upload 38 s or timing out; pad off (45000): ping 25 ms, 7.3 s. So while
   anything copies, WiFi gets the chip's own 45000 even with a pad; play (no FTP) keeps 2500. */
static volatile int bt_wifi_first_count;
static void bt_coex_update(bool force) {
  static uint32_t applied;
  bool pad = false;
  for(int i = 0; i < MAX_BT_HID_DEVICES; i++)
    if(bt_hid_device[i].dev_state != DEV_UNUSED && bt_hid_device[i].hid_host_cid) pad = true;
  bool ftp = bt_wifi_first_count > 0;
  uint32_t val = pad && !ftp ? BTC_PARAM8_PAD_US : BTC_PARAM8_IDLE_US;
  if(val == applied && !force) return;
  uint8_t buf[20] = "btc_params";
  uint32_t idx = 8;
  memcpy(buf + 11, &idx, 4);
  memcpy(buf + 15, &val, 4);
  int r = cyw43_ioctl(&cyw43_state, CYW43_IOCTL_SET_VAR, 19, buf, CYW43_ITF_STA);
  if(!r) applied = val;
  bt_debugf("radio sharing: btc_params 8 = %lu (%s), result %d", (unsigned long)val,
            ftp ? "FTP open: WiFi first" : pad ? "Bluetooth controller connected" : "no Bluetooth controller", r);
}

// applied on btstack's thread, where the pad events call bt_coex_update, so the chip is never set from two tasks
static void bt_main_coex(void *context) {
  (void)context;
  bt_coex_update(false);
}

void bluetooth_wifi_first(bool on) {
  static btstack_context_callback_registration_t coex_reg = { .callback = bt_main_coex };
  taskENTER_CRITICAL();                                 // FTP sessions run in their own tasks
  bt_wifi_first_count += on ? 1 : (bt_wifi_first_count > 0 ? -1 : 0);
  taskEXIT_CRITICAL();
  btstack_run_loop_execute_on_main_thread(&coex_reg);   // already queued: btstack keeps one (it reads the count then)
}

static btstack_packet_callback_registration_t hci_event_callback_registration;

/* A PS4 controller (DualShock 4) once known: the USB button map for its model, the light bar, and the requests
   that switch it to full reports (0x11), as Bluepad32 does. pid: 0x05c4 first model, 0x09cc second (or 0x0ba0,
   Sony's wireless adapter). */
const UsbGamepadMap *mcu_hw_find_gamepad_map(uint16_t vid, uint16_t pid, int version);   // mcu_hw.c
static void ds4_set_lightbar(uint16_t cid, uint8_t r, uint8_t g, uint8_t b);
static void ds4_setup(struct bt_hid_device_S *dev, uint16_t pid) {
  dev->ds4 = true;
  // Over Bluetooth the HID descriptor alone gives no button map (the buttons came in descriptor order, Square was
  // fire). Use the map the same controller gets over USB.
  const UsbGamepadMap *map = mcu_hw_find_gamepad_map(0x054c, pid, 0x0100);
  if(!map) map = mcu_hw_find_gamepad_map(0x054c, 0x09cc, 0x0100);
  for(int i = 0; map && i < MAX_BT_HID_REPORTS; i++)
    if(dev->rep[i].type == REPORT_TYPE_JOYSTICK) {
      dev->rep[i].map = map;
      dev->rep[i].map_found = 1;
      dev->rep[i].map_checked = 1;
      bt_debugf("PS4 controller (054c:%04x): using the '%s' button map", pid, map->name);
    }
  ds4_set_lightbar(dev->hid_host_cid, 0x00, 0x00, 0x40);   // blue: visible proof it was heard
  // EXPERIMENT (2026-11-04): Linux and the PS4 read the calibration (feature report 0x05 over Bluetooth) right
  // after connecting; the controller still hung up after ~2 s with only the light bar. Now the same set-up as
  // Bluepad32 (known to work with the DS4 on BTstack): the calibration feature report 0x02 (it "starts"
  // something when asked during the controller's initialisation), then 0xA3 (firmware version) once 0x02 is in.
  uint8_t st = hid_host_send_get_report(dev->hid_host_cid, HID_REPORT_TYPE_FEATURE, 0x02);
  bt_debugf("PS4 controller: calibration (feature 0x02) requested, status 0x%02x", st);
}

/* The Device ID record (SDP, PnP Information 0x1200: vendor 0x0201, product 0x0202, version 0x0203), read from every
   controller once it is connected, one at a time (BTstack's SDP client runs one query). A DS4 that is_ds4() missed
   (its descriptor differs) is set up from it; for the others it is only shown by "bt info". */
static bd_addr_t pnp_addr;
static bool pnp_busy;
static uint8_t pnp_buf[8];
static uint16_t pnp_vid, pnp_pid, pnp_ver;
static btstack_context_callback_registration_t pnp_reg;
static void pnp_start(void *ctx);

static struct bt_hid_device_S *get_dev_by_addr(const bd_addr_t addr) {
  for(int i = 0; i < MAX_BT_HID_DEVICES; i++)
    if(bt_hid_device[i].dev_state != DEV_UNUSED && !bd_addr_cmp(bt_hid_device[i].bd_addr, addr))
      return &bt_hid_device[i];
  return NULL;
}

static void pnp_next(void) {          // another connected controller still unread? then it is next
  for(int i = 0; i < MAX_BT_HID_DEVICES; i++)
    if(bt_hid_device[i].dev_state != DEV_UNUSED && bt_hid_device[i].up && !bt_hid_device[i].pnp_done) {
      bd_addr_copy(pnp_addr, bt_hid_device[i].bd_addr);
      pnp_busy = true;
      pnp_reg.callback = pnp_start;
      if(sdp_client_register_query_callback(&pnp_reg) != ERROR_CODE_SUCCESS) pnp_start(NULL);
      return;
    }
}

static void pnp_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size) {
  (void)channel; (void)size;
  if(packet_type != HCI_EVENT_PACKET) return;
  switch(hci_event_packet_get_type(packet)) {
  case SDP_EVENT_QUERY_ATTRIBUTE_VALUE: {
    uint16_t off = sdp_event_query_attribute_byte_get_data_offset(packet);
    uint16_t alen = sdp_event_query_attribute_byte_get_attribute_length(packet);
    if(off < sizeof(pnp_buf)) pnp_buf[off] = sdp_event_query_attribute_byte_get_data(packet);
    if(off + 1 == alen && alen <= sizeof(pnp_buf)) {
      uint16_t v = 0;
      if(de_element_get_uint16(pnp_buf, &v))
        switch(sdp_event_query_attribute_byte_get_attribute_id(packet)) {
        case BLUETOOTH_ATTRIBUTE_VENDOR_ID:  pnp_vid = v; break;
        case BLUETOOTH_ATTRIBUTE_PRODUCT_ID: pnp_pid = v; break;
        case 0x0203:                         pnp_ver = v; break;   // version
        }
    }
  } break;
  case SDP_EVENT_QUERY_COMPLETE: {
    struct bt_hid_device_S *dev = get_dev_by_addr(pnp_addr);
    bt_debugf("Device ID of %s: %04x:%04x version %04x (status 0x%02x)", bd_addr_to_str(pnp_addr), pnp_vid, pnp_pid,
              pnp_ver, sdp_event_query_complete_get_status(packet));
    if(dev) {
      dev->pnp_done = true;
      dev->pnp_vid = pnp_vid; dev->pnp_pid = pnp_pid; dev->pnp_ver = pnp_ver;
      if(!dev->ds4 && pnp_vid == 0x054c && (pnp_pid == 0x05c4 || pnp_pid == 0x09cc || pnp_pid == 0x0ba0)) {
        bt_debugf("a PS4 controller that its descriptor did not show (%u bytes, report 0x11 %s): set up now",
                  dev->desc_len, dev->desc_has_11 ? "declared" : "not declared");
        ds4_setup(dev, pnp_pid);
      }
    }
    pnp_busy = false;
    pnp_next();
  } break;
  default:
    break;
  }
}

static void pnp_start(void *ctx) {
  (void)ctx;
  pnp_vid = pnp_pid = pnp_ver = 0;
  memset(pnp_buf, 0, sizeof(pnp_buf));
  uint8_t st = sdp_client_query_uuid16(&pnp_handler, pnp_addr, BLUETOOTH_SERVICE_CLASS_PNP_INFORMATION);
  if(st != ERROR_CODE_SUCCESS) {
    bt_debugf("Device ID query for %s not started (0x%02x)", bd_addr_to_str(pnp_addr), st);
    struct bt_hid_device_S *dev = get_dev_by_addr(pnp_addr);
    if(dev) dev->pnp_done = true;      // not again: "bt info" shows it as not given
    pnp_busy = false;
    pnp_next();
  }
}

// SDP
static uint8_t hid_descriptor_storage[MAX_ATTRIBUTE_VALUE_SIZE];

//static hid_protocol_mode_t hid_host_report_mode = HID_PROTOCOL_MODE_REPORT_WITH_FALLBACK_TO_BOOT;
static hid_protocol_mode_t hid_host_report_mode = HID_PROTOCOL_MODE_REPORT;

static struct bt_hid_device_S *get_dev_by_hid_cid(uint16_t cid) {
  for(int i=0;i<MAX_BT_HID_DEVICES;i++)
    if(bt_hid_device[i].dev_state != DEV_UNUSED)
      if(bt_hid_device[i].hid_host_cid == cid)
	return &bt_hid_device[i];
  
  return NULL;
}

/* ---- PS4 controller (DualShock 4) ----
   Over Bluetooth a DS4 starts with short "basic" reports (id 0x01) and hung up after about 2 s (HCI reason
   0x13) when the host never talked to it. Hosts that support it send output report 0x11 (light bar, rumble).
   EXPERIMENT (2026-11-04): send one 0x11 that sets the light bar once the descriptor is in. A DS4 is told by
   its long descriptor declaring report 0x11 (0x85 0x11). Layout as Linux' hid-playstation:
   0 id 0x11, 1 hw control (0x80 HID | 0x40 CRC32), 2 audio, 3 valid flags (1 motor, 2 light bar, 4 blink),
   6/7 motors, 8-10 red green blue, 11/12 blink on/off, 74-77 CRC32 (LE) over 0xA2 and bytes 0-73. */
#define DS4_REPORT_LEN 78

static volatile bool bt_scanning;   // an inquiry runs (bluetooth_scan() to GAP_EVENT_INQUIRY_COMPLETE), for "bt list"


static bool is_ds4(const uint8_t *d, uint16_t len) {
  if(len < 400) return false;
  for(uint16_t i = 0; i + 1 < len; i++)
    if(d[i] == 0x85 && d[i + 1] == 0x11) return true;
  return false;
}

static uint32_t crc32_update(uint32_t crc, const uint8_t *p, int n) {
  while(n--) {
    crc ^= *p++;
    for(int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & -(crc & 1));
  }
  return crc;
}

static void ds4_set_lightbar(uint16_t cid, uint8_t r, uint8_t g, uint8_t b) {
  static uint8_t out[DS4_REPORT_LEN - 1];   // hid_host_send_report() sends 0xA2, the id, then this; must outlive the call
  uint8_t full[DS4_REPORT_LEN] = {0};
  full[0] = 0x11;
  full[1] = 0xC4;          // HID | CRC32 | poll interval 4, as Bluepad32 sends it
  full[3] = 0x07;
  full[8] = r; full[9] = g; full[10] = b;
  const uint8_t hdr = 0xA2;
  uint32_t crc = crc32_update(0xFFFFFFFFu, &hdr, 1);
  crc = ~crc32_update(crc, full, DS4_REPORT_LEN - 4);
  full[74] = crc; full[75] = crc >> 8; full[76] = crc >> 16; full[77] = crc >> 24;
  memcpy(out, full + 1, sizeof(out));
  uint8_t status = hid_host_send_report(cid, 0x11, out, sizeof(out));
  bt_debugf("PS4 controller: light bar report queued, status 0x%02x", status);
}

static void packet_handler (uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size){
  UNUSED(channel);
  UNUSED(size);

  //bt_debugf("packet_handler(%d, %d, %d)", packet_type, channel, size);
  //  if(size) hexdump(packet, size);
  
  bd_addr_t event_addr;
  uint32_t  class_of_device;
  uint8_t   status;
  
  switch (packet_type) {
  case HCI_EVENT_PACKET:
    switch (hci_event_packet_get_type(packet)) {
    case BTSTACK_EVENT_STATE:
      if (btstack_event_state_get_state(packet) == HCI_STATE_WORKING) {
	bt_debugf("BTStack up and working");
	bt_coex_update(true);
      }
      break;

    case GAP_EVENT_INQUIRY_RESULT:
      // get class of device, mask Limited Discoverable Mode
      class_of_device = gap_event_inquiry_result_get_class_of_device(packet) & 0xdfff;
      gap_event_inquiry_result_get_bd_addr(packet, event_addr);

      // https://bluetooth-pentest.narod.ru/software/bluetooth_class_of_device-service_generator.html      
      // COD 504 - Peripheral; Joystick      
      // COD 508 - Peripheral; Gamepad      
      // COD 540 - Peripheral; Keyboard
      // COD 580 - Peripheral; Pointing Device
      if((class_of_device == 0x504) || (class_of_device == 0x508) ||
	 (class_of_device == 0x540) || (class_of_device == 0x580)) {
	bt_debugf("%s class device found: %s",
		  (class_of_device == 0x504)?"Joystick":
		  (class_of_device == 0x508)?"Gamepad":
		  (class_of_device == 0x540)?"Keyboard":
		  "Mouse", bd_addr_to_str(event_addr));

	// search a free hid slot
	for(int i=0;i<MAX_BT_HID_DEVICES;i++) {
	  if(bt_hid_device[i].dev_state == DEV_UNUSED) {
	    memcpy(bt_hid_device[i].bd_addr, event_addr, 6);
	    bt_hid_device[i].dev_state = DEV_DETECTED; bt_hid_device[i].ds4 = false; bt_hid_device[i].on_cable = -1;

	    gap_inquiry_stop();
	    return;
	  }
	}
      } else
	bt_debugf("Unsupported device found: %s with COD: 0x%06x",
		  bd_addr_to_str(event_addr), (int) class_of_device);
      break;
      
    case GAP_EVENT_INQUIRY_COMPLETE:
      bt_debugf("GAP_EVENT_INQUIRY_COMPLETE");
      bt_scanning = false;
      
      // check if one entry contains a freshly detected device
      for(int i=0;i<MAX_BT_HID_DEVICES;i++) {
	if(bt_hid_device[i].dev_state == DEV_DETECTED) {
	  
	  bt_debugf("Start to connect and query for HID service: %s",
		    bd_addr_to_str(bt_hid_device[i].bd_addr));
	  
	  status = hid_host_connect(bt_hid_device[i].bd_addr,
				    hid_host_report_mode,
				    &bt_hid_device[i].hid_host_cid);
	  if (status != ERROR_CODE_SUCCESS) {
	    // TODO: this sometimes reports a failure "ERROR_CODE_COMMAND_DISALLOWED" and
	    // is actually connected, anyway.	    
	    bt_debugf("HID host connect failed, status 0x%02x.", status);
	    bt_hid_device[i].dev_state = DEV_UNUSED;

	    hid_host_disconnect(bt_hid_device[i].hid_host_cid);
	  } else {
	    bt_debugf("HID host connected, cid 0x%x.", bt_hid_device[i].hid_host_cid);
	    bt_hid_device[i].dev_state = DEV_CONNECTING;
	  }
	  
	  return;
	}
	break;
      }
      break;
      
    case HCI_EVENT_QOS_SETUP_COMPLETE:
      bt_qos_status = packet[2];
      bt_qos_latency = little_endian_read_32(packet, 15);
      bt_debugf("QoS on link 0x%04x: status 0x%02x, service %u, latency %lu us", little_endian_read_16(packet, 3),
		bt_qos_status, packet[6], (unsigned long)bt_qos_latency);
      break;

    case HCI_EVENT_MODE_CHANGE:
      bt_mode_changes++;
      bt_last_mode = hci_event_mode_change_get_mode(packet);
      bt_last_interval = hci_event_mode_change_get_interval(packet);
      bt_debugf("link 0x%04x mode %d (0 active, 2 sniff), interval %u slots",
		hci_event_mode_change_get_handle(packet), bt_last_mode, bt_last_interval);
      break;

    // why a link ends and how pairing goes: a PS4 controller connected and dropped after about a second
    case HCI_EVENT_DISCONNECTION_COMPLETE:
      bt_debugf("link 0x%04x closed, reason 0x%02x",
		hci_event_disconnection_complete_get_connection_handle(packet),
		hci_event_disconnection_complete_get_reason(packet));
      break;
    case HCI_EVENT_AUTHENTICATION_COMPLETE:
      bt_debugf("authentication complete, status 0x%02x", hci_event_authentication_complete_get_status(packet));
      break;
    case HCI_EVENT_ENCRYPTION_CHANGE:
      bt_debugf("encryption %s, status 0x%02x", hci_event_encryption_change_get_encryption_enabled(packet) ? "on" : "off",
		hci_event_encryption_change_get_status(packet));
      break;
    case HCI_EVENT_LINK_KEY_REQUEST:
      bt_debugf("link key requested");
      break;
    case HCI_EVENT_LINK_KEY_NOTIFICATION:
      bt_debugf("link key received (bonded), type %d", packet[24]);   // after the address (6) and the key (16)
      break;
    case HCI_EVENT_IO_CAPABILITY_REQUEST:
      bt_debugf("simple pairing: io capability requested");
      break;
    case HCI_EVENT_USER_CONFIRMATION_REQUEST:
      bt_debugf("simple pairing: confirmation requested");
      break;
    case HCI_EVENT_SIMPLE_PAIRING_COMPLETE:
      bt_debugf("simple pairing complete, status 0x%02x", hci_event_simple_pairing_complete_get_status(packet));
      break;

    case HCI_EVENT_PIN_CODE_REQUEST:
      // inform about pin code request
      bt_debugf("Pin code request - using '123456'");
      hci_event_pin_code_request_get_bd_addr(packet, event_addr);
      gap_pin_code_response(event_addr, "123456");
      menu_notify(MENU_EVENT_BLUETOOTH_PIN_CODE_REQUEST);
      break;

    case HCI_EVENT_HID_META:
      // bt_debugf("HCI_EVENT_HID_META(0x%02x)", hci_event_hid_meta_get_subevent_code(packet));
      
      switch (hci_event_hid_meta_get_subevent_code(packet)) {
      case HID_SUBEVENT_SNIFF_SUBRATING_PARAMS:
	bt_debugf("HID_SUBEVENT_SNIFF_SUBRATING_PARAMS");
	break;
	
      case HID_SUBEVENT_INCOMING_CONNECTION: {
	// There is an incoming connection: we can accept it or decline it.
	// The hid_host_report_mode in the hid_host_accept_connection function 
	// allows the application to request a protocol mode. 
	// For available protocol modes, see hid_protocol_mode_t in btstack_hid.h file. 
	uint16_t hid_cid = hid_subevent_incoming_connection_get_hid_cid(packet);

	struct bt_hid_device_S *dev = NULL;

	// find a free entry
	for(int i=0;i<MAX_BT_HID_DEVICES&&!dev;i++) {
	  if(bt_hid_device[i].dev_state == DEV_UNUSED) {
	    dev = &bt_hid_device[i];
	    dev->dev_state = DEV_DETECTED; dev->ds4 = false; dev->on_cable = -1;
	    dev->hid_host_cid = hid_cid;
	    hid_subevent_incoming_connection_get_address(packet, dev->bd_addr);
	  }
	}
	
	if(!dev) {
	  bt_debugf("HID_SUBEVENT_INCOMING_CONNECTION: No matching device entry");	  
	  hid_host_decline_connection(hid_cid);
	  return;
	}

	// Stop any inquiry in progress
	gap_inquiry_stop();
	
	bt_debugf("Accepting incoming connection from %s", bd_addr_to_str(dev->bd_addr));
	hid_host_accept_connection(hid_cid, hid_host_report_mode);
      } break;
	
      case HID_SUBEVENT_CONNECTION_OPENED: {
	struct bt_hid_device_S *dev = get_dev_by_hid_cid(hid_subevent_connection_opened_get_hid_cid(packet));

	if(!dev)
	  bt_debugf("HID_SUBEVENT_CONNECTION_OPENED: No matching device entry");
	else {	
	  // The status field of this event indicates if the control and interrupt
	  // connections were opened successfully.
	  status = hid_subevent_connection_opened_get_status(packet);
	  if (status != ERROR_CODE_SUCCESS) {
	    bt_debugf("Connection failed, status 0x%02x", status);
	    dev->hid_host_cid = 0;
	    return;
	  }

	  dev->hid_host_cid = hid_subevent_connection_opened_get_hid_cid(packet);
	  dev->con_handle = hid_subevent_connection_opened_get_con_handle(packet);
	  bt_coex_update(false);           // a controller: Bluetooth gets more frequent turns
	  bt_debugf("HID Host connected.");
	}
      } break;

      case HID_SUBEVENT_DESCRIPTOR_AVAILABLE: {
	struct bt_hid_device_S *dev = get_dev_by_hid_cid(hid_subevent_descriptor_available_get_hid_cid(packet));

	if(!dev)
	  bt_debugf("HID_SUBEVENT_DESCRIPTOR_AVAILABLE: No matching device entry");
	else {	
	  bt_debugf("HID_SUBEVENT_DESCRIPTOR_AVAILABLE");
	  // This event follows a HID_SUBEVENT_CONNECTION_OPENED event. 
	  // For incoming connections, i.e. HID Device initiating the connection,
	  // the HID_SUBEVENT_DESCRIPTOR_AVAILABLE is delayed, and some HID  
	  // reports may be received via HID_SUBEVENT_REPORT event. It is up to 
	  // the application if these reports should be buffered or ignored until 
	  // the HID descriptor is available.
	  status = hid_subevent_descriptor_available_get_status(packet);
	  if(status == ERROR_CODE_SUCCESS) {
	    const uint8_t *hid_descriptor = hid_descriptor_storage_get_descriptor_data(dev->hid_host_cid);
	    uint16_t hid_descriptor_len = hid_descriptor_storage_get_descriptor_len(dev->hid_host_cid);
	    bt_debugf("hid descriptor (%d):", hid_descriptor_len);
	    hexdump(hid_descriptor, hid_descriptor_len);
	    bool ds4 = is_ds4(hid_descriptor, hid_descriptor_len);   // before the parser moves the pointer
	    dev->ds4 = false;                                          // ds4_setup() sets it, below
	    dev->desc_len = hid_descriptor_len;
	    dev->desc_has_11 = false;
	    for(uint16_t k = 0; k + 1 < hid_descriptor_len; k++)
	      if(hid_descriptor[k] == 0x85 && hid_descriptor[k + 1] == 0x11) dev->desc_has_11 = true;
	    dev->pnp_done = false;
	    dev->pnp_vid = dev->pnp_pid = dev->pnp_ver = 0;
	    dev->rep_n01 = dev->rep_n11 = dev->rep_nother = 0;
	    dev->last_len = 0;
	    dev->battery_valid = false;
	    dev->on_cable = -1;

	    // Bluetooth devices have a tendency to report mutliple report types. This happens less often with
	    // USB devices as these can have multiple interfaces and can expose different capabilities that way.

	    // clear all reports
	    for(int i=0;i<MAX_BT_HID_REPORTS;i++)
	      dev->rep[i].type = REPORT_TYPE_NONE;

	    // parse all report descriptors
	    for(int i=0;(i<MAX_BT_HID_REPORTS) && hid_descriptor_len;i++)  {
	      uint16_t rbytes;
	      if(parse_report_descriptor(hid_descriptor, hid_descriptor_len, &dev->rep[i], &rbytes)) {
		if(dev->rep[i].type == REPORT_TYPE_JOYSTICK)
		  dev->state[i].joystick.js_index = hid_allocate_joystick();
		
		// report descriptors successfully parsed, try to parse further descriptors
		hid_descriptor_len -= rbytes;
		hid_descriptor += rbytes;

	      } else
		hid_descriptor_len = 0;
	    }
	      
	    // check if any usable report has been found
	    if(dev->rep[0].type == REPORT_TYPE_NONE) {	      
	      // report parsing failed, reject device
	      hid_host_disconnect(dev->hid_host_cid);
	    } else {
	      // the same pad already on the cable (it gave its address over USB): its input here does not count
	      int usb = -1;
	      uint8_t usb_js = mcu_hw_usb_pad_by_bt_addr(dev->bd_addr, &usb);
	      if(usb_js != NO_JOYSTICK) {
	        for(int i = 0; i < MAX_BT_HID_REPORTS; i++)
	          if(dev->rep[i].type == REPORT_TYPE_JOYSTICK) hid_joystick_handover(dev->state[i].joystick.js_index, usb_js);
	        dev->on_cable = usb;
	        bt_debugf("b%d is u%d's pad (%s): the cable wins", (int)(dev - bt_hid_device), usb, bd_addr_to_str(dev->bd_addr));
	      }
	      dev->up = true;
	      menu_notify(MENU_EVENT_BLUETOOTH_CONNECTED);
	      if(ds4) ds4_setup(dev, 0x09cc);   // known from its descriptor at once (the second model, tested)
	      // the Device ID record: the model for "bt info", and a DS4 the descriptor test missed is set up from it
	      if(!pnp_busy) pnp_next();
	    }

	  } else {
	    fatal_debugf("Cannot handle input report, HID Descriptor is not available, status 0x%02x", status);
	    hid_host_disconnect(dev->hid_host_cid);
	  }
	}
      } break;
	
      case HID_SUBEVENT_GET_REPORT_RESPONSE: {
	const uint8_t *r = hid_subevent_get_report_response_get_report(packet);
	uint16_t rlen = hid_subevent_get_report_response_get_report_len(packet);
	bt_debugf("feature/get report answered: handshake 0x%02x, %d bytes, id 0x%02x",
		  hid_subevent_get_report_response_get_handshake_status(packet), rlen, rlen > 1 ? r[1] : 0);
	// Bluepad32 asks for the firmware version (0xA3) once the calibration (0x02) is in
	struct bt_hid_device_S *gdev = get_dev_by_hid_cid(hid_subevent_get_report_response_get_hid_cid(packet));
	if(gdev && gdev->ds4 && rlen > 1 && r[1] == 0x02) {
	  uint8_t st = hid_host_send_get_report(gdev->hid_host_cid, HID_REPORT_TYPE_FEATURE, 0xA3);
	  bt_debugf("PS4 controller: firmware version (feature 0xA3) requested, status 0x%02x", st);
	}
      } break;

      case HID_SUBEVENT_REPORT: {
	struct bt_hid_device_S *dev = get_dev_by_hid_cid(hid_subevent_report_get_hid_cid(packet));

	if(!dev)
	  bt_debugf("HID_SUBEVENT_REPORT: No matching device entry");
	else {
	  uint8_t const* data = hid_subevent_report_get_report(packet);
	  uint16_t len = hid_subevent_report_get_report_len(packet);
	  if(len >= 2 && data[0] == 0xa1) {   // for "bt info": which reports come, and the last one
	    if(data[1] == 0x01) dev->rep_n01++; else if(data[1] == 0x11) dev->rep_n11++; else dev->rep_nother++;
	    dev->last_id = data[1];
	    dev->last_len = len - 2;
	    memset(dev->last, 0, sizeof(dev->last));
	    memcpy(dev->last, data + 2, (size_t)(len - 2) < sizeof(dev->last) ? (size_t)(len - 2) : sizeof(dev->last));
	  }
	  {
	    uint32_t now = time_us_32();
	    if(dev->st_n) {
	      uint32_t gap = now - dev->st_last_us, ms = gap / 1000;
	      if(gap > dev->st_max_us) dev->st_max_us = gap;
	      dev->st_hist[ms < 5 ? 0 : ms < 10 ? 1 : ms < 20 ? 2 : ms < 50 ? 3 : ms < 100 ? 4 : ms < 500 ? 5 : 6]++;
	    }
	    dev->st_last_us = now;
	    dev->st_n++;
	  }
#if BT_REPORT_DEBUG
	  bt_debugf("HID_SUBEVENT_REPORT");
	  printf("Report "); hexdump(data, len);
#endif

	  // PS4 controller in full mode (after the 0x11 output report): a1 11 <2 bytes> then the same 9 bytes
	  // as the basic report a1 01 <9 bytes> that the descriptor describes, so pass those on as a basic report
	  uint8_t ds4_basic[11];
	  // the battery: in the full report the status byte is at 4 + 29 (a1 11, 2 bytes, then the common part as in
	  // Linux' hid-playstation, whose status[0] is at offset 29)
	  if(dev->ds4 && len > 33 && data[0] == 0xa1 && data[1] == 0x11) {
	    dev->battery_raw = data[33];
	    dev->battery_valid = true;
	  }
	  if(dev->ds4 && len >= 13 && data[0] == 0xa1 && data[1] == 0x11) {
	    ds4_basic[0] = 0xa1; ds4_basic[1] = 0x01;
	    memcpy(ds4_basic + 2, data + 4, 9);
	    data = ds4_basic; len = sizeof(ds4_basic);
	  }
	  
	  if(dev->on_cable >= 0) break;   // the same pad on the cable counts there (battery and counters above still kept)

	  if(data[0] == 0xa1) {	   // report type: "input report"
	    data++; len--;         // skip report type
	    
	    // If no report id is included in a the report, then only
	    // one type of report can exist as otherwise the different
	    // reports could not be distinguished.
	    if(!dev->rep[0].report_id_present) {
	      hid_parse(&dev->rep[0], &dev->state[0], data, len);
	    } else {
	      // report id's are present, so check which report description
	      // the current report matches
	      for(int i=0;i<MAX_BT_HID_REPORTS;i++) {
		// check report id if present
		if(dev->rep[i].report_id_present && (len-1 == dev->rep[i].report_size)) {
		  if(data[0] == dev->rep[i].report_id) {
#if BT_REPORT_DEBUG
		    bt_debugf("report %d matches id %d", i, dev->rep[i].report_id);
#endif
		    hid_parse(&dev->rep[i], &dev->state[i], data, len);
		  }
		}
	      }
	    }
	  }
	}
      } break;
	
      case HID_SUBEVENT_SET_PROTOCOL_RESPONSE:
	// For incoming connections, the library will set the protocol mode of the
	// HID Device as requested in the call to hid_host_accept_connection. The event 
	// reports the result. For connections initiated by calling hid_host_connect, 
	// this event will occur only if the established report mode is boot mode.
	status = hid_subevent_set_protocol_response_get_handshake_status(packet);
	if (status != HID_HANDSHAKE_PARAM_TYPE_SUCCESSFUL){
	  bt_debugf("Error set protocol, status 0x%02x", status);
	  break;
	}
	switch ((hid_protocol_mode_t)hid_subevent_set_protocol_response_get_protocol_mode(packet)){
	case HID_PROTOCOL_MODE_BOOT:
	  bt_debugf("Protocol mode set: BOOT.");
	  break;  
	case HID_PROTOCOL_MODE_REPORT:
	  bt_debugf("Protocol mode set: REPORT.");
	  break;
	default:
	  bt_debugf("Unknown protocol mode.");
	  break; 
	}
	break;
	
      case HID_SUBEVENT_CONNECTION_CLOSED: {
	struct bt_hid_device_S *dev = get_dev_by_hid_cid(hid_subevent_connection_closed_get_hid_cid(packet));

	if(!dev)
	  bt_debugf("HID_SUBEVENT_CONNECTION_CLOSED: No matching device entry");
	else {	
	  bt_debugf("HID Host disconnected.");
	  // The connection was closed.

	  // release all joysticks
	  for(int i=0;i<MAX_BT_HID_REPORTS;i++)
	    if(dev->rep[i].type == REPORT_TYPE_JOYSTICK)
	      hid_release_joystick(dev->state[i].joystick.js_index);
	    
	  // mark the list entry as free/unused
	  dev->dev_state = DEV_UNUSED;
	  dev->hid_host_cid = 0;
	  dev->up = false;
	  dev->battery_valid = false;
	  if(dev->on_cable >= 0) bt_debugf("b%d left Bluetooth while on the cable (u%d)", (int)(dev - bt_hid_device), dev->on_cable);
	  dev->on_cable = -1;
	  bt_coex_update(false);           // the last controller gone: WiFi gets its full share back

	  menu_notify(MENU_EVENT_BLUETOOTH_DISCONNECTED);
	}
      } break;
        
      default:
	break;				    
      }
      break;

    default:
      // bt_debugf("HCI_EVENT(0x%02x)", hci_event_packet_get_type(packet));
      break;
    }
    break;
  }
}

#ifdef ENABLE_BTSTACK_LOGGING
static void bt_log_reset(void) { }

static void bt_log_packet(uint8_t packet_type, uint8_t in, uint8_t *packet, uint16_t len) {
  // HCI in full, ACL (L2CAP) with the first bytes; game pad input reports (L2CAP payload 0xA1) only counted
  static uint32_t reports;
  if(packet_type == HCI_ACL_DATA_PACKET && in && len > 8 && packet[8] == 0xA1) { reports++; return; }
  const char *t = packet_type == HCI_COMMAND_DATA_PACKET ? "CMD" : packet_type == HCI_EVENT_PACKET ? "EVT" :
                  packet_type == HCI_ACL_DATA_PACKET ? "ACL" : "PKT";
  printf("HCI %s %s len %u (reports so far %lu):", in ? "<-" : "->", t, len, (unsigned long)reports);
  for(uint16_t i = 0; i < len && i < 32; i++) printf(" %02x", packet[i]);
  printf(len > 32 ? " ...\n" : "\n");
}

static void bt_log_message(int log_level, const char * format, va_list argptr) {
  if(log_level == HCI_DUMP_LOG_LEVEL_ERROR)     printf("\033[1;31mBT ERR: ");
  else if(log_level == HCI_DUMP_LOG_LEVEL_INFO) printf("\033[1;36mBT INF: ");
  else                                          printf("\033[1;33mBT DBG: ");  
  vprintf(format, argptr);
  printf("\033[0m\n");
}

static hci_dump_t hci_dump_impl = {
  .reset = bt_log_reset,
  .log_packet = bt_log_packet,
  .log_message = bt_log_message
};
#endif // ENABLE_BTSTACK_LOGGING

void bluetooth_init(void) {
  bt_debugf("init");

  for(int i=0;i<MAX_BT_HID_DEVICES;i++)
  { bt_hid_device[i].dev_state = DEV_UNUSED; bt_hid_device[i].on_cable = -1; }

#ifdef ENABLE_BTSTACK_LOGGING
  hci_dump_init(&hci_dump_impl);
#endif
  
  // ============ setup bluetooth =============
  // Initialize L2CAP
  l2cap_init();

  gap_set_local_name("MiSTle FPGA Companion");

  // BTstack 1.8.2+ (8a8b616, used on the Pico 2 W since 2026-11-05) no longer confirms "just works" pairing by
  // itself (the SDK's older one did): a new PS4 controller stopped at "confirmation requested". Bluepad32 does the
  // same two settings; the key size one keeps older pads that negotiate 7..15-byte keys from being refused.
  gap_ssp_set_auto_accept(1);
  gap_set_required_encryption_key_size(7);

  // A minimal SDP server with a Device ID record, as Bluepad32 has. A paired PS4 controller that reconnects
  // (PS button) first opens SDP (PSM 1) on the host: without a server that was refused ("PSM not supported")
  // and the controller hung up. Bluepad32: "required by DualShock 4 and DualSense controllers during reconnection".
  static uint8_t device_id_sdp_record[100];
  sdp_init();
  device_id_create_sdp_record(device_id_sdp_record, 0x10003, DEVICE_ID_VENDOR_ID_SOURCE_BLUETOOTH,
                              BLUETOOTH_COMPANY_ID_BLUEKITCHEN_GMBH, 1, 1);
  sdp_register_service(device_id_sdp_record);

  // Initialize HID Host
  hid_host_init(hid_descriptor_storage, sizeof(hid_descriptor_storage));
  hid_host_register_packet_handler(packet_handler);
  
  // Allow sniff mode requests by HID device and support role switch
  gap_set_default_link_policy_settings(LM_LINK_POLICY_ENABLE_SNIFF_MODE | LM_LINK_POLICY_ENABLE_ROLE_SWITCH);
  
  // try to become master on incoming connections
  hci_set_master_slave_policy(HCI_ROLE_MASTER);
  
  // register for HCI events
  hci_event_callback_registration.callback = &packet_handler;
  hci_add_event_handler(&hci_event_callback_registration);

  // BLE link to the touchscreen (compiled in with ENABLE_BLE_LINK)
  ble_link_init();

  // make discoverable to allow HID device to initiate connection
  gap_discoverable_control(1);
  
  // turn on!
  hci_power_control(HCI_POWER_ON);
}

bool bluetooth_running(void) { return hci_get_state() == HCI_STATE_WORKING; }

void bluetooth_run(void) {
  bt_debugf("entering main loop");
  
  // this loop will never terminate
  btstack_run_loop_execute();
}

void bluetooth_scan(void) {
  bt_debugf("Starting 10 second inquiry scan..");
  bt_scanning = true;
  gap_inquiry_start(10);   // start scanning for 5 seconds
}

/* ---- the shell's "bt" command (telnetd.c), also what the touch screens' Controllers page uses ----
   bt [list]            one line per controller, Bluetooth and USB:
                          pad <id> <bt|usb> <address> <battery %|-> <power 0 battery|1 charging|2 full on cable> <connected|connecting> <name...>
                        and "scanning" while a search runs
   bt scan              start the same 10 s search as the OSD's Scan Bluetooth
   bt disconnect <id>   drop a Bluetooth connection (a PS4 controller then switches itself off)
   Scan and disconnect run on BTstack's own thread; the list only reads. */

// DS4 status byte -> percent and power, as Linux' hid-playstation does it: the level is 0-10 (11 = full, only
// with the cable), 0x10 = cable plugged in. power: 0 on battery, 1 charging, 2 full on the cable.
void bluetooth_ds4_battery(uint8_t raw, int *percent, int *power) {
  int level = raw & 0x0f;
  *power = !(raw & 0x10) ? 0 : level <= 10 ? 1 : 2;
  *percent = level >= 10 ? 100 : level * 10 + 5;
}

static const char *bt_type_name(const struct bt_hid_device_S *d) {
  if(d->ds4) return "PS4 Controller";
  switch(d->rep[0].type) {
  case REPORT_TYPE_KEYBOARD: return "Keyboard";
  case REPORT_TYPE_MOUSE:    return "Mouse";
  case REPORT_TYPE_JOYSTICK: return "Gamepad";
  default:                   return "Bluetooth device";
  }
}

/* A PS4 pad on the cable and on Bluetooth (docs/pad-cable-and-bluetooth-spec-2026-12-19.md), called from the USB
   task: only on_cable is written here; the port moves in hid_joystick_handover(). */
uint8_t bluetooth_pad_cable_in(const uint8_t addr[6], int usb_idx, int *bt_idx) {
  for(int i = 0; i < MAX_BT_HID_DEVICES; i++) {
    struct bt_hid_device_S *d = &bt_hid_device[i];
    if(d->dev_state == DEV_UNUSED || !d->up || bd_addr_cmp(d->bd_addr, addr)) continue;
    for(int r = 0; r < MAX_BT_HID_REPORTS; r++)
      if(d->rep[r].type == REPORT_TYPE_JOYSTICK) {
        d->on_cable = (int8_t)usb_idx;
        *bt_idx = i;
        return d->state[r].joystick.js_index;
      }
  }
  return NO_JOYSTICK;
}

uint8_t bluetooth_pad_cable_out(int usb_idx, int *bt_idx) {
  for(int i = 0; i < MAX_BT_HID_DEVICES; i++) {
    struct bt_hid_device_S *d = &bt_hid_device[i];
    if(d->on_cable != usb_idx) continue;
    d->on_cable = -1;
    if(d->dev_state == DEV_UNUSED || !d->up) continue;
    for(int r = 0; r < MAX_BT_HID_REPORTS; r++)
      if(d->rep[r].type == REPORT_TYPE_JOYSTICK) {
        *bt_idx = i;
        return d->state[r].joystick.js_index;
      }
  }
  return NO_JOYSTICK;
}

static void bt_main_scan(void *ctx) { (void)ctx; if(!bt_scanning) bluetooth_scan(); }

/* "bt poll <ms>": ask the cyw43 driver to look at the chip every <ms>, as if its interrupt had come. Test for
   Bluetooth reports that waited 50-100 ms: the driver only reads the chip on the WL_HOST_WAKE interrupt or its own
   50 ms sleep check. 0 = off. */
static volatile uint32_t bt_poll_ms;
static TaskHandle_t bt_poll_task_handle;
static void bt_poll_task(__attribute__((unused)) void *p) {
  for(;;) {
    uint32_t ms = bt_poll_ms;
    if(!ms) { ulTaskNotifyTake(pdTRUE, portMAX_DELAY); continue; }
    vTaskDelay(pdMS_TO_TICKS(ms) ? pdMS_TO_TICKS(ms) : 1);
    if(bt_poll_ms && cyw43_poll) cyw43_schedule_internal_poll_dispatch(cyw43_poll);
  }
}

/* test switches for the Bluetooth timing (2026-12-05), all run on BTstack's thread */
static void bt_main_adv(void *ctx) { gap_advertisements_enable((int)(intptr_t)ctx); }
static void bt_main_discoverable(void *ctx) { gap_discoverable_control((int)(intptr_t)ctx); }
static void bt_main_qos(void *ctx) {
  uint32_t latency = (uint32_t)(uintptr_t)ctx;
  for(int i = 0; i < MAX_BT_HID_DEVICES; i++) {
    struct bt_hid_device_S *d = &bt_hid_device[i];
    if(d->dev_state == DEV_UNUSED || !d->hid_host_cid) continue;
    // guaranteed service: the controller then polls the link at least once per latency (Tpoll)
    uint8_t st = hci_send_cmd(&hci_qos_setup, d->con_handle, 0, 0x02, 0, 0, latency, 0xffffffff);
    bt_debugf("QoS setup %lu us on link 0x%04x: send status 0x%02x", (unsigned long)latency, d->con_handle, st);
  }
}

static void bt_main_disconnect(void *ctx) {
  struct bt_hid_device_S *d = &bt_hid_device[(int)(intptr_t)ctx];
  if(d->dev_state != DEV_UNUSED && d->hid_host_cid) {
    bt_debugf("disconnecting %s on request", bd_addr_to_str(d->bd_addr));
    hid_host_disconnect(d->hid_host_cid);
  }
}

void bluetooth_command(const char *args, void (*out)(void *ctx, const char *s), void *ctx) {
  static btstack_context_callback_registration_t scan_reg, disc_reg;
  char line[160];
  while(*args == ' ') args++;

  if(!*args || !strncmp(args, "list", 4)) {
    int n = 0;
    for(int i = 0; i < MAX_BT_HID_DEVICES; i++) {
      const struct bt_hid_device_S *d = &bt_hid_device[i];
      if(d->dev_state == DEV_UNUSED) continue;
      char bat[8] = "-";
      int chg = 0;
      if(d->ds4 && d->battery_valid) {
        int pct;
        bluetooth_ds4_battery(d->battery_raw, &pct, &chg);
        snprintf(bat, sizeof(bat), "%d", pct);
      }
      char cable[20] = "";
      if(d->on_cable >= 0) snprintf(cable, sizeof(cable), " (on cable: u%d)", d->on_cable);
      snprintf(line, sizeof(line), "pad b%d bt %s %s %d %s %s%s\r\n", i, bd_addr_to_str(d->bd_addr), bat, chg,
               d->up ? "connected" : "connecting", bt_type_name(d), cable);
      out(ctx, line);
      n++;
    }
    n += mcu_hw_usb_pad_list(out, ctx);
    if(bt_scanning) out(ctx, "scanning\r\n");
    if(!n) out(ctx, "no controllers\r\n");
  } else if(!strncmp(args, "scan", 4)) {
    scan_reg.callback = bt_main_scan;
    scan_reg.context = NULL;
    btstack_run_loop_execute_on_main_thread(&scan_reg);
    out(ctx, "OK, scanning for 10 s (put the controller in pairing mode)\r\n");
  } else if(!strncmp(args, "disconnect", 10)) {
    const char *p = args + 10;
    while(*p == ' ') p++;
    int i = (p[0] == 'b' && p[1] >= '0' && p[1] <= '9') ? p[1] - '0' : -1;
    if(i < 0 || i >= MAX_BT_HID_DEVICES || bt_hid_device[i].dev_state == DEV_UNUSED) {
      out(ctx, "ERROR: no such Bluetooth controller (use the id from 'bt list', e.g. b0; USB ones are unplugged)\r\n");
      return;
    }
    disc_reg.callback = bt_main_disconnect;
    disc_reg.context = (void *)(intptr_t)i;
    btstack_run_loop_execute_on_main_thread(&disc_reg);
    out(ctx, "OK\r\n");
  } else if(!strncmp(args, "adv ", 4) || !strncmp(args, "discoverable ", 13) || !strncmp(args, "qos ", 4)) {
    static btstack_context_callback_registration_t knob_reg;
    const char *v = strchr(args, ' ') + 1;
    while(*v == ' ') v++;
    if(args[0] == 'q') {
      long us = strtol(v, NULL, 10);
      if(us < 1250 || us > 1000000) { out(ctx, "ERROR: bt qos <latency us, 1250-1000000>\r\n"); return; }
      knob_reg.callback = bt_main_qos;
      knob_reg.context = (void *)(uintptr_t)us;
    } else {
      int on = !strncmp(v, "on", 2);
      if(!on && strncmp(v, "off", 3)) { out(ctx, "ERROR: on or off\r\n"); return; }
      knob_reg.callback = args[0] == 'a' ? bt_main_adv : bt_main_discoverable;
      knob_reg.context = (void *)(intptr_t)on;
    }
    btstack_run_loop_execute_on_main_thread(&knob_reg);
    out(ctx, "OK\r\n");
  } else if(!strncmp(args, "poll ", 5)) {
    long ms = strtol(args + 5, NULL, 10);
    if(ms < 0 || ms > 1000) { out(ctx, "ERROR: bt poll <ms, 0 = off>\r\n"); return; }
    bt_poll_ms = (uint32_t)ms;
    if(!bt_poll_task_handle)
      xTaskCreate(bt_poll_task, "btpoll", 256, NULL, tskIDLE_PRIORITY + 3, &bt_poll_task_handle);
    else
      xTaskNotifyGive(bt_poll_task_handle);
    out(ctx, "OK\r\n");
  } else if(!strncmp(args, "iovar ", 6) || !strncmp(args, "btcp ", 5)) {
    /* the radio chip's settings (Broadcom "iovars") as 32-bit numbers:
       bt iovar <name> [<value>]     e.g. btc_mode (WiFi/Bluetooth sharing: 0 off, 1 full time-sharing, ...)
       bt btcp <index> [<value>]     one of btc_params (the sharing's timings), by number */
    bool btcp = args[0] == 'b';
    const char *v = args + (btcp ? 5 : 6);
    while(*v == ' ') v++;
    char name[32];
    int n = 0;
    while(*v && *v != ' ' && n < (int)sizeof(name) - 1) name[n++] = *v++;
    name[n] = 0;
    while(*v == ' ') v++;
    bool set = *v != 0;
    uint32_t val = set ? (uint32_t)strtoul(v, NULL, 0) : 0;
    uint8_t buf[64];
    memset(buf, 0, sizeof(buf));
    const char *iov = btcp ? "btc_params" : name;
    size_t nl0 = strlen(iov) + 1, len;
    memcpy(buf, iov, nl0);
    if(btcp) {                       // btc_params: index, then (set) the value
      uint32_t idx = (uint32_t)strtoul(name, NULL, 0);
      memcpy(buf + nl0, &idx, 4);
      if(set) memcpy(buf + nl0 + 4, &val, 4);
      len = nl0 + (set ? 8 : 4);
    } else {
      if(set) memcpy(buf + nl0, &val, 4);
      len = nl0 + 4;
    }
    int r;
    if(set) r = cyw43_ioctl(&cyw43_state, CYW43_IOCTL_SET_VAR, len, buf, CYW43_ITF_STA);
    else {
      r = cyw43_ioctl(&cyw43_state, CYW43_IOCTL_GET_VAR, len < 8 ? 8 : len, buf, CYW43_ITF_STA);
      memcpy(&val, buf, 4);          // the answer comes back at the start of the buffer
    }
    snprintf(line, sizeof(line), "%s %s%s%s = %lu (0x%lx), result %d\r\n", set ? "set" : "get", iov,
             btcp ? " " : "", btcp ? name : "", (unsigned long)val, (unsigned long)val, r);
    out(ctx, line);
  } else if(!strncmp(args, "wifipm ", 7)) {
    const char *v = args + 7;
    while(*v == ' ') v++;
    uint32_t pm = !strncmp(v, "none", 4) ? CYW43_NONE_PM : !strncmp(v, "perf", 4) ? CYW43_PERFORMANCE_PM :
                  !strncmp(v, "aggr", 4) ? CYW43_AGGRESSIVE_PM : (uint32_t)strtoul(v, NULL, 16);
    cyw43_arch_lwip_begin();
    int r = cyw43_wifi_pm(&cyw43_state, pm);
    cyw43_arch_lwip_end();
    snprintf(line, sizeof(line), "OK wifi pm 0x%06lx, result %d\r\n", (unsigned long)pm, r);
    out(ctx, line);
  } else if(!strncmp(args, "info", 4)) {
    /* what the Pico knows about each Bluetooth controller: what it identified, its model (Device ID record),
       its descriptor, and which input reports arrive (for a controller that connects but gives no input) */
    int n = 0;
    for(int i = 0; i < MAX_BT_HID_DEVICES; i++) {
      struct bt_hid_device_S *d = &bt_hid_device[i];
      if(d->dev_state == DEV_UNUSED) continue;
      n++;
      snprintf(line, sizeof(line), "b%d %s %s, %s; device id %s%04x:%04x version %04x\r\n", i, bd_addr_to_str(d->bd_addr),
               bt_type_name(d), d->up ? "connected" : "connecting", d->pnp_done ? "" : "(not read yet) ",
               d->pnp_vid, d->pnp_pid, d->pnp_ver);
      out(ctx, line);
      snprintf(line, sizeof(line), "b%d descriptor %u bytes, report 0x11 %s; reports 0x01 %lu, 0x11 %lu, other %lu\r\n", i,
               d->desc_len, d->desc_has_11 ? "declared" : "not declared", (unsigned long)d->rep_n01,
               (unsigned long)d->rep_n11, (unsigned long)d->rep_nother);
      out(ctx, line);
      if(d->last_len) {
        int k = snprintf(line, sizeof(line), "b%d last report 0x%02x, %u bytes:", i, d->last_id, d->last_len);
        for(int j = 0; j < (int)sizeof(d->last) && j < d->last_len && k < (int)sizeof(line) - 4; j++)
          k += snprintf(line + k, sizeof(line) - k, " %02x", d->last[j]);
        snprintf(line + k, sizeof(line) - k, "\r\n");
        out(ctx, line);
      }
    }
    if(!n) out(ctx, "no Bluetooth controllers\r\n");
  } else if(!strncmp(args, "stats", 5)) {
    /* gaps between each Bluetooth controller's input reports since the last "bt stats", then cleared */
    uint32_t now = time_us_32();
    snprintf(line, sizeof(line), "over %lu ms; mode changes %lu, last mode %u interval %u slots\r\n",
             (unsigned long)((now - bt_since_us) / 1000), (unsigned long)bt_mode_changes, bt_last_mode, bt_last_interval);
    out(ctx, line);
    if(bt_qos_status != 0xff) {
      snprintf(line, sizeof(line), "qos: status 0x%02x latency %lu us\r\n", bt_qos_status, (unsigned long)bt_qos_latency);
      out(ctx, line);
    }
    for(int i = 0; i < MAX_BT_HID_DEVICES; i++) {
      struct bt_hid_device_S *d = &bt_hid_device[i];
      if(d->dev_state == DEV_UNUSED) continue;
      snprintf(line, sizeof(line), "b%d reports %lu max %lu ms; <5 %lu <10 %lu <20 %lu <50 %lu <100 %lu <500 %lu >=500 %lu\r\n",
               i, (unsigned long)d->st_n, (unsigned long)(d->st_max_us / 1000),
               (unsigned long)d->st_hist[0], (unsigned long)d->st_hist[1], (unsigned long)d->st_hist[2],
               (unsigned long)d->st_hist[3], (unsigned long)d->st_hist[4], (unsigned long)d->st_hist[5],
               (unsigned long)d->st_hist[6]);
      out(ctx, line);
      d->st_n = 0; d->st_max_us = 0;
      memset(d->st_hist, 0, sizeof(d->st_hist));
    }
    bt_mode_changes = 0;
    bt_since_us = now;
  } else
    out(ctx, "usage: bt [list|info|scan|disconnect <id>|stats|adv on|off|discoverable on|off|qos <us>|poll <ms>|iovar <name> [v]|btcp <i> [v]|wifipm none|perf|aggr|<hex>]\r\n");
}
