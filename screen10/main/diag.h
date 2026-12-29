#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// Starts a low-priority task that logs DSI underruns, DSI host errors and the panel's power mode (see diag.c).
void diag_start(void);

#ifdef __cplusplus
}
#endif
