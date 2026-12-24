/* host stubs for tools/lib_test: just enough FreeRTOS for lib.c and favs.c */
#pragma once
#include <stdint.h>
#include <stdlib.h>
#define portMAX_DELAY 0xffffffffu
#define pvPortMalloc malloc
#define vPortFree free
static inline void vTaskSuspendAll(void) {}
static inline long xTaskResumeAll(void) { return 0; }
