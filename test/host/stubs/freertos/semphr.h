#pragma once
#include "FreeRTOS.h"
// Non-null handles so the helpers' setup reaches the (failing) task creation.
inline SemaphoreHandle_t xSemaphoreCreateMutex() { static int m; return &m; }
inline SemaphoreHandle_t xSemaphoreCreateBinary() { static int b; return &b; }
inline void vSemaphoreDelete(SemaphoreHandle_t) {}
inline BaseType_t xSemaphoreTake(SemaphoreHandle_t, TickType_t) { return pdTRUE; }
inline BaseType_t xSemaphoreGive(SemaphoreHandle_t) { return pdTRUE; }
