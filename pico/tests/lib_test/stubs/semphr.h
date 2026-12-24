#pragma once
#include <stdio.h>
#include <stdint.h>
typedef int *SemaphoreHandle_t;
static int fake_mutex;
static inline SemaphoreHandle_t xSemaphoreCreateMutex(void) { return &fake_mutex; }
static inline int xSemaphoreTake(SemaphoreHandle_t s, uint32_t t) { (void)t; if(*s) { puts("DEADLOCK"); return 0; } *s = 1; return 1; }
static inline int xSemaphoreGive(SemaphoreHandle_t s) { *s = 0; return 1; }
