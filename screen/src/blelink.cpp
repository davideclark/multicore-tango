#include "blelink.h"

#include <NimBLEDevice.h>
#include <algorithm>

BleLink bleLink;

namespace {
const char *SERVICE = "6e400001-b5a3-f393-e0a9-e50e24dcca9e";
const char *RX_CHR = "6e400002-b5a3-f393-e0a9-e50e24dcca9e";      // screen -> Pico
const char *TX_CHR = "6e400003-b5a3-f393-e0a9-e50e24dcca9e";      // Pico -> screen

constexpr uint32_t SCAN_SECONDS = 4;
constexpr uint32_t CONNECT_TIMEOUT_S = 6;

bool inited = false;
NimBLEClient *client = nullptr;
NimBLERemoteCharacteristic *rxChr = nullptr;
NimBLEAddress picoAddr;
bool haveAddr = false;

SemaphoreHandle_t mu = nullptr;         // the notification callback runs on the BLE host task
String inbox;

void onNotify(NimBLERemoteCharacteristic *, uint8_t *data, size_t len, bool) {
    if (!mu) return;
    xSemaphoreTake(mu, portMAX_DELAY);
    for (size_t i = 0; i < len; i++) inbox += (char)data[i];
    xSemaphoreGive(mu);
}

class Callbacks : public NimBLEClientCallbacks {
    void onDisconnect(NimBLEClient *) override { Serial.println("ble: disconnected"); }
};
Callbacks callbacks;

}  // namespace

void BleLink::begin() {
    if (inited) return;
    mu = xSemaphoreCreateMutex();
    NimBLEDevice::init("");
    NimBLEDevice::setMTU(247);          // asked for at connect; the Pico sends at most 180 bytes at a time
    inited = true;
}

bool BleLink::connected() { return client && client->isConnected(); }

void BleLink::disconnect() {
    if (client && client->isConnected()) client->disconnect();
    rxChr = nullptr;
}

bool BleLink::connect(const String &want, String &err) {
    if (!inited) { err = "Bluetooth was not started"; return false; }
    scanMs_ = connectMs_ = discoverMs_ = 0;
    if (connected()) return true;
    rxChr = nullptr;

    if (!haveAddr && want.length()) {
        picoAddr = NimBLEAddress(std::string(want.c_str()));
        haveAddr = true;
    }
    if (!haveAddr) {
        uint32_t t = millis();
        NimBLEScan *scan = NimBLEDevice::getScan();
        scan->setActiveScan(true);
        scan->setInterval(45);
        scan->setWindow(30);
        // one second at a time, so a Pico that is in range is found at once instead of after the full scan time
        for (uint32_t sec = 0; sec < SCAN_SECONDS && !haveAddr; sec++) {
            NimBLEScanResults found = scan->start(1, false);             // blocking
            for (int i = 0; i < found.getCount() && !haveAddr; i++) {
                NimBLEAdvertisedDevice d = found.getDevice(i);
                if (d.isAdvertisingService(NimBLEUUID(SERVICE))) {
                    picoAddr = d.getAddress();
                    haveAddr = true;
                }
            }
            scan->clearResults();
        }
        scanMs_ = millis() - t;
        if (!haveAddr) { err = "Pico not found over Bluetooth (is it on, and is a BLE session already open?)"; return false; }
    }
    addr_ = String(picoAddr.toString().c_str());

    if (!client) {
        client = NimBLEDevice::createClient();
        client->setClientCallbacks(&callbacks, false);
        client->setConnectTimeout(CONNECT_TIMEOUT_S);
        client->setConnectionParams(6, 12, 0, 200);       // 7.5 to 15 ms intervals: service discovery is a chain of round trips
    }
    uint32_t t = millis();
    if (!client->connect(picoAddr)) {
        haveAddr = false;           // the address may have changed (or the Pico is gone): scan again next time
        err = String("cannot connect to the Pico over Bluetooth (NimBLE error ") + client->getLastError() + ")";
        return false;
    }
    connectMs_ = millis() - t;
    t = millis();
    NimBLERemoteService *svc = client->getService(SERVICE);
    NimBLERemoteCharacteristic *tx = svc ? svc->getCharacteristic(TX_CHR) : nullptr;
    rxChr = svc ? svc->getCharacteristic(RX_CHR) : nullptr;
    if (!tx || !rxChr || !tx->subscribe(true, onNotify)) {
        client->disconnect();
        rxChr = nullptr;
        err = "the Bluetooth device is not the Pico's serial service";
        return false;
    }
    discoverMs_ = millis() - t;
    return true;
}

std::vector<PicoAd> BleLink::scanPicos(uint32_t seconds) {
    std::vector<PicoAd> out;
    if (!inited) return out;
    disconnect();
    NimBLEScan *scan = NimBLEDevice::getScan();
    scan->setActiveScan(true);              // the name is in the scan response
    scan->setInterval(45);
    scan->setWindow(30);
    NimBLEScanResults found = scan->start(seconds, false);      // blocking
    for (int i = 0; i < found.getCount(); i++) {
        NimBLEAdvertisedDevice d = found.getDevice(i);
        if (!d.isAdvertisingService(NimBLEUUID(SERVICE))) continue;
        PicoAd a;
        a.address = d.getAddress().toString().c_str();
        a.name = d.haveName() ? d.getName().c_str() : "";
        if (!a.name.length()) a.name = "Amiga Tango Pico";
        std::string m = d.haveManufacturerData() ? d.getManufacturerData() : std::string();
        a.named = m.size() >= 4 && (uint8_t)m[0] == 0xff && (uint8_t)m[1] == 0xff && m[2] == 'T' && (m[3] & 1);
        a.rssi = d.getRSSI();
        out.push_back(a);
    }
    scan->clearResults();
    std::sort(out.begin(), out.end(), [](const PicoAd &x, const PicoAd &y) { return x.rssi > y.rssi; });
    return out;
}

void BleLink::setTarget(const String &address) {
    if (connected() && addr_ != address) disconnect();
    picoAddr = NimBLEAddress(std::string(address.c_str()));
    haveAddr = true;
    addr_ = address;
}

bool BleLink::write(const String &s) {
    if (!connected() || !rxChr) return false;
    size_t chunk = client->getMTU() > 23 ? client->getMTU() - 3 : 20;
    for (size_t i = 0; i < s.length(); i += chunk) {
        size_t n = min(chunk, (size_t)s.length() - i);
        if (!rxChr->writeValue((const uint8_t *)s.c_str() + i, n, false)) return false;
    }
    return true;
}

void BleLink::take(String &into) {
    if (!mu) return;
    xSemaphoreTake(mu, portMAX_DELAY);
    into += inbox;
    inbox = "";
    xSemaphoreGive(mu);
}
