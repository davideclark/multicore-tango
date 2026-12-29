// The on-screen Amiga keyboard's link to the Pico: key events go into a queue and one task sends them in order as the
// Pico's "key <usage> down|up" (USB HID usage codes; the core maps them to Amiga keys), so a touch never waits on the
// link. The link stays open while the keyboard page is up (one round trip per event); akeysClose() hangs up.
#pragma once
#include <stdint.h>

#include <string>

void akeysStart();                          // once; the task and queue live for good
bool akeysSend(uint8_t usage, bool down);   // false if the queue is full (the event is dropped)
void akeysReleaseAll();                     // "key release": the Pico lifts every key it still holds
void akeysClose();                          // after what is queued: hang up the link
// The last failure since the previous call ("" = none): shown as a toast.
std::string akeysTakeError();
