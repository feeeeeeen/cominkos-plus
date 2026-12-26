/**
 * @file key_sound_player.cc
 * @brief The operation sound task (see key_sound_player.h).
 */

#include "key_sound_player.h"

#ifdef CIP_AUDIOTEST

#include "audio_out.h"

#include <algorithm>
#include <atomic>
#include <cstdio>

#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#define TAG "KeySound"

namespace key_sound_player {

namespace {

constexpr int kChunkFrames = 80;     // 5 ms written at a time: a newer request is seen between chunks
constexpr int kFadeFrames = 32;      // 2 ms fade of a sound cut by a newer one
constexpr int kWriteTimeoutMs = 200; // per chunk: no clock when it runs out
constexpr int kHeardWaitMs = 500;    // the first-sound probe gives up
constexpr int kStopId = -1;
constexpr uint32_t kStackBytes = 6144;

struct Request {
    int id;
    int64_t us;
};

QueueHandle_t s_queue = nullptr;
TaskHandle_t s_task = nullptr;
SemaphoreHandle_t s_done = nullptr;
std::atomic<const key_sound::Bank*> s_bank{nullptr};
std::atomic<int> s_lead_ms{0};
std::atomic<bool> s_log_each{true};
std::atomic<int> s_hold_ms{300};

portMUX_TYPE s_stats_lock = portMUX_INITIALIZER_UNLOCKED;
Stats s_stats;

int64_t NowUs() {
    return esp_timer_get_time();
}

void AddMax(int64_t* sum, int64_t* max, int64_t v) {
    *sum += v;
    *max = std::max(*max, v);
}

void SoundName(int id, char* out, size_t size) {
    std::snprintf(out, size, "%s %s", key_sound::ButtonName(key_sound::ButtonOf(id)),
                  key_sound::KindName(key_sound::KindOf(id)));
}

// The rest of a cut sound, faded to 0 over kFadeFrames.
void FadeOut(const int16_t* s, size_t left) {
    int16_t fade[kFadeFrames];
    const int n = static_cast<int>(std::min<size_t>(left, kFadeFrames));
    if (n == 0) return;
    for (int i = 0; i < n; ++i) fade[i] = static_cast<int16_t>(s[i] * (n - 1 - i) / n);
    esp_err_t err = ESP_OK;
    audio_out::Write(fade, static_cast<size_t>(n), kWriteTimeoutMs, &err);
}

void Task(void*) {
    const int16_t* cur = nullptr;
    size_t len = 0;
    size_t pos = 0;
    bool first = false;
    int64_t req_us = 0;
    int cur_id = -1;
    bool amp = false;
    int64_t quiet_from_us = 0; // the last sound has played out of the DMA by then
    // The probe of the latest sound.
    bool heard_pending = false;
    int heard_id = -1;
    int64_t heard_req_us = 0;
    int64_t heard_write_us = 0;
    int64_t heard_deadline_us = 0;
    int heard_amp_us = 0;

    for (;;) {
        TickType_t wait = portMAX_DELAY;
        const int64_t now = NowUs();
        if (cur != nullptr) {
            wait = 0;
        } else if (amp && s_hold_ms.load() >= 0) {
            const int64_t off_at = quiet_from_us + static_cast<int64_t>(s_hold_ms.load()) * 1000;
            wait = off_at > now ? pdMS_TO_TICKS((off_at - now) / 1000 + 1) : 0;
        } else if (amp) {
            wait = pdMS_TO_TICKS(1000); // (stays on; the hold may be changed)
        }
        if (heard_pending) wait = std::min<TickType_t>(wait, pdMS_TO_TICKS(5));

        Request r;
        if (xQueueReceive(s_queue, &r, wait) == pdTRUE) {
            if (r.id == kStopId) break;
            const key_sound::Bank* bank = s_bank.load();
            if (bank != nullptr && bank->samples != nullptr && r.id >= 0 && r.id < key_sound::kSounds) {
                if (cur != nullptr) {
                    FadeOut(cur + pos, len - pos);
                    portENTER_CRITICAL(&s_stats_lock);
                    ++s_stats.cut;
                    portEXIT_CRITICAL(&s_stats_lock);
                }
                int amp_us = 0;
                if (!amp) {
                    const int64_t t0 = NowUs();
                    audio_out::SetAmp(true);
                    amp_us = static_cast<int>(NowUs() - t0);
                    amp = true;
                    portENTER_CRITICAL(&s_stats_lock);
                    ++s_stats.amp_switches;
                    AddMax(&s_stats.amp_on_sum_us, &s_stats.amp_on_max_us, amp_us);
                    portEXIT_CRITICAL(&s_stats_lock);
                    const int lead = s_lead_ms.load();
                    if (lead > 0) vTaskDelay(pdMS_TO_TICKS(lead));
                }
                cur = bank->samples + bank->offset[r.id];
                len = bank->frames[r.id];
                pos = 0;
                first = true;
                req_us = r.us;
                cur_id = r.id;
                audio_out::ArmFirstSound();
                heard_pending = true;
                heard_id = r.id;
                heard_req_us = r.us;
                heard_write_us = -1;
                heard_amp_us = amp_us;
                heard_deadline_us = NowUs() + static_cast<int64_t>(kHeardWaitMs) * 1000;
            }
        }

        if (cur != nullptr) {
            const size_t n = std::min<size_t>(kChunkFrames, len - pos);
            esp_err_t err = ESP_OK;
            const size_t w = audio_out::Write(cur + pos, n, kWriteTimeoutMs, &err);
            if (first) {
                first = false;
                const int64_t d = NowUs() - req_us;
                heard_write_us = d;
                portENTER_CRITICAL(&s_stats_lock);
                ++s_stats.played;
                AddMax(&s_stats.write_sum_us, &s_stats.write_max_us, d);
                portEXIT_CRITICAL(&s_stats_lock);
            }
            pos += w;
            if (err != ESP_OK || w < n || pos >= len) {
                if (err != ESP_OK || w < n) {
                    portENTER_CRITICAL(&s_stats_lock);
                    ++s_stats.write_errors;
                    portEXIT_CRITICAL(&s_stats_lock);
                    char name[24];
                    SoundName(cur_id, name, sizeof(name));
                    ESP_LOGW(TAG, "%s: write stopped at %u/%u frames: %s", name, static_cast<unsigned>(pos),
                             static_cast<unsigned>(len), esp_err_to_name(err != ESP_OK ? err : ESP_FAIL));
                }
                cur = nullptr;
                quiet_from_us = NowUs() + static_cast<int64_t>(audio_out::QueueMs()) * 1000;
            }
        }

        if (heard_pending) {
            int64_t t = 0;
            if (audio_out::FirstSoundUs(&t)) {
                heard_pending = false;
                const int64_t d = t - heard_req_us;
                portENTER_CRITICAL(&s_stats_lock);
                ++s_stats.heard;
                AddMax(&s_stats.heard_sum_us, &s_stats.heard_max_us, d);
                portEXIT_CRITICAL(&s_stats_lock);
                if (s_log_each.load()) {
                    char name[24];
                    SoundName(heard_id, name, sizeof(name));
                    ESP_LOGI(TAG, "K2 %s: request -> written %lld us, -> out of DMA %lld us (amp on %d us, lead %d ms, %s)",
                             name, static_cast<long long>(heard_write_us), static_cast<long long>(d), heard_amp_us,
                             s_lead_ms.load(), audio_out::ShapeName(audio_out::CurrentShape()));
                }
            } else if (NowUs() > heard_deadline_us) {
                heard_pending = false;
                char name[24];
                SoundName(heard_id, name, sizeof(name));
                ESP_LOGW(TAG, "K2 %s: request -> written %lld us, not seen leaving the DMA in %d ms", name,
                         static_cast<long long>(heard_write_us), kHeardWaitMs);
            }
        }

        const int hold_ms = s_hold_ms.load();
        if (cur == nullptr && amp && hold_ms >= 0 && NowUs() >= quiet_from_us + static_cast<int64_t>(hold_ms) * 1000) {
            audio_out::SetAmp(false);
            amp = false;
        }
    }

    audio_out::SetAmp(false);
    xSemaphoreGive(s_done);
    vTaskDelete(nullptr);
}

} // namespace

bool Start(const Config& config) {
    if (s_task != nullptr) return true;
    if (s_queue == nullptr) s_queue = xQueueCreate(1, sizeof(Request));
    if (s_done == nullptr) s_done = xSemaphoreCreateBinary();
    if (s_queue == nullptr || s_done == nullptr) return false;
    xQueueReset(s_queue);
    s_lead_ms.store(config.amp_lead_ms);
    s_log_each.store(config.log_each);
    s_hold_ms.store(config.amp_hold_ms);
    audio_out::SetAmp(false);
    if (xTaskCreate(Task, "key_sound", kStackBytes, nullptr, config.priority, &s_task) != pdPASS) {
        s_task = nullptr;
        return false;
    }
    ESP_LOGI(TAG, "task started (priority %d, amp lead %d ms, hold %d ms, %s)", config.priority, config.amp_lead_ms,
             config.amp_hold_ms, audio_out::ShapeName(audio_out::CurrentShape()));
    return true;
}

void Stop() {
    if (s_task == nullptr) return;
    const Request r{kStopId, 0};
    xQueueOverwrite(s_queue, &r);
    if (xSemaphoreTake(s_done, pdMS_TO_TICKS(1000)) != pdTRUE) {
        ESP_LOGE(TAG, "task did not end in 1 s");
    }
    s_task = nullptr;
    audio_out::SetAmp(false);
}

bool Running() {
    return s_task != nullptr;
}

void SetBank(const key_sound::Bank* bank) {
    s_bank.store(bank);
}

void SetAmpLeadMs(int ms) {
    s_lead_ms.store(ms);
}

void SetAmpHoldMs(int ms) {
    s_hold_ms.store(ms);
}

void SetLogEach(bool on) {
    s_log_each.store(on);
}

void Play(int id) {
    if (s_task == nullptr) return;
    const Request r{id, NowUs()};
    portENTER_CRITICAL(&s_stats_lock);
    ++s_stats.requests;
    portEXIT_CRITICAL(&s_stats_lock);
    xQueueOverwrite(s_queue, &r);
}

Stats GetStats() {
    portENTER_CRITICAL(&s_stats_lock);
    const Stats s = s_stats;
    portEXIT_CRITICAL(&s_stats_lock);
    return s;
}

void ResetStats() {
    portENTER_CRITICAL(&s_stats_lock);
    s_stats = Stats();
    portEXIT_CRITICAL(&s_stats_lock);
}

} // namespace key_sound_player

#endif // CIP_AUDIOTEST
