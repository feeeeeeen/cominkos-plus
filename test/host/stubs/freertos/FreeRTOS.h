// Host stand-in for the FreeRTOS API PageImage uses. Helper tasks cannot be
// created here, so PageImage falls back to doing all work on one thread.
#pragma once
#include <cstdint>
typedef int BaseType_t;
typedef unsigned int UBaseType_t;
typedef uint32_t TickType_t;
typedef void* TaskHandle_t;
typedef void* SemaphoreHandle_t;
#define pdPASS 1
#define pdFAIL 0
#define pdTRUE 1
#define pdFALSE 0
#define portMAX_DELAY 0xFFFFFFFFu
#define tskNO_AFFINITY 0x7FFFFFFF
#define tskIDLE_PRIORITY 0
#define pdMS_TO_TICKS(ms) (static_cast<TickType_t>(ms))
