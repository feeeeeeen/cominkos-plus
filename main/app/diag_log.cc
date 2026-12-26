/**
 * @file diag_log.cc
 * @brief The log hook and its ring (see diag_log.h).
 *
 * The ring (kRingLines * kLineBytes = 20 KB) is in PSRAM: the internal RAM
 * free while reading is about 90 KB (docs/overview-ja.md), and the
 * ring's traffic is a line of under 160 bytes per log line (a page turn
 * logs some tens of lines: a few KB, against the panel update's 68 MB/s of
 * PSRAM reads). A record is read out a line at a time by the main task, so
 * no long copy ever runs under the lock.
 */

#include "diag_log.h"

#include "diag_ring.h"

#include <atomic>
#include <cstdarg>
#include <cstdio>

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>

namespace diag_log {

namespace {

portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
diag::LogRing s_ring;     // under s_mux
diag::Trigger s_trigger;  // under s_mux
std::atomic<bool> s_running{false};
vprintf_like_t s_previous = nullptr;

uint32_t NowMs() {
    return static_cast<uint32_t>(esp_timer_get_time() / 1000);
}

int Hook(const char* format, va_list args) {
    if (s_running.load(std::memory_order_relaxed)) {
        char line[diag::kLineBytes];
        va_list copy;
        va_copy(copy, args);
        int n = vsnprintf(line, sizeof(line), format, copy);
        va_end(copy);
        if (n > 0) {
            if (n > static_cast<int>(sizeof(line)) - 1) n = static_cast<int>(sizeof(line)) - 1;
            const diag::LineInfo info = diag::Classify(line, n);
            const uint32_t now = NowMs();
            portENTER_CRITICAL_SAFE(&s_mux);
            const uint32_t seq = s_ring.Push(line, n);
            s_trigger.OnLine(seq, info, now);
            portEXIT_CRITICAL_SAFE(&s_mux);
        }
    }
    vprintf_like_t previous = s_previous;
    return previous != nullptr ? previous(format, args) : vprintf(format, args);
}

} // namespace

bool Start() {
    if (s_running.load()) return true;
    if (!s_ring.Ready()) {
        auto* text = static_cast<char*>(
            heap_caps_malloc(static_cast<size_t>(diag::kRingLines) * diag::kLineBytes, MALLOC_CAP_SPIRAM));
        auto* seqs = static_cast<uint32_t*>(
            heap_caps_malloc(static_cast<size_t>(diag::kRingLines) * sizeof(uint32_t), MALLOC_CAP_SPIRAM));
        if (text == nullptr || seqs == nullptr) {
            heap_caps_free(text);
            heap_caps_free(seqs);
            return false;
        }
        portENTER_CRITICAL(&s_mux);
        s_ring.Init(text, seqs, diag::kRingLines);
        portEXIT_CRITICAL(&s_mux);
    }
    portENTER_CRITICAL(&s_mux);
    s_trigger.Reset();
    portEXIT_CRITICAL(&s_mux);
    vprintf_like_t previous = esp_log_set_vprintf(Hook);
    // Started again: the hook is already the one in place.
    if (previous != Hook) s_previous = previous;
    s_running.store(true);
    return true;
}

void Stop() {
    if (!s_running.load()) return;
    s_running.store(false);
    if (s_previous != nullptr) esp_log_set_vprintf(s_previous);
    portENTER_CRITICAL(&s_mux);
    s_trigger.Reset();
    portEXIT_CRITICAL(&s_mux);
}

bool Running() {
    return s_running.load();
}

bool TakeRecord(bool force, const std::string& header_time, int64_t uptime_ms, const std::string& fw,
                std::string* out) {
    if (!s_running.load()) return false;
    diag::Record rec;
    portENTER_CRITICAL(&s_mux);
    const bool taken = s_trigger.Take(s_ring.Newest(), NowMs(), force, &rec);
    portEXIT_CRITICAL(&s_mux);
    if (!taken) return false;
    std::string lines;
    int lost = 0;
    char line[diag::kLineBytes];
    for (uint32_t seq = rec.first; seq <= rec.last && seq != 0; ++seq) {
        portENTER_CRITICAL(&s_mux);
        const bool ok = s_ring.Read(seq, line);
        portEXIT_CRITICAL(&s_mux);
        if (!ok) {
            ++lost;
            continue;
        }
        lines.append(seq == rec.trigger ? ">> " : "   ").append(line).append("\n");
    }
    *out = diag::FormatRecordHeader(header_time, uptime_ms, fw, rec, lost);
    out->append(lines);
    out->append("\n");
    return true;
}

} // namespace diag_log
