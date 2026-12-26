/**
 * @file screenshot.cc
 * @brief The framebuffer as a PGM file on the SD card.
 */

#include "screenshot.h"

#include "canvas.h"
#include "comic_reader.h" // READER_DATA_DIR
#include "epdiy.h"
#include "metalio_epd.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>

#include <esp_log.h>
#include <esp_timer.h>

namespace screenshot {

namespace {

constexpr const char* TAG = "screenshot";
constexpr const char* kDir = READER_DATA_DIR "/screenshots";
constexpr int kMaxShots = 10000;
constexpr int kMaxWidth = 1216;

} // namespace

bool Save(const char* note) {
    struct stat st;
    if (stat(READER_DATA_DIR, &st) != 0 && mkdir(READER_DATA_DIR, 0775) != 0) return false;
    if (stat(kDir, &st) != 0 && mkdir(kDir, 0775) != 0) {
        ESP_LOGE(TAG, "cannot make %s", kDir);
        return false;
    }
    char path[64];
    int number = 1;
    for (; number < kMaxShots; ++number) {
        std::snprintf(path, sizeof(path), "%s/shot_%04d.pgm", kDir, number);
        if (stat(path, &st) != 0) break;
    }
    if (number >= kMaxShots) return false;

    const int64_t t0 = esp_timer_get_time();
    ui::Canvas canvas(epd_hl_get_framebuffer(MetalioEpd_Hl()), epd_width(), epd_height());
    const int width = canvas.Width();
    const int height = canvas.Height();
    if (width > kMaxWidth) return false;
    FILE* f = std::fopen(path, "wb");
    if (f == nullptr) {
        ESP_LOGE(TAG, "cannot open %s", path);
        return false;
    }
    bool ok = std::fprintf(f, "P5\n%d %d\n255\n", width, height) > 0;
    static uint8_t row[kMaxWidth]; // main task only
    for (int y = 0; ok && y < height; ++y) {
        for (int x = 0; x < width; ++x) row[x] = static_cast<uint8_t>(canvas.GetPixel(x, y) * 17);
        ok = std::fwrite(row, 1, static_cast<size_t>(width), f) == static_cast<size_t>(width);
    }
    ok = std::fclose(f) == 0 && ok;
    if (!ok) {
        ESP_LOGE(TAG, "write failed: %s", path);
        std::remove(path);
        return false;
    }
    ESP_LOGI(TAG, "saved %s (%dx%d, %d ms)", path, width, height,
             static_cast<int>((esp_timer_get_time() - t0) / 1000));
    if (note != nullptr && note[0] != '\0') {
        // Same name, .txt. The picture counts even when this cannot be written.
        std::memcpy(path + std::strlen(path) - 3, "txt", 3);
        FILE* t = std::fopen(path, "wb");
        if (t != nullptr) {
            std::fputs(note, t);
            std::fclose(t);
        }
    }
    return true;
}

} // namespace screenshot
