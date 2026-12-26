/**
 * @file dma_copy.cc
 * @brief Large PSRAM copies on the AXI GDMA (see dma_copy.h).
 */

#include "dma_copy.h"

#include <cstring>
#include <mutex>

#include <esp_async_memcpy.h>
#include <esp_cache.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_memory_utils.h>
#include <esp_private/esp_cache_private.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

namespace {

constexpr const char* TAG = "dma_copy";
// Smaller copies are not worth the set-up (a few hundred microseconds).
constexpr size_t kMinBytes = 64 * 1024;

std::mutex s_init_mutex;
async_memcpy_handle_t s_mcp = nullptr;
SemaphoreHandle_t s_done = nullptr;   // given by the ISR when a copy ends
SemaphoreHandle_t s_owner = nullptr;  // held from Start() to Wait()
bool s_failed = false;                // the GDMA could not be set up: CPU only
volatile bool s_pending = false;
size_t s_alignment = 64;

bool Init() {
    std::lock_guard<std::mutex> lock(s_init_mutex);
    if (s_mcp != nullptr) return true;
    if (s_failed) return false;
    size_t align = 0;
    if (esp_cache_get_alignment(MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA, &align) == ESP_OK && align > s_alignment) {
        s_alignment = align;
    }
    async_memcpy_config_t config = ASYNC_MEMCPY_DEFAULT_CONFIG();
    config.backlog = 1;
    config.dma_burst_size = 64;
    s_done = xSemaphoreCreateBinary();
    s_owner = xSemaphoreCreateMutex();
    if (s_done == nullptr || s_owner == nullptr || esp_async_memcpy_install_gdma_axi(&config, &s_mcp) != ESP_OK) {
        ESP_LOGW(TAG, "GDMA copy not available: CPU copies");
        s_mcp = nullptr;
        s_failed = true;
        return false;
    }
    return true;
}

bool IRAM_ATTR OnDone(async_memcpy_handle_t, async_memcpy_event_t*, void*) {
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(s_done, &woken);
    return woken == pdTRUE;
}

bool Fits(const void* dst, const void* src, size_t n) {
    const size_t mask = s_alignment - 1;
    return n >= kMinBytes && esp_ptr_external_ram(dst) && esp_ptr_external_ram(src) &&
           (reinterpret_cast<uintptr_t>(dst) & mask) == 0 && (reinterpret_cast<uintptr_t>(src) & mask) == 0 &&
           (n & mask) == 0;
}

} // namespace

volatile bool g_dma_copy_disable = false;

extern "C" size_t DmaCopyAlignment(void) {
    Init();
    return s_alignment;
}

extern "C" bool DmaCopyStart(void* dst, const void* src, size_t n) {
    if (g_dma_copy_disable || !Init() || !Fits(dst, src, n)) {
        std::memcpy(dst, src, n);
        return false;
    }
    xSemaphoreTake(s_owner, portMAX_DELAY);
    // Write back and drop any cached lines of the destination first: a dirty
    // line evicted during the copy would overwrite what the GDMA wrote.
    esp_cache_msync(dst, n, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_INVALIDATE);
    xSemaphoreTake(s_done, 0); // clear a stale give
    if (esp_async_memcpy(s_mcp, dst, const_cast<void*>(src), n, OnDone, nullptr) != ESP_OK) {
        xSemaphoreGive(s_owner);
        std::memcpy(dst, src, n);
        return false;
    }
    s_pending = true;
    return true;
}

extern "C" void DmaCopyWait(void) {
    if (!s_pending) return;
    if (xSemaphoreTake(s_done, pdMS_TO_TICKS(1000)) != pdTRUE) {
        ESP_LOGE(TAG, "GDMA copy did not finish in 1 s");
    }
    s_pending = false;
    xSemaphoreGive(s_owner);
}

extern "C" void DmaCopy(void* dst, const void* src, size_t n) {
    if (DmaCopyStart(dst, src, n)) DmaCopyWait();
}
