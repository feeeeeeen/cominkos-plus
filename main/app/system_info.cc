/**
 * @file system_info.cc
 * @brief Reading cache clean-up and device information.
 */

#include "system_info.h"

#include "epub_index.h"

#include "bq27220_gauge.h"
#include "comic_reader.h"
#include "diag.h"
#include "metalio_sd.h"
#include "page_store.h"
#include "thumbs.h"

#include <cstdio>

#include <esp_app_desc.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_ota_ops.h>
#include <esp_vfs_fat.h>

namespace system_info {

namespace {

constexpr const char* TAG = "system_info";
int s_vcom_mv = 0;          // the device's own
bool s_vcom_from_bh1098 = false;
int s_vcom_override_mv = 0; // the setting's; 0 = none
bool s_vcom_pending = false; // the BH1098 record is still being read

std::string Mb(uint64_t bytes) {
    char text[32];
    std::snprintf(text, sizeof(text), "%llu MB", static_cast<unsigned long long>(bytes >> 20));
    return text;
}

} // namespace

int ClearReadingCache() {
    const int pages = viewer::page_store::DeleteAll();
    const int thumbs = shelf::DeleteAllThumbs();
    // The home screen's large covers: made again when shown (the history stays).
    const int covers = shelf::DeleteAllCovers();
    // A cover file kept for the sleep screen until 2026-11-26 (no longer written).
    std::remove(READER_DATA_DIR "/sleep_cover.bin");
    // The EPUB bookshelf's index (stage E4): read again from the books when
    // shown (the places read and the history stay). Its thumbnails went above.
    const bool index = shelf::epub_index::Clear(READER_DATA_DIR "/epub_index.txt");
    ESP_LOGI(TAG, "reading cache cleared: %d page files, %d thumbnails, %d large covers, EPUB index %s", pages,
             thumbs, covers, index ? "removed" : "none");
    return pages + thumbs + covers + (index ? 1 : 0);
}

void SetPanelVcom(int mv, bool from_bh1098) {
    s_vcom_mv = mv;
    s_vcom_from_bh1098 = from_bh1098;
}

void SetPanelVcomPending(bool pending) {
    s_vcom_pending = pending;
}

void SetPanelVcomOverride(int mv) {
    s_vcom_override_mv = mv;
}

int PanelVcomMv() {
    return s_vcom_override_mv != 0 ? s_vcom_override_mv : s_vcom_mv;
}

int DevicePanelVcomMv() {
    return s_vcom_mv;
}

std::vector<Item> About() {
    std::vector<Item> items;
    const esp_app_desc_t* app = esp_app_get_description();
    items.push_back({"ファームウェア", std::string("ComInkOS Plus ") + app->version});
    items.push_back({"ビルド", std::string(app->date) + " " + app->time});
    const esp_partition_t* running = esp_ota_get_running_partition();
    items.push_back({"起動した領域", running != nullptr ? running->label : "?"});

    int level = -1;
    bool charging = false;
    bool discharging = false;
    // The main loop's reading every second; the gauge itself only before there is one.
    auto& gauge = Bq27220Gauge::GetInstance();
    if (gauge.GetCachedBatteryLevel(level, charging, discharging) ||
        gauge.GetBatteryLevel(level, charging, discharging)) {
        char text[32];
        std::snprintf(text, sizeof(text), "%d%%%s", level, charging ? "（充電中）" : "");
        items.push_back({"電池", text});
    } else {
        items.push_back({"電池", "不明"});
    }

    uint64_t total = 0;
    uint64_t free = 0;
    if (MetalioSd_Ok() && esp_vfs_fat_info(METALIO_SD_MOUNT_POINT, &total, &free) == ESP_OK) {
        items.push_back({"SD カード", Mb(free) + " 空き / " + Mb(total)});
    } else {
        items.push_back({"SD カード", "使えません"});
    }
    items.push_back({"PSRAM", Mb(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)) + " 空き / " +
                                  Mb(heap_caps_get_total_size(MALLOC_CAP_SPIRAM))});
    char vcom[80];
    if (s_vcom_override_mv != 0) {
        std::snprintf(vcom, sizeof(vcom), "%d mV（設定。端末の値 %d mV%s）", s_vcom_override_mv, s_vcom_mv,
                      s_vcom_pending ? "、読み込み中" : "");
    } else {
        std::snprintf(vcom, sizeof(vcom), "%d mV（%s）", s_vcom_mv, s_vcom_pending       ? "読み込み中"
                      : s_vcom_from_bh1098 ? "パネルの記録"
                                           : "初期値");
    }
    items.push_back({"画面の VCOM", vcom});
    // The diagnostic records' count of panel power-ups (docs/storage-ja.md).
    if (diag::Enabled()) {
        uint32_t count = 0;
        uint32_t failed = 0;
        diag::SinceBoot(&count, &failed);
        char power[80];
        std::snprintf(power, sizeof(power), "%u 回、やり直し %u 回（起動から）", static_cast<unsigned>(count),
                      static_cast<unsigned>(failed));
        items.push_back({"画面の電源", power});
    }
    return items;
}

} // namespace system_info
