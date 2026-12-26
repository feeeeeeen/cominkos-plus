// ESP-IDF stand-ins for the Arduino and ComInkOS helpers PageImage.cpp used
// (millis, micros, delay, LOG_*). Keeps the ComInkOS source close to its
// original so later fixes can be carried over.
#pragma once

#include <cstdint>

#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace page_image::port {

inline uint32_t millis() { return static_cast<uint32_t>(esp_timer_get_time() / 1000); }
inline uint32_t micros() { return static_cast<uint32_t>(esp_timer_get_time()); }
inline void delay(uint32_t ms) { vTaskDelay(ms == 0 ? 0 : (pdMS_TO_TICKS(ms) == 0 ? 1 : pdMS_TO_TICKS(ms))); }

}  // namespace page_image::port

using page_image::port::delay;
using page_image::port::micros;
using page_image::port::millis;

// ComInkOS Logging.h: LOG_ERR / LOG_INF / LOG_DBG(tag, fmt, ...).
#define LOG_ERR(tag, fmt, ...) ESP_LOGE(tag, fmt, ##__VA_ARGS__)
#define LOG_INF(tag, fmt, ...) ESP_LOGI(tag, fmt, ##__VA_ARGS__)
#define LOG_DBG(tag, fmt, ...) ESP_LOGD(tag, fmt, ##__VA_ARGS__)
