// For the shared pico.h: "connected" here means a command can be tried (Bluetooth or WiFi, picocmd.cpp). Its telnet
// client is not used on this screen: pico.c has its own.
#pragma once
#include <Arduino.h>
bool picoAvailable();
enum { WL_IDLE_STATUS = 0, WL_CONNECTED = 3 };
struct WiFiShim { int status() const { return picoAvailable() ? WL_CONNECTED : WL_IDLE_STATUS; } };
inline WiFiShim WiFi;
struct WiFiClient { void stop() {} };
