/**
 * @file simd.c
 * @brief C versions of the SIMD kernels, the dispatch to the PIE ones, and
 *        the task the PIE ones run on.
 */

#include "simd.h"

#include <string.h>

#ifdef ESP_PLATFORM
#include <sdkconfig.h>
#include <soc/soc_caps.h>
#endif

volatile int g_simd_disable = 0;
volatile uint32_t g_simd_run_us = 0;
volatile uint32_t g_simd_run_calls = 0;

#if defined(ESP_PLATFORM) && defined(SOC_CPU_HAS_PIE) && SOC_CPU_HAS_PIE && !defined(CONFIG_FREERTOS_UNICORE)
#define SIMD_HAVE_PIE 1
#include <stdatomic.h>

#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

// simd_pie.S
uint32_t simd_interlace_4bpp_pie(const uint8_t* to, const uint8_t* from, uint8_t* interlaced, uint8_t* col_dirtyness,
                                 int blocks);
void simd_area_rows_pie(const uint8_t* const* rows, const uint16_t* weights, int taps, uint8_t* dst, int blocks);
void simd_lanczos_rows_pie(const uint8_t* const* rows, const int16_t* weights, int taps, uint8_t* dst, int blocks);
void simd_lanczos_rows_aligned_pie(const uint8_t* const* rows, const int16_t* weights, int taps, uint8_t* dst,
                                   int blocks);

// The ESP32-S31 has the PIE on core 1 only: FreeRTOS re-pins a task that
// uses it on core 0 to core 1, for good (vPortTaskUsedPIEOnCPU0()). The main
// task (priority 1) then sat under the page cache worker (priority 3) on
// core 1 and could not step the panel's waveform phases in time (stretched
// phases: garbage on the panel, no error). So the PIE kernels
// run on this task only, and every other task gets the C versions.
enum {
    kSimdCore = 1,
    // Above the page cache worker, so a caller is not kept waiting behind it;
    // below the touch and key tasks. Jobs are short (a screen's difference:
    // about 20 ms).
    kSimdPriority = 4,
    kSimdStackBytes = 6144,
};

enum { kNotStarted = 0, kStarting = 1, kReady = 2, kFailed = 3 };

static atomic_int s_state = kNotStarted;
static TaskHandle_t s_task;
static SemaphoreHandle_t s_lock; // one job at a time
static SemaphoreHandle_t s_done;
static simd_job_fn s_fn;
static void* s_arg;

static void simd_task(void* unused) {
    (void)unused;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        s_fn(s_arg);
        xSemaphoreGive(s_done);
    }
}

// True once the task runs. A caller that arrives while another one is
// starting it gets false (and runs its job itself, in C).
static bool simd_task_ready(void) {
    int state = atomic_load(&s_state);
    if (state == kReady) return true;
    if (state != kNotStarted) return false;
    if (!atomic_compare_exchange_strong(&s_state, &state, kStarting)) return false;
    s_lock = xSemaphoreCreateMutex();
    s_done = xSemaphoreCreateBinary();
    TaskHandle_t task = NULL;
    if (s_lock == NULL || s_done == NULL ||
        xTaskCreatePinnedToCore(simd_task, "simd", kSimdStackBytes, NULL, kSimdPriority, &task, kSimdCore) != pdPASS) {
        ESP_LOGE("simd", "cannot start the SIMD task; using the C versions");
        atomic_store(&s_state, kFailed);
        return false;
    }
    s_task = task;
    atomic_store(&s_state, kReady);
    return true;
}

static inline bool on_simd_task(void) {
    return atomic_load(&s_state) == kReady && xTaskGetCurrentTaskHandle() == s_task;
}

void simd_run(simd_job_fn fn, void* arg) {
    if (g_simd_disable || !simd_task_ready() || on_simd_task() || xPortInIsrContext()) {
        fn(arg);
        return;
    }
    const int64_t t0 = esp_timer_get_time();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_fn = fn;
    s_arg = arg;
    xTaskNotifyGive(s_task);
    xSemaphoreTake(s_done, portMAX_DELAY);
    g_simd_run_us = g_simd_run_us + (uint32_t)(esp_timer_get_time() - t0);
    g_simd_run_calls = g_simd_run_calls + 1;
    xSemaphoreGive(s_lock);
}

bool simd_active(void) {
    return on_simd_task();
}

bool simd_start(void) {
    return simd_task_ready();
}

#else
#define SIMD_HAVE_PIE 0

void simd_run(simd_job_fn fn, void* arg) {
    fn(arg);
}

bool simd_active(void) {
    return false;
}

bool simd_start(void) {
    return false;
}
#endif

static inline int aligned16(const void* p) {
    return ((uintptr_t)p & 15) == 0;
}

uint32_t simd_interlace_4bpp_c(const uint8_t* to, const uint8_t* from, uint8_t* interlaced, uint8_t* col_dirtyness,
                               int bytes) {
    uint32_t dirty = 0;
    for (int p = 0; p < bytes; p++) {
        const uint8_t t = to[p];
        const uint8_t f = from[p];
        const uint8_t d = (uint8_t)(t ^ f);
        col_dirtyness[p] |= d;
        dirty |= d;
        interlaced[2 * p] = (uint8_t)((t << 4) | (f & 0x0F));
        interlaced[2 * p + 1] = (uint8_t)((t & 0xF0) | (f >> 4));
    }
    return dirty;
}

uint32_t simd_interlace_4bpp(const uint8_t* to, const uint8_t* from, uint8_t* interlaced, uint8_t* col_dirtyness,
                             int bytes) {
#if SIMD_HAVE_PIE
    // PIE on the SIMD task only (see above); any other caller gets C.
    if (bytes > 0 && (bytes & 15) == 0 && aligned16(to) && aligned16(from) && aligned16(interlaced) &&
        aligned16(col_dirtyness) && on_simd_task()) {
        return simd_interlace_4bpp_pie(to, from, interlaced, col_dirtyness, bytes / 16);
    }
#endif
    return simd_interlace_4bpp_c(to, from, interlaced, col_dirtyness, bytes);
}

void simd_area_rows_c(const uint8_t* const* rows, const uint16_t* weights, int taps, uint8_t* dst, int width) {
    for (int x = 0; x < width; x++) {
        uint16_t acc = 128;
        for (int k = 0; k < taps; k++) acc = (uint16_t)(acc + rows[k][x] * weights[k]);
        dst[x] = (uint8_t)(acc >> 8);
    }
}

void simd_area_rows(const uint8_t* const* rows, const uint16_t* weights, int taps, uint8_t* dst, int width,
                    uint8_t* line) {
#if SIMD_HAVE_PIE
    if (width > 0 && taps > 0 && on_simd_task()) {
        const int blocks = (width + 15) / 16;
        if (aligned16(dst) && (width & 15) == 0) {
            simd_area_rows_pie(rows, weights, taps, dst, blocks);
            return;
        }
        if (line != NULL && aligned16(line)) {
            simd_area_rows_pie(rows, weights, taps, line, blocks);
            memcpy(dst, line, (size_t)width);
            return;
        }
    }
#else
    (void)line;
#endif
    simd_area_rows_c(rows, weights, taps, dst, width);
}

void simd_lanczos_rows_c(const uint8_t* const* rows, const int16_t* weights, int taps, uint8_t* dst, int width) {
    for (int x = 0; x < width; x++) {
        int32_t acc = 8192;
        for (int k = 0; k < taps; k++) acc += rows[k][x] * weights[k];
        acc >>= 14;
        dst[x] = (uint8_t)(acc < 0 ? 0 : acc > 255 ? 255 : acc);
    }
}

void simd_lanczos_rows(const uint8_t* const* rows, const int16_t* weights, int taps, uint8_t* dst, int width,
                       uint8_t* line) {
#if SIMD_HAVE_PIE
    if (width > 0 && taps > 0 && on_simd_task()) {
        const int blocks = (width + 15) / 16;
        int rows_aligned = 1;
        for (int k = 0; k < taps; k++) rows_aligned &= aligned16(rows[k]);
        void (*kernel)(const uint8_t* const*, const int16_t*, int, uint8_t*, int) =
            rows_aligned ? simd_lanczos_rows_aligned_pie : simd_lanczos_rows_pie;
        if (aligned16(dst) && (width & 15) == 0) {
            kernel(rows, weights, taps, dst, blocks);
            return;
        }
        if (line != NULL && aligned16(line)) {
            kernel(rows, weights, taps, line, blocks);
            memcpy(dst, line, (size_t)width);
            return;
        }
    }
#else
    (void)line;
#endif
    simd_lanczos_rows_c(rows, weights, taps, dst, width);
}
