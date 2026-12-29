// Touch sampling shared by every board: a background task polls the board's touch
// source every few ms and queues the readings, so a quick swipe is seen whole however
// long a frame takes. The board supplies boardTouchPoll() (see board.h).
#pragma once
#include <Arduino.h>

struct TouchSample { uint32_t ms; int16_t x, y; bool down; };

void touchInit();                       // creates the bus lock; call before any SD access
void touchStartTask();
bool touchNext(TouchSample &s);         // pop the oldest queued reading
void touchPause(bool paused);           // while calibrating

// On boards where touch and SD share one SPI bus this keeps them apart; hold it around
// SD access. (Harmless where they don't share.)
void touchBusLock();
void touchBusUnlock();
struct TouchBusGuard { TouchBusGuard() { touchBusLock(); } ~TouchBusGuard() { touchBusUnlock(); } };
