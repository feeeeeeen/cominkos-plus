/**
 * @file psram_gate.cc
 * @brief Keeps heavy PSRAM traffic out of panel work (psram_gate.h).
 */

#include "psram_gate.h"

#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>
#include <freertos/semphr.h>

#include <esp_log.h>
#include <esp_timer.h>

namespace {

constexpr EventBits_t kNoHold = 1 << 0;  // set while no hold is in
constexpr EventBits_t kNoHeavy = 1 << 1; // set while no heavy step runs

struct Gate {
    SemaphoreHandle_t lock = nullptr; // guards the counts and the bits
    EventGroupHandle_t bits = nullptr;
    int heavy = 0;
    int holds = 0;
};

Gate* Get() {
    static Gate gate = [] {
        Gate g;
        g.lock = xSemaphoreCreateMutex();
        g.bits = xEventGroupCreate();
        if (g.bits != nullptr) xEventGroupSetBits(g.bits, kNoHold | kNoHeavy);
        return g;
    }();
    return gate.lock != nullptr && gate.bits != nullptr ? &gate : nullptr;
}

} // namespace

volatile unsigned s_heavy_wait_us = 0;

extern "C" unsigned PsramGate_HeavyWaitUs(void) {
    return s_heavy_wait_us;
}

extern "C" void PsramGate_HeavyBegin(void) {
    Gate* g = Get();
    if (g == nullptr) return;
    const int64_t t0 = esp_timer_get_time();
    for (;;) {
        xEventGroupWaitBits(g->bits, kNoHold, pdFALSE, pdTRUE, portMAX_DELAY);
        xSemaphoreTake(g->lock, portMAX_DELAY);
        if (g->holds == 0) {
            ++g->heavy;
            xEventGroupClearBits(g->bits, kNoHeavy);
            xSemaphoreGive(g->lock);
            s_heavy_wait_us = s_heavy_wait_us + static_cast<unsigned>(esp_timer_get_time() - t0);
            return;
        }
        xSemaphoreGive(g->lock);
    }
}

extern "C" void PsramGate_HeavyEnd(void) {
    Gate* g = Get();
    if (g == nullptr) return;
    xSemaphoreTake(g->lock, portMAX_DELAY);
    if (g->heavy > 0 && --g->heavy == 0) xEventGroupSetBits(g->bits, kNoHeavy);
    xSemaphoreGive(g->lock);
}

extern "C" void PsramGate_HoldBegin(void) {
    Gate* g = Get();
    if (g == nullptr) return;
    xSemaphoreTake(g->lock, portMAX_DELAY);
    ++g->holds;
    xEventGroupClearBits(g->bits, kNoHold);
    const int heavy = g->heavy;
    xSemaphoreGive(g->lock);
    if (heavy == 0) return;
    // The heavy steps already running finish their part.
    const int64_t t0 = esp_timer_get_time();
    xEventGroupWaitBits(g->bits, kNoHeavy, pdFALSE, pdTRUE, portMAX_DELAY);
    const int waited_ms = static_cast<int>((esp_timer_get_time() - t0) / 1000);
    if (waited_ms >= 20) ESP_LOGI("psram_gate", "hold waited %d ms for %d heavy step(s)", waited_ms, heavy);
}

extern "C" void PsramGate_HoldEnd(void) {
    Gate* g = Get();
    if (g == nullptr) return;
    xSemaphoreTake(g->lock, portMAX_DELAY);
    if (g->holds > 0 && --g->holds == 0) xEventGroupSetBits(g->bits, kNoHold);
    xSemaphoreGive(g->lock);
}
