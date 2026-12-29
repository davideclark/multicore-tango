// How a background read of the Pico stands (picowifi.h and the others; the 10" screen has its own of those).
#pragma once
enum FetchState { FETCH_IDLE, FETCH_BUSY, FETCH_DONE, FETCH_FAILED };
