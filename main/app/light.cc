/**
 * @file light.cc
 * @brief Frontlight state and its file.
 */

#include "light.h"

#include "comic_reader.h"
#include "frontlight.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include <esp_log.h>
#include <esp_timer.h>

namespace light {

namespace {

constexpr const char* TAG = "light";
constexpr const char* kPath = READER_DATA_DIR "/light.bin";
constexpr char kMagic[4] = {'C', 'I', 'P', 'L'};
constexpr uint8_t kVersion = 1;
constexpr int64_t kSaveDelayUs = 2000 * 1000;

// Vendor defaults (frontlight.cc RestoreBrightness / screen_frontlight.cc).
bool s_on = false;
int s_brightness = 40;
int s_warmth = 50;

bool s_dirty = false;
int64_t s_changed_us = 0;

void Apply() {
    auto& fl = Frontlight::GetInstance();
    if (s_on) {
        fl.SetWarmth(static_cast<uint8_t>(s_warmth)); // also picks the channels
        fl.SetBrightness(static_cast<uint8_t>(s_brightness), false);
    } else {
        fl.SetBrightness(0, false); // fades out; the channels stay as they are
    }
}

void Changed() {
    s_dirty = true;
    s_changed_us = esp_timer_get_time();
    Apply();
}

bool Save() {
    if (!viewer::ReaderEnsureDataDir()) return false;
    FILE* f = std::fopen(kPath, "wb");
    if (f == nullptr) return false;
    const uint8_t data[8] = {'C', 'I', 'P', 'L', kVersion, static_cast<uint8_t>(s_on ? 1 : 0),
                             static_cast<uint8_t>(s_brightness), static_cast<uint8_t>(s_warmth)};
    const bool ok = std::fwrite(data, 1, sizeof(data), f) == sizeof(data);
    return std::fclose(f) == 0 && ok;
}

} // namespace

void Load(bool restore_on) {
    FILE* f = std::fopen(kPath, "rb");
    if (f != nullptr) {
        uint8_t data[8];
        if (std::fread(data, 1, sizeof(data), f) == sizeof(data) && std::memcmp(data, kMagic, 4) == 0 &&
            data[4] == kVersion) {
            s_on = restore_on && data[5] != 0;
            s_brightness = std::clamp<int>(data[6], kMinBrightness, 100);
            s_warmth = std::clamp<int>(data[7], 0, 100);
        }
        std::fclose(f);
    }
    s_dirty = false;
    Apply();
    ESP_LOGI(TAG, "%s, brightness %d, warmth %d", s_on ? "on" : "off", s_brightness, s_warmth);
}

bool IsOn() {
    return s_on;
}

int Brightness() {
    return s_brightness;
}

int Warmth() {
    return s_warmth;
}

void SetOn(bool on) {
    if (on == s_on) return;
    s_on = on;
    Changed();
}

void SetBrightness(int percent) {
    percent = std::clamp(percent, kMinBrightness, 100);
    if (percent == s_brightness && s_on) return;
    s_brightness = percent;
    s_on = true;
    Changed();
}

void SetWarmth(int percent) {
    percent = std::clamp(percent, 0, 100);
    if (percent == s_warmth) return;
    s_warmth = percent;
    Changed();
}

void Tick(bool can_write) {
    if (!s_dirty || !can_write || esp_timer_get_time() - s_changed_us < kSaveDelayUs) return;
    SaveNow();
}

void SaveNow() {
    if (!s_dirty) return;
    if (Save()) {
        ESP_LOGI(TAG, "saved: %s, brightness %d, warmth %d", s_on ? "on" : "off", s_brightness, s_warmth);
    } else {
        ESP_LOGW(TAG, "could not save %s", kPath);
    }
    s_dirty = false;
}

} // namespace light
