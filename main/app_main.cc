/**
 * @file app_main.cc
 * @brief ComInkOS Plus: board bring-up, bookshelf, comic reader.
 *
 * The board drivers are the vendor ones (v2.0.80); the bring-up order
 * follows the vendor MetalioEInk4PlusBoard constructor.
 *
 * At boot the bookshelf is shown (device setting "本棚のフォルダ", /comics
 * by default). The device settings (main/app/device_settings, SD file
 * /.cominkos-plus/device.txt) choose what the keys and touches below do;
 * the defaults are listed here.
 *
 * Controls (touch acts at release):
 *   bookshelf        tap a book = open it, tap a folder = go in, tap the
 *                    header = up; swipe left / right = next / previous page
 *   reading          tap left half / swipe right = next page, tap right half
 *                    / swipe left = previous (right-to-left books; "読書中の
 *                    タッチ操作", "次のページ", "前のページ"); tap the
 *                    bottom strip = page slider ("N / total", page 1 at the
 *                    right end): drag and lift to jump, it stays up; tap the
 *                    page or swipe down to close
 *   bezel keys       HOME = back to the bookshelf / its top folder; PREV /
 *                    NEXT = previous / next page ("ボタンの割り当て")
 *   status bar       reading: page, share, battery (and the book's name) in a
 *                    band at the bottom or top ("ステータスバー" settings)
 *   HOME held 0.8 s  settings screen (again: back; also the header tap, HOME,
 *                    BOOT, power), with a vibration
 *   HOME twice       full refresh: every pixel driven with GC16 (also the
 *                    areas that stayed white); a single HOME acts 0.4 s later
 *   BOOT             back: reading -> bookshelf, bookshelf -> up a folder
 *                    ("ボタンの割り当て")
 *   BOOT held 2 s    USB disk on / off (vendor usb_virtual_disk), with a
 *                    vibration as the 2 s are up (no need to let go): the SD card
 *                    appears on the PC; the book is closed meanwhile and the
 *                    bookshelf is shown again afterwards
 *   swipe down from the top edge  frontlight panel: brightness and warmth
 *                    (drag or - / +), the lamp button turns the light on / off,
 *                    the refresh button closes it with a clean redraw; swipe
 *                    up, tap below it, BOOT or power close it
 *   swipe up from the bottom edge (reading)  image quality panel: tap a
 *                    tile, pick a value (applied at once); tap outside,
 *                    swipe down or press power to close
 *   power click      close a panel, else redraw the current screen (GC16;
 *                    "電源ボタンの短押し")
 *   volume + / -     previous / next page, or bookshelf page ("ボタンの割り当て";
 *                    brightness up / down before 2026-11-22)
 *   power long press power off once held 3 s (key driver), with a vibration;
 *                    every power off first shows a text-only shutdown screen
 *   start-up         a short vibration once the firmware runs
 *   no input         power off after 30 min on battery ("自動で電源を切るまでの時間")
 */

#include "bh1098.h"
#include "book_library.h"
#include "comic_reader.h"
#include "bq27220_gauge.h"
#include "config.h"
#include "epd_board_metalio_eink4_plus.h"
#include "epd_logical.h"
#include "epdiy.h"
#include "epub_view.h"
#include "epub_books.h"
#include "epub_index.h"
#include "books_stroke.h"
#include "epub_shelf_view.h"
#include "position.h"
#include "screen_cycle.h"
#include "text_panel.h"
#include "toc_list.h"
#include "frontlight.h"
#include "canvas.h"
#include "gesture.h"
#include "page_view.h"
#include "quality_panel.h"
#include "light.h"
#include "bench.h"
#include "ghost_test.h"
#include "light_panel.h"
#include "device_settings.h"
#include "diag.h"
#include "folder_cover.h"
#include "resume_book.h"
#include "rtc_clock.h"
#include "home_view.h"
#include "item_menu.h"
#include "kept_screen.h"
#include "key_events.h"
#include "sleep_badge.h"
#include "page_store.h"
#include "system_info.h"
#include "page_slider.h"
#include "reading_settings.h"
#include "settings_screen.h"
#include "status_bar.h"
#include "logo_screen.h"
#include "last_book.h"
#include "recent_books.h"
#include "library.h"
#include "shelf_view.h"
#include "thumb_worker.h"
#include "PageImage.h"
#include "simd.h"
#include "thumbs.h"
#include "metalio_accel.h"
#include "metalio_epd.h"
#include "metalio_keys.h"
#include "metalio_power.h"
#include "metalio_rtc.h"
#include "metalio_sd.h"
#include "metalio_touch.h"
#include "metalio_vibe.h"
#include "panel_power.h"
#include "power_off.h"
#include "screenshot.h"
#include "deep_sleep.h"
#include "sleep_test.h"
#include "audio_test.h"
#include "light_sleep.h"
#include "test_screen.h"
#include "usb_exit_hint.h"
#include "usb_screen.h"
#include "usb_virtual_disk.h"
#include "tusb.h" // tud_mounted(): the USB screen's link state

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include <esp_app_desc.h>
#include <esp_event.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_ota_ops.h>
#include <esp_system.h>
#include <esp_rom_crc.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <nvs_flash.h>
#include <sys/stat.h>

#define TAG "cominkos_plus"

namespace {

namespace ds = device_settings;

// The thumbnail tone changed: prune the earlier files when the bookshelf is next shown.
bool s_thumb_prune_pending = false;
// The home screen's kept pictures are out of date (the thumbnail tone
// changed): dropped before it is drawn next.
bool s_home_pictures_stale = false;

enum KeyIndex { kKeyBoot = 0, kKeyVolUp = 1, kKeyVolDown = 2, kKeyPower = 3, kKeyCount = 4 };
const char* const kKeyNames[kKeyCount] = {"BOOT", "VOL+", "VOL-", "POWER"};

constexpr int kLoopMs = 20;                 // Input poll period
constexpr int64_t kStatusPeriodUs = 30 * 1000 * 1000; // Battery / heap log period
constexpr int kBrightnessStep = 5;          // Frontlight step per volume key press
constexpr int64_t kUsbHoldUs = 2000 * 1000; // BOOT hold that toggles the USB disk
constexpr int64_t kUsbOffWaitUs = 5000 * 1000; // Power off: wait for the USB disk to stop

void InitNvs() {
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);
}

void LogBootInfo() {
    const esp_app_desc_t* app = esp_app_get_description();
    const esp_partition_t* running = esp_ota_get_running_partition();
    ESP_LOGI(TAG, "ComInkOS Plus %s (%s %s)", app->version, app->date, app->time);
    ESP_LOGI(TAG, "running partition %s @0x%lx, reset reason %d", running ? running->label : "?",
             running ? static_cast<unsigned long>(running->address) : 0UL,
             static_cast<int>(esp_reset_reason()));
}

// Why this start happened (deep_sleep.h): set first thing in app_main.
deep_sleep::Note s_wake;

// Start-up timing (docs/power-ja.md): esp_timer
// times of the main steps, logged in one line once the first screen is up.
// The log's own clock ("I (ms)") counts from the chip reset (the
// bootloader's lines start at ~27 ms, app_main at ~1070 ms in the logs of
// 2026-11-21); the line also gives that clock at app_main, so the two can
// be lined up whichever origin esp_timer has.
struct StartMark {
    const char* name;
    int64_t us;
};
constexpr int kStartMarks = 10;
StartMark s_start_marks[kStartMarks];
int s_start_mark_count = 0;
uint32_t s_log_ms_at_app = 0; // the log's clock ("I (ms)") at app_main(), to line the two up

void MarkStart(const char* name) {
    if (s_start_mark_count < kStartMarks) s_start_marks[s_start_mark_count++] = {name, esp_timer_get_time()};
}

void LogStartTiming(const char* screen) {
    char line[320];
    int n = std::snprintf(line, sizeof(line), "start timing (%s, %s):", s_wake.wake == deep_sleep::Wake::Button  ? "power key wake"
                               : s_wake.wake == deep_sleep::Wake::Timer ? "timer wake"
                                                                         : "power on", screen);
    for (int i = 0; i < s_start_mark_count && n > 0 && n < static_cast<int>(sizeof(line)); ++i) {
        n += std::snprintf(line + n, sizeof(line) - n, " %s %lld", s_start_marks[i].name,
                           static_cast<long long>(s_start_marks[i].us / 1000));
    }
    ESP_LOGI(TAG, "%s ms (esp_timer; app_main at log time %u ms)", line, static_cast<unsigned>(s_log_ms_at_app));
}

// Last battery reading (the bookshelf's header and the reading status bar show it).
int s_battery_level = -1;
bool s_battery_charging = false;

// The gauge's level (bq27220_gauge.cc, the vendor's) is made for a sample
// every second, as the vendor's system monitor task (not run here) took:
// its full-charge check starts over after a 2 s gap and needs 30 s, so a
// reading every 30 s stayed at 95% for ever. Read from the
// main loop only: no I2C during a panel update.
constexpr int64_t kBatteryPeriodUs = 1000 * 1000;
constexpr int kBatteryFailLimit = 30; // failed readings in a row before the level is shown unknown
int s_battery_fails = 0;

// One reading; true when the shown level or charging changed. A failed
// reading keeps the last level for a while (the gauge's start-up delay, a
// busy bus) instead of blinking the battery away.
bool ReadBattery() {
    int level = -1;
    bool charging = false;
    bool discharging = false;
    int new_level = s_battery_level;
    bool new_charging = s_battery_charging;
    if (Bq27220Gauge::GetInstance().GetBatteryLevel(level, charging, discharging)) {
        s_battery_fails = 0;
        new_level = level;
        new_charging = charging;
    } else if (++s_battery_fails >= kBatteryFailLimit) {
        new_level = -1;
        new_charging = false;
    }
    const bool changed = new_level != s_battery_level || new_charging != s_battery_charging;
    s_battery_level = new_level;
    s_battery_charging = new_charging;
    return changed;
}

// The log every kStatusPeriodUs: the level held by ReadBattery(), with the
// gauge's voltage and current (to tell a stuck level from the charger's).
void LogStatus() {
    auto& gauge = Bq27220Gauge::GetInstance();
    int level = -1;
    bool charging = false;
    bool discharging = false;
    const bool battery = gauge.GetCachedBatteryLevel(level, charging, discharging);
    uint16_t mv = 0;
    int16_t ma = 0;
    const bool have_mv = gauge.ReadVoltageMv(mv);
    const bool have_ma = gauge.ReadCurrentMa(ma);
    diag::SetBattery(have_mv ? static_cast<int>(mv) : -1, have_ma ? static_cast<int>(ma) : 0);
    ESP_LOGI(TAG, "battery %s level=%d charging=%d discharging=%d %d mV %d mA | heap internal=%u KB psram=%u KB",
             battery ? "ok" : "n/a", battery ? level : s_battery_level, charging ? 1 : 0, discharging ? 1 : 0,
             have_mv ? static_cast<int>(mv) : -1, have_ma ? static_cast<int>(ma) : 0,
             static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
}

// The BH1098's VCOM record (0: none) as the device's own value. The panel
// takes it from its next power-up, unless the setting 画面の VCOM chose
// another value (that one stays).
void ApplyDeviceVcom(int mv, const char* panel) {
    system_info::SetPanelVcomPending(false);
    if (mv == 0) {
        ESP_LOGW(TAG, "panel VCOM record unavailable; board default %d mV kept", -EPD_VCOM_MV);
        return;
    }
    const int before = system_info::PanelVcomMv();
    system_info::SetPanelVcom(mv, true);
    const int now = system_info::PanelVcomMv();
    if (now != before) {
        PanelPower_Off();
        // EPDiy takes the magnitude in mV, as in the vendor refresh path.
        epd_set_vcom(static_cast<uint16_t>(-now));
    }
    ESP_LOGI(TAG, "panel VCOM record %d mV (panel %s); %d mV used", mv, panel, now);
}

// BH1098 start-up (docs/power-ja.md): since v2.0.83 the
// vendor no longer power-cycles the chip at boot. The UART is opened in
// BringUp(); the mode, version and VCOM record are asked on a background
// task once the first screen is up, and the main loop takes the result.
// A chip that did not answer that way gets the old reset at the next start
// (this file says so).
constexpr const char* kBh1098ResetFile = READER_DATA_DIR "/bh1098_reset.txt";
int64_t s_bh1098_rail_on_us = 0; // P14 on (MetalioEpd_Init())
bool s_bh1098_query = false;     // a background query is owed / running

void StartBh1098Query() {
    if (!s_bh1098_query) return;
    if (!Bh1098_StartQuery(s_bh1098_rail_on_us)) {
        s_bh1098_query = false;
        system_info::SetPanelVcomPending(false);
    }
}

void PollBh1098Query() {
    if (!s_bh1098_query) return;
    bool ready = false;
    int mv = 0;
    char panel[80];
    if (!Bh1098_TakeQueryResult(&ready, &mv, panel, sizeof(panel))) return;
    s_bh1098_query = false;
    ApplyDeviceVcom(mv, panel);
    if (!ready && MetalioSd_Ok()) {
        if (FILE* f = std::fopen(kBh1098ResetFile, "w")) {
            std::fputs("BH1098 did not answer without a power reset\n", f);
            std::fclose(f);
        }
        ESP_LOGW(TAG, "BH1098 did not answer; its power is reset at the next start");
    }
}


void BringUp() {
    if (!MetalioEpd_Init()) {
        ESP_LOGE(TAG, "EPD init failed");
    }
    MarkStart("epd");
    s_bh1098_rail_on_us = esp_timer_get_time(); // the board init sets P14 (the BH1098 rail)
    system_info::SetPanelVcom(-EPD_VCOM_MV, false); // until the BH1098 record comes
    MetalioPower_Init();

    // The frontlight shares nothing with P14, but the vendor keeps its
    // physical output off until the BH1098 rail reset has finished (since
    // v2.0.83 there is none at boot, and the vendor lets it go at once; here
    // only the rare reset below still waits for it).
    auto& fl = Frontlight::GetInstance();
    fl.Init(FL_COOL_PIN, FL_WARM_PIN);
    fl.SetOutputDeferred(true);
    fl.SetCct(FrontlightCct::kOff);
    fl.SetBrightness(0, false);

    MetalioRtc_Init();
    MetalioAccel_Init();
    if (!metalio_touch_init()) {
        ESP_LOGE(TAG, "touch not found");
    }
    MetalioVibe_Init();
    // Started: a short vibration, so a power key held to switch on can be let
    // go (not on the silent power-off timer wake).
    if (s_wake.wake != deep_sleep::Wake::Timer) MetalioVibe_Pulse();
    MetalioSd_Init();
    MarkStart("sd");
    UsbVirtualDisk::GetInstance().Init();
    MarkStart("usb");
    MetalioKeys_Init();

    MarkStart("keys");
    // The reset only when the chip did not answer without it the start before.
    const bool bh1098_reset = MetalioSd_Ok() && std::remove(kBh1098ResetFile) == 0;
    if (bh1098_reset) {
        ESP_LOGW(TAG, "BH1098: power reset (it did not answer the start before)");
        char panel[80];
        const bool ready = Bh1098_Init();
        const int mv = ready ? Bh1098_ReadPanelVcomMv(panel, sizeof(panel)) : 0;
        if (!ready) ESP_LOGW(TAG, "BH1098 unavailable; board default VCOM %d mV kept", -EPD_VCOM_MV);
        ApplyDeviceVcom(mv, panel);
    } else if (Bh1098_Open()) {
        s_bh1098_query = true; // asked once the first screen is up
        system_info::SetPanelVcomPending(true);
    }
    fl.SetOutputDeferred(false);

    ESP_LOGI(TAG, "bring-up done epd=%s touch=%s sd=%s rtc=%s accel=%s gauge=%s",
             MetalioEpd_Ready() ? "ok" : "FAIL", metalio_touch_ok() ? "ok" : "FAIL",
             MetalioSd_Ok() ? "ok" : "FAIL", MetalioRtc_Ok() ? "ok" : "FAIL",
             MetalioAccel_Ok() ? "ok" : "FAIL",
             Bq27220Gauge::GetInstance().IsReady() ? "ok" : "n/a");
}

// ---- Device settings (docs/settings-ja.md) ---------------------------

constexpr const char* kDeviceSettingsFile = READER_DATA_DIR "/device.txt";

// The panel VCOM from the settings (画面の VCOM; 端末の値 = the one set at
// boot, ApplyPanelVcom()). As the ghosting investigation does: the rails off,
// then the new value, which the next power-up takes.
void ApplyVcomSetting() {
    const int override_mv = -device_settings::PanelVcomOverrideMv(); // 0 or negative
    const int before = system_info::PanelVcomMv();
    system_info::SetPanelVcomOverride(override_mv);
    const int mv = system_info::PanelVcomMv();
    if (mv == before) return;
    PanelPower_Off();
    epd_set_vcom(static_cast<uint16_t>(-mv));
    ESP_LOGI(TAG, "panel VCOM %d mV from the next update (%s)", mv, override_mv != 0 ? "setting" : "device's own");
}

// Settings that other parts act on.
void ApplyDeviceSettings() {
    using device_settings::Get;
    using device_settings::Setting;
    ApplyVcomSetting();
    diag::SetEnabled(Get(Setting::DiagLog) != 0);
    viewer::page_store::SetEnabled(Get(Setting::PageStore) != 0);
    viewer::page_store::SetLimitBytes(device_settings::PageStoreLimitBytes());
    // Vibration none = intensity 0 (MetalioVibe_Pulse() then does nothing).
    MetalioVibe_SetIntensity(device_settings::VibrationIntensity());
    // Thumbnail tone: other file names, so the shown books' are made again
    // (the worker gets the new list when the bookshelf is drawn) and the old
    // ones pruned then.
    const uint8_t thumb_auto = Get(Setting::ThumbAutoTone);
    const uint8_t thumb_darken = Get(Setting::ThumbDarken);
    if (thumb_auto != shelf::ThumbAutoTone() || thumb_darken != shelf::ThumbDarken()) {
        shelf::thumb_worker::Pause();
        shelf::SetThumbTone(thumb_auto, thumb_darken);
        s_thumb_prune_pending = true;
        s_home_pictures_stale = true;
        ESP_LOGI(TAG, "thumbnail tone: auto %u, darken %u", static_cast<unsigned>(thumb_auto),
                 static_cast<unsigned>(thumb_darken));
    }
}

// Read device.txt (written with the defaults and their choices when missing,
// so it can be edited over the USB disk until the settings screen exists).
void LoadDeviceSettings() {
    const bool read = device_settings::Load(kDeviceSettingsFile);
    if (!read && viewer::ReaderEnsureDataDir() && device_settings::Save(kDeviceSettingsFile)) {
        ESP_LOGI(TAG, "device settings: wrote the defaults to %s", kDeviceSettingsFile);
    }
    if (read && device_settings::LoadedOlderFormat() && device_settings::Save(kDeviceSettingsFile)) {
        ESP_LOGI(TAG, "device settings: upgraded %s to the current format", kDeviceSettingsFile);
    }
    ApplyDeviceSettings();
    ESP_LOGI(TAG, "device settings %s: shelf %s, auto power off %d min", read ? "loaded" : "defaults",
             device_settings::ShelfFolder().c_str(), device_settings::AutoPowerOffMinutes());
}

std::string ShelfRootPath() {
    return std::string(METALIO_SD_MOUNT_POINT) + device_settings::ShelfFolder();
}

// Home: the books read lately (docs/home-ja.md).
// Books: the EPUB bookshelf "書籍" (docs/epub-ja.md); Epub: an EPUB read.
enum class Mode : uint8_t { Shelf, Reading, Usb, Settings, Home, Epub, Books };
Mode s_mode = Mode::Shelf;

shelf::ShelfView s_shelf;
shelf::HomeView s_home;
shelf::EpubShelfView s_books; // the EPUB bookshelf "書籍" (stage E4)
// The EPUB bookshelf's folder holds an EPUB (the role ホーム and the headers
// leave it out while it does not; checked at the start, after the USB disk
// and the settings).
bool s_books_present = false;
// Books in the history when it was last read (the bookshelf's house, the
// home screen's choice at a start); kept up to date where it changes.
int s_history_books = 0;
// A book's menu over the bookshelf (a book held; the bookshelf menu below).
ui::ItemMenu s_shelf_menu;
// The bookshelf's page slider (a tap on the page dots; 2026-11-26,
// docs/shelf-ja.md): its own, apart from the reader's.
ui::PageSlider s_shelf_slider;
int64_t s_shelf_slider_drawn_us = 0;
bool s_shelf_slider_stale = false; // the target moved since it was last drawn
std::string s_shelf_menu_book;
ui::LightPanel s_light;       // frontlight panel (bookshelf and reading)
ui::PageSlider s_slider;      // page slider (reading)
ui::SettingsScreen s_settings; // device settings (HOME long press)
Mode s_settings_back = Mode::Shelf; // the screen under the settings
int64_t s_shelf_drawn_us = 0; // last bookshelf update (thumbnail redraws are spaced)
int s_thumbs_made = 0;        // thumbnails made since the bookshelf was last drawn

constexpr int64_t kThumbRedrawUs = 2000 * 1000; // at most one thumbnail redraw per 2 s
constexpr int64_t kCoverCheckUs = 500 * 1000;   // folder cover re-pick check period

// Draw the bookshelf and update the panel. `new_page`: the visible books
// changed, so the thumbnail worker gets the new list.
// The bookshelf header's clock: the minute shown (-1 = none), so the main
// loop redraws the header when it changes (ShelfClockChanged()).
int s_shelf_clock_minute = -1;

void SetShelfClock() {
    clock_fields::DateTime now;
    if (rtc_clock::Now(&now)) {
        s_shelf.SetClock(now.hour, now.minute);
        s_home.SetClock(now.hour, now.minute);
        s_books.SetClock(now.hour, now.minute);
        s_shelf_clock_minute = now.hour * 60 + now.minute;
    } else {
        s_shelf.SetClock(-1, -1); // never set: no time at all
        s_home.SetClock(-1, -1);
        s_books.SetClock(-1, -1);
        s_shelf_clock_minute = -1;
    }
}

// When a book is opened, for the history (shelf/recent_books.h):
// "YYYY-MM-DD HH:MM", or "-" when the clock was never set.
std::string OpenedStamp() {
    clock_fields::DateTime now;
    if (!rtc_clock::Now(&now)) return "-";
    char text[24];
    std::snprintf(text, sizeof(text), "%04d-%02d-%02d %02d:%02d", now.year, now.month, now.day, now.hour,
                  now.minute);
    return text;
}

// The minute the header would show now differs from the one it shows.
bool ShelfClockChanged() {
    clock_fields::DateTime now;
    const int minute = rtc_clock::Now(&now) ? now.hour * 60 + now.minute : -1;
    return minute != s_shelf_clock_minute;
}

void ShelfShown(bool new_page);

// The last input (a key's edge, a finger lifted): the bookshelf's log line
// counts its time from there (docs/shelf-ja.md).
int64_t s_input_us = 0;

// The bookshelf's page from a page drawn ahead when the turn found one
// (docs/shelf-ja.md), else drawn now.
void ShowShelf(viewer::Refresh refresh, bool new_page) {
    const int64_t t0 = esp_timer_get_time();
    uint8_t* frame = epd_hl_get_framebuffer(MetalioEpd_Hl());
    ui::Canvas canvas(frame, epd_width(), epd_height());
    s_shelf.SetHomeButton(s_history_books > 0);
    s_shelf.SetEpubButton(s_books_present); // the EPUB bookshelf's icon (stage E4)
    s_shelf.SetBattery(s_battery_level, s_battery_charging);
    SetShelfClock();
    const bool ahead = new_page && s_shelf.TakePrepared(canvas, frame);
    if (!ahead) s_shelf.Draw(canvas);
    s_shelf_menu.Draw(canvas); // when it is open
    if (s_shelf_slider.IsOpen()) s_shelf_slider.Draw(canvas);
    const int64_t t_update = esp_timer_get_time();
    int update_ms = 0;
    viewer::ShowFrame(nullptr, &update_ms, refresh, viewer::WaveformSet::Trimmed);
    // The time from the input to the update's end, when this followed one
    // (not a thumbnail's redraw); the tiles were made before t0.
    const shelf::ShelfView::Stats& st = s_shelf.LastStats();
    const int64_t now = esp_timer_get_time();
    char input[40] = "";
    if (new_page && s_input_us > 0 && now - s_input_us < 5000 * 1000) {
        std::snprintf(input, sizeof(input), ", from input %d ms", static_cast<int>((now - s_input_us) / 1000));
    }
    // ahead: no (drawn now), ready (drawn ahead), finished +N (N steps of it done at the turn),
    // unused (taken at the turn, but stale at the drawing: drawn now).
    char ahead_text[32];
    if (!new_page) {
        std::snprintf(ahead_text, sizeof(ahead_text), "-"); // a redraw of the page shown
    } else if (st.ahead == shelf::ShelfView::Ahead::None) {
        std::snprintf(ahead_text, sizeof(ahead_text), "no");
    } else if (!ahead) {
        std::snprintf(ahead_text, sizeof(ahead_text), "unused");
    } else if (st.ahead == shelf::ShelfView::Ahead::Ready) {
        std::snprintf(ahead_text, sizeof(ahead_text), "ready");
    } else {
        std::snprintf(ahead_text, sizeof(ahead_text), "finished +%d", st.finished);
    }
    // The work behind it (docs/shelf-ja.md): the tiles'
    // (progress files, folder covers, book counts) and the thumbnails'
    // (name, open, read). A redraw of the page shown: its drawing's alone.
    shelf::ShelfView::Times work = st.times;
    if (!new_page) {
        const shelf::ShelfView::Times drawing = work;
        work = shelf::ShelfView::Times();
        work.drawn = drawing.drawn;
        work.thumbs = drawing.thumbs;
        work.load = drawing.load;
        work.draw_us = drawing.draw_us;
    }
    char work_text[192];
    shelf::ShelfView::FormatTimes(work, work_text, sizeof(work_text));
    ESP_LOGI(TAG,
             "bookshelf shown (%s %d ms | page %d/%d: tiles %d ms, draw %d ms, %d missing, ahead %s (%d kept), "
             "before update %d ms%s | %s)",
             viewer::RefreshName(refresh), update_ms, s_shelf.Page() + 1, s_shelf.PageCount(),
             new_page ? st.tiles_ms : 0, st.draw_ms, st.missing, ahead_text, new_page ? st.kept : 0,
             static_cast<int>((t_update - t0) / 1000), input, work_text);
    if (new_page) s_input_us = 0; // counted once
    ShelfShown(new_page);
}

// After the bookshelf went on the panel (ShowShelf(), or the screen kept for
// a light sleep's wake): the thumbnail worker follows it.
void ShelfShown(bool new_page) {
    s_shelf_drawn_us = esp_timer_get_time();
    s_thumbs_made = 0;
    if (new_page) shelf::thumb_worker::SetWanted(s_shelf.WantedThumbs());
    if (new_page && s_thumb_prune_pending) {
        // After a thumbnail tone change: the earlier files go, when idle.
        shelf::thumb_worker::RequestPrune(s_shelf.Root());
        s_thumb_prune_pending = false;
    }
}

// Reading status bar (device settings "ステータスバー" and its items), drawn
// over each page by the reader.
void DrawReadingStatus(uint8_t* frame, int page, int page_count, const char* book_path) {
    using S = ds::Setting;
    ui::StatusBarStyle style;
    style.position = static_cast<ui::StatusBarStyle::Position>(ds::Get(S::StatusBar));
    if (style.position == ui::StatusBarStyle::Position::Hidden) return;
    style.page_count = ds::Get(S::StatusPageCount) != 0;
    style.percent = ds::Get(S::StatusPercent) != 0;
    // 0 none, 1..3 thin / medium / thick (the style's thickness 0..2).
    const uint8_t bar = ds::Get(S::StatusProgress);
    style.progress = bar != 0;
    style.thickness = bar != 0 ? bar - 1 : 0;
    style.title = ds::Get(S::StatusTitle) != 0;
    style.battery = ds::Get(S::StatusBattery) != 0;
    style.clock = ds::Get(S::StatusClock) != 0;
    ui::ReadingStatus status;
    status.page = page;
    status.page_count = page_count;
    status.battery = s_battery_level;
    status.charging = s_battery_charging;
    clock_fields::DateTime now;
    if (style.clock && rtc_clock::Now(&now)) {
        // Read as the page is drawn: no update for the clock alone.
        status.hour = now.hour;
        status.minute = now.minute;
    }
    if (style.title && book_path != nullptr) {
        // Without the leading [author] / (label) parts (library.h).
        status.title = shelf::BookTitle(book_path);
    }
    ui::Canvas canvas(frame, epd_width(), epd_height());
    ui::DrawStatusBar(canvas, status, style);
}

// The battery reading or the clock's minute changed: redraw the bookshelf's header alone (not
// under the frontlight panel, which shows the battery itself; nor while a
// finger is down).
void UpdateShelfStatus() {
    if ((s_mode != Mode::Shelf && s_mode != Mode::Home && s_mode != Mode::Books) || s_light.IsOpen() ||
        s_shelf_menu.IsOpen()) {
        return;
    }
    ui::Canvas canvas(epd_hl_get_framebuffer(MetalioEpd_Hl()), epd_width(), epd_height());
    s_shelf.SetBattery(s_battery_level, s_battery_charging);
    s_home.SetBattery(s_battery_level, s_battery_charging);
    s_books.SetBattery(s_battery_level, s_battery_charging);
    SetShelfClock();
    if (s_mode == Mode::Home) {
        s_home.DrawHeader(canvas);
    } else if (s_mode == Mode::Books) {
        s_books.DrawHeader(canvas);
    } else {
        s_shelf.DrawHeader(canvas);
    }
    const ui::Rect r = s_shelf.HeaderRect(); // the same band on both screens
    viewer::ShowArea(r.x, r.y, r.w, r.h, viewer::Refresh::Gl16);
    ESP_LOGI(TAG, "bookshelf status: battery %d%%%s, clock %02d:%02d", s_battery_level,
             s_battery_charging ? " charging" : "", s_shelf_clock_minute < 0 ? 0 : s_shelf_clock_minute / 60,
             s_shelf_clock_minute < 0 ? 0 : s_shelf_clock_minute % 60);
}

// Back to the bookshelf, at the page with `book` (when given).
// The settings closed over a book (CloseSettings() back to reading): what
// they change on the bookshelves, the EPUB one and the home screen (their
// folders, the history's count, ...) is applied when the bookshelves are
// next entered, not while the book is read (its worker reads the card).
bool s_shelves_stale = false;
void ApplySettingsToShelves(); // (below, with CloseSettings())
void ApplyPendingShelfSettings() {
    if (!s_shelves_stale) return;
    s_shelves_stale = false;
    ESP_LOGI(TAG, "settings changed over a book: the bookshelves read again");
    ApplySettingsToShelves();
}

void EnterShelf(const std::string& book) {
    ApplyPendingShelfSettings();
    s_mode = Mode::Shelf;
    // The book's own folder: the bookshelf may be elsewhere (a book resumed
    // at a start or opened from the home screen never went through it).
    // A book outside the bookshelf's folder: the bookshelf as it was left.
    bool loaded = false;
    if (!book.empty()) {
        const std::string folder = shelf::folder_cover::FolderOf(book);
        const bool inside = folder == s_shelf.Root() || shelf::last_book::FolderContains(s_shelf.Root(), book);
        if (inside && folder != s_shelf.Dir()) {
            loaded = s_shelf.Load(folder);
            ESP_LOGI(TAG, "bookshelf: to the book's folder %s%s", folder.c_str(), loaded ? "" : " (cannot be listed)");
        }
    }
    if (!loaded && !s_shelf.Reload()) s_shelf.Load(s_shelf.Root()); // the folder may be gone
    if (!book.empty()) s_shelf.ShowEntry(book);
    ShowShelf(viewer::Refresh::Gc16, true);
}

// ---- Home screen (the books read lately, docs/home-ja.md) ----

// The history as the home screen shows it: at most the setting's count,
// books that are gone left out, each with its saved place. Read again only
// when it may have changed (docs/home-ja.md:
// it reads recent.txt and each book's progress file): a book opened (its
// place moves while it is read), one removed, the settings closed, the card
// back from the PC, the start. MarkHomeStale() says so.
bool s_home_stale = true;
int s_home_load_ms = 0; // the last reading's time (for the log; 0 when nothing was read)

void MarkHomeStale() {
    s_home_stale = true;
}

void LoadHome(shelf::HomeView::WhenGone gone = shelf::HomeView::WhenGone::Newest) {
    s_home_load_ms = 0;
    if (!s_home_stale) return;
    const int64_t t0 = esp_timer_get_time();
    s_home_stale = false;
    std::vector<shelf::recent_books::Entry> entries = shelf::recent_books::Load();
    const int max = ds::RecentBooksMax();
    if (static_cast<int>(entries.size()) > max) entries.resize(static_cast<size_t>(max));
    std::vector<shelf::HomeView::Book> books;
    // The EPUBs' places (one read of their file) and titles (the index; a
    // book not in it is read now, once).
    std::vector<std::pair<std::string, epub::Position>> places;
    bool places_read = false;
    for (const shelf::recent_books::Entry& e : entries) {
        shelf::HomeView::Book b;
        b.path = e.path;
        b.when = e.when;
        if (e.kind == shelf::recent_books::Kind::Epub) {
            b.epub = true;
            if (!places_read) {
                shelf::epub_index::Load(shelf::epub_books::IndexFile());
                places = epub::PositionFile(epub_view::PositionsFile()).LoadAll();
                places_read = true;
            }
            shelf::epub_books::TitleOf(e.path, &b.title, &b.author);
            for (const auto& pl : places) {
                if (pl.first != e.path) continue;
                b.permille = pl.second.permille >= 0 ? pl.second.permille : 0;
                b.chapter = pl.second.chapter;
                b.chapter_count = pl.second.chapter_count;
                break;
            }
        } else {
            int page = 0, count = 0;
            if (viewer::ReaderReadProgress(e.path.c_str(), &page, &count)) {
                b.page = page;
                b.page_count = count;
            }
        }
        books.push_back(b);
    }
    if (places_read) shelf::epub_index::SaveIfChanged(shelf::epub_books::IndexFile());
    s_home.SetRoot(s_shelf.Root(), std::string(METALIO_SD_MOUNT_POINT) + ds::EpubShelfFolder());
    s_home.SetBooksButton(s_books_present);
    s_home.SetBooks(std::move(books), gone);
    s_history_books = static_cast<int>(s_home.Books().size());
    // The large covers of the books no longer in it go, when idle.
    shelf::thumb_worker::RequestCoverPrune(s_home.Paths());
    s_home_load_ms = static_cast<int>((esp_timer_get_time() - t0) / 1000);
    ESP_LOGI(TAG, "home: history read (%d books, %d ms)", s_history_books, s_home_load_ms);
}

// The history changed (a book opened, one removed, all cleared, the count
// lowered, the card changed): read again when the home screen is needed.
void HistoryChanged() {
    MarkHomeStale();
    s_shelf.InvalidatePrepared(); // the bookmark may have moved
}

// ", from input N ms": the time from the last input to now (an update just
// ended), when within 5 s; "" otherwise (docs/home-ja.md).
std::string InputNote() {
    const int64_t now = esp_timer_get_time();
    if (s_input_us <= 0 || now - s_input_us >= 5000 * 1000) return {};
    char text[40];
    std::snprintf(text, sizeof(text), ", from input %d ms", static_cast<int>((now - s_input_us) / 1000));
    return text;
}

// The pictures' times of the last home screen drawing, for the log lines.
std::string HomeDrawNote() {
    const shelf::HomeView::DrawStats& st = s_home.LastStats();
    char text[160];
    std::snprintf(text, sizeof(text),
                  "history %d ms, small covers %d made (read %d + shrink %d ms) %d kept, large cover %s %d ms, draw %d ms",
                  s_home_load_ms, st.thumbs_read, st.thumb_ms, st.shrink_ms, st.thumbs_kept,
                  st.cover_kept ? "kept" : "read", st.cover_ms, st.total_ms);
    return text;
}

int64_t s_home_drawn_us = 0;
int s_home_thumbs_made = 0;
int s_home_covers_made = 0;

// After the home screen went on the panel: the thumbnail worker follows it
// (the page's thumbnails, every book's large cover).
void HomeShown() {
    s_home_drawn_us = esp_timer_get_time();
    s_input_us = 0; // (counted once)
    s_home_thumbs_made = 0;
    s_home_covers_made = 0;
    shelf::thumb_worker::SetWanted(s_home.WantedThumbs(), s_home.Paths());
}

void ShowHomeScreen(viewer::Refresh refresh) {
    s_mode = Mode::Home;
    if (s_home_pictures_stale) {
        s_home.ForgetPictures();
        s_home_pictures_stale = false;
    }
    ui::Canvas canvas(epd_hl_get_framebuffer(MetalioEpd_Hl()), epd_width(), epd_height());
    s_home.SetBattery(s_battery_level, s_battery_charging);
    s_home.SetBooksButton(s_books_present);
    SetShelfClock();
    s_home.Draw(canvas);
    s_shelf_menu.Draw(canvas); // when it is open
    int update_ms = 0;
    viewer::ShowFrame(nullptr, &update_ms, refresh, viewer::WaveformSet::Trimmed);
    ESP_LOGI(TAG, "home shown (%s %d ms, %d books, page %d/%d%s | %s)", viewer::RefreshName(refresh), update_ms,
             static_cast<int>(s_home.Books().size()), s_home.Page() + 1, s_home.PageCount(), InputNote().c_str(),
             HomeDrawNote().c_str());
    HomeShown();
}

// The top frame and the covers again (a book selected, a page turned, a
// picture made), one area update below the header.
// `sections`: HomeView::kTop and / or kBottom; the area updated is the band
// from the first to the last of them. Returns the update's time.
// The short waveforms (as the bookshelf and "home shown"; 2026-11-29, 20.
// H1: the standard ones had come with the area update's default only).
// `turned`: after Turn(): the page drawn ahead when there is one.
int ShowHomeBody(viewer::Refresh refresh, int sections = shelf::HomeView::kTop | shelf::HomeView::kBottom,
                 bool turned = false) {
    uint8_t* frame = epd_hl_get_framebuffer(MetalioEpd_Hl());
    ui::Canvas canvas(frame, epd_width(), epd_height());
    int draw_ms = 0;
    const bool ahead = turned && s_home.TakePrepared(frame);
    if (ahead) {
        draw_ms = s_home.LastAhead().copy_ms;
    } else {
        if ((sections & shelf::HomeView::kTop) != 0) {
            s_home.DrawTop(canvas);
            draw_ms += s_home.LastStats().total_ms;
        }
        if ((sections & shelf::HomeView::kBottom) != 0) {
            s_home.DrawBottom(canvas);
            draw_ms += s_home.LastStats().total_ms;
        }
    }
    const ui::Rect top = s_home.TopRect();
    const ui::Rect bottom = s_home.BottomRect();
    const int y0 = (sections & shelf::HomeView::kTop) != 0 ? top.y : bottom.y;
    const int y1 = (sections & shelf::HomeView::kBottom) != 0 ? bottom.y + bottom.h : top.y + top.h;
    int update_ms = 0;
    viewer::ShowArea(0, y0, epd_height(), y1 - y0, refresh, viewer::WaveformSet::Trimmed, &update_ms);
    // ahead: as the bookshelf's (no / ready / finished +N / unused; "-" not a turn).
    const shelf::HomeView::AheadStats& as = s_home.LastAhead();
    char ahead_text[48];
    if (!turned) {
        std::snprintf(ahead_text, sizeof(ahead_text), "-");
    } else if (as.ahead == shelf::HomeView::Ahead::None) {
        std::snprintf(ahead_text, sizeof(ahead_text), "no");
    } else if (!ahead) {
        std::snprintf(ahead_text, sizeof(ahead_text), "unused");
    } else if (as.ahead == shelf::HomeView::Ahead::Ready) {
        std::snprintf(ahead_text, sizeof(ahead_text), "ready");
    } else {
        std::snprintf(ahead_text, sizeof(ahead_text), "finished +%d (%d ms)", as.finished, as.finish_ms);
    }
    ESP_LOGI(TAG, "home body drawn (%s%s: draw %d ms, %s %d ms, ahead %s%s)",
             (sections & shelf::HomeView::kTop) ? "top" : "", (sections & shelf::HomeView::kBottom) ? " covers" : "",
             draw_ms, viewer::RefreshName(refresh), update_ms, ahead_text, turned ? InputNote().c_str() : "");
    return update_ms;
}

// The bookshelf as it was left (its folder and page; the top folder at first).
// The header's 本棚 button, and the role ホーム on the home screen
// (docs/home-ja.md). `refresh`: GC16 over a
// panel that just closed.
void ShowShelfFromHome(viewer::Refresh refresh = viewer::Refresh::Gl16) {
    s_mode = Mode::Shelf;
    if (!s_shelf.Reload()) s_shelf.Load(s_shelf.Root());
    ShowShelf(refresh, true);
}

// "本棚で見る": the bookshelf at the book's page in its folder (the top folder
// when the book is not under the bookshelf's folder).
void ShowBookInShelf(const std::string& book) {
    s_mode = Mode::Shelf;
    const std::string folder = shelf::folder_cover::FolderOf(book);
    const bool inside = folder == s_shelf.Root() || shelf::last_book::FolderContains(s_shelf.Root(), book);
    if (!inside || !s_shelf.Load(folder)) s_shelf.Load(s_shelf.Root());
    s_shelf.ShowEntry(book);
    ShowShelf(viewer::Refresh::Gl16, true);
    ESP_LOGI(TAG, "home: %s shown in the bookshelf", book.c_str());
}

void OpenBook(const std::string& path);
void OpenEpub(const std::string& path, bool from_home = false); // (the EPUB section below)
void OpenLight();                       // the frontlight panel (below)
void ShowHome(viewer::Refresh refresh, bool arrive = true); // role ホーム (below)

// ---- The EPUB bookshelf "書籍" (docs/epub-ja.md) ------
//
// A list, a book a row (epub_shelf_view.h). The titles and authors come
// from the index (shelf/epub_index.h), which the thumbnail task fills for
// the books of the page shown (it opens each new or changed book once),
// with their thumbnails; the shelf draws the rows again when they come.
// The progress from the places read (one read of epub_positions.txt when
// the screen is entered). Taps, swipes, the page dots and their slider as
// the comics' bookshelf; the header's house to the home screen, its
// bookshelf icon to the comics.
ui::PageSlider s_books_slider;
int64_t s_books_slider_drawn_us = 0;
bool s_books_slider_stale = false;
std::vector<std::pair<std::string, epub::Position>> s_epub_places; // newest first
int64_t s_books_drawn_us = 0;
int s_books_made = 0; // index lines and thumbnails made since the rows were last drawn

std::string EpubRootPath() {
    return std::string(METALIO_SD_MOUNT_POINT) + ds::EpubShelfFolder();
}

void CheckBooksPresent() {
    const int64_t t0 = esp_timer_get_time();
    s_books_present = shelf::HasEpubBooks(EpubRootPath());
    s_home.SetBooksButton(s_books_present);
    ESP_LOGI(TAG, "EPUB bookshelf %s: %s (%d ms)", EpubRootPath().c_str(),
             s_books_present ? "has EPUBs" : "no EPUB (left out of the role ホーム)",
             static_cast<int>((esp_timer_get_time() - t0) / 1000));
}

bool BooksInfo(const std::string& book, shelf::EpubShelfView::BookInfo* info) {
    struct stat st;
    if (stat(book.c_str(), &st) != 0) return false;
    shelf::epub_index::Info i;
    if (!shelf::epub_index::Find(book, static_cast<int64_t>(st.st_size), static_cast<int64_t>(st.st_mtime), &i)) {
        return false;
    }
    info->known = true;
    info->title = i.title;
    info->author = i.author;
    info->cover = i.cover;
    return true;
}

bool BooksProgress(const std::string& book, int* permille) {
    for (const auto& pl : s_epub_places) {
        if (pl.first == book) {
            *permille = pl.second.permille >= 0 ? pl.second.permille : 0;
            return true;
        }
    }
    return false;
}

// After the EPUB bookshelf went on the panel: the thumbnail task follows it
// (the page's books: their index lines, then their thumbnails).
void BooksShown(bool new_page) {
    s_books_drawn_us = esp_timer_get_time();
    s_books_made = 0;
    if (new_page) shelf::thumb_worker::SetWanted(s_books.WantedBooks());
}

void DrawBooks(ui::Canvas& canvas) {
    s_books.SetHomeButton(s_history_books > 0);
    s_books.SetLastBook(shelf::recent_books::NewestOf(shelf::recent_books::Kind::Epub));
    s_books.SetBattery(s_battery_level, s_battery_charging);
    SetShelfClock();
    s_books.Draw(canvas);
}

void ShowBooks(viewer::Refresh refresh, bool new_page) {
    ui::Canvas canvas(epd_hl_get_framebuffer(MetalioEpd_Hl()), epd_width(), epd_height());
    DrawBooks(canvas);
    if (s_books_slider.IsOpen()) s_books_slider.Draw(canvas);
    int update_ms = 0;
    viewer::ShowFrame(nullptr, &update_ms, refresh, viewer::WaveformSet::Trimmed);
    const shelf::EpubShelfView::DrawStats& st = s_books.LastStats();
    ESP_LOGI(TAG, "EPUB bookshelf shown (%s %d ms, page %d/%d | draw %d ms, small covers %d made %d kept)",
             viewer::RefreshName(refresh), update_ms, s_books.Page() + 1, s_books.PageCount(), st.total_ms,
             st.pictures_made, st.pictures_kept);
    BooksShown(new_page);
}

// To the EPUB bookshelf as it was left (its folder and page), at `book`'s
// page when given (a book closed, "本棚で見る").
void EnterBooks(viewer::Refresh refresh, const std::string& book = {}) {
    ApplyPendingShelfSettings();
    const int64_t t0 = esp_timer_get_time();
    s_mode = Mode::Books;
    s_shelf_slider.Close();
    s_shelf_menu.Close();
    shelf::epub_index::Load(shelf::epub_books::IndexFile());
    s_epub_places = epub::PositionFile(epub_view::PositionsFile()).LoadAll();
    const std::string root = EpubRootPath();
    if (s_books.Root() != root) {
        s_books.SetRoot(root);
        s_books.ForgetCounts();
        s_books.Load(root);
    }
    if (!book.empty()) {
        const std::string folder = shelf::folder_cover::FolderOf(book);
        const bool inside = folder == root || shelf::last_book::FolderContains(root, book);
        if (inside && folder != s_books.Dir()) s_books.Load(folder);
        if (!inside) s_books.Load(root);
        if (inside && folder == s_books.Dir() && !s_books.Reload()) s_books.Load(root);
        s_books.ShowEntry(book);
    } else if (!s_books.Reload()) {
        s_books.Load(root);
    }
    ESP_LOGI(TAG, "EPUB bookshelf entered: index %d lines, %d places read (%d ms)", shelf::epub_index::Count(),
             static_cast<int>(s_epub_places.size()), static_cast<int>((esp_timer_get_time() - t0) / 1000));
    ShowBooks(refresh, true);
}

std::string BooksSliderCaption(int page) {
    return s_books.FirstName(page);
}

void ShowBooksSlider(viewer::Refresh refresh) {
    ui::Canvas canvas(epd_hl_get_framebuffer(MetalioEpd_Hl()), epd_width(), epd_height());
    s_books_slider.Draw(canvas);
    const ui::Rect r = s_books_slider.PanelRect();
    viewer::ShowArea(r.x, r.y, r.w, r.h, refresh);
    s_books_slider_drawn_us = esp_timer_get_time();
    s_books_slider_stale = false;
}

void OpenBooksSlider() {
    s_books_slider.SetFirstOnLeft(true);
    s_books_slider.SetCaption(BooksSliderCaption);
    s_books_slider.Open(s_books.Page(), s_books.PageCount());
    ShowBooksSlider(viewer::Refresh::Gl16);
    ESP_LOGI(TAG, "EPUB bookshelf slider open at %d/%d", s_books.Page() + 1, s_books.PageCount());
}

void BooksSliderClosed() {
    const ui::Rect band = s_books_slider.PanelRect();
    s_books_slider.Close();
    ui::Canvas canvas(epd_hl_get_framebuffer(MetalioEpd_Hl()), epd_width(), epd_height());
    DrawBooks(canvas);
    viewer::ShowArea(band.x, band.y, band.w, band.h, viewer::Refresh::Gc16); // no ghost of it left
    ESP_LOGI(TAG, "EPUB bookshelf slider closed");
}

void CloseBooksSlider() {
    if (s_books_slider.IsOpen()) BooksSliderClosed();
}

void HandleBooksSliderAction(ui::PageSlider::Action action) {
    using Action = ui::PageSlider::Action;
    switch (action) {
        case Action::None:
        case Action::Button:
            return;
        case Action::Moved:
            s_books_slider_stale = true; // drawn by the loop, spaced out
            return;
        case Action::Jump:
            ESP_LOGI(TAG, "EPUB bookshelf slider: page %d", s_books_slider.Target() + 1);
            if (s_books.GoToPage(s_books_slider.Target())) {
                ShowBooks(viewer::Refresh::Gl16, true);
            } else {
                ShowBooksSlider(viewer::Refresh::Gl16);
            }
            return;
        case Action::Settled:
            ShowBooksSlider(viewer::Refresh::Gl16);
            return;
        case Action::Close:
            BooksSliderClosed();
            return;
    }
}

void BooksTurn(int delta) {
    if (!s_books.Turn(delta)) return;
    if (s_books_slider.IsOpen()) s_books_slider.SetShown(s_books.Page());
    ShowBooks(viewer::Refresh::Gl16, true);
}

void BooksTap(int x, int y) {
    const shelf::EpubShelfView::Hit hit = s_books.HitTest(x, y);
    switch (hit.kind) {
        case shelf::EpubShelfView::HitKind::None:
            return;
        case shelf::EpubShelfView::HitKind::Up:
            if (s_books.Up()) ShowBooks(viewer::Refresh::Gl16, true);
            return;
        case shelf::EpubShelfView::HitKind::Folder:
            if (s_books.Load(hit.path)) ShowBooks(viewer::Refresh::Gl16, true);
            return;
        case shelf::EpubShelfView::HitKind::Book:
            OpenEpub(hit.path);
            return;
        case shelf::EpubShelfView::HitKind::Pages:
            OpenBooksSlider();
            return;
        case shelf::EpubShelfView::HitKind::Home:
            ShowHome(viewer::Refresh::Gl16);
            return;
        case shelf::EpubShelfView::HitKind::Comics:
            ShowShelfFromHome(viewer::Refresh::Gl16);
            return;
    }
}

void HandleBooksStroke(const ui::Gesture& g) {
    // Vertical swipes turn this list's pages (books_stroke.h).
    const bool slider_open = s_books_slider.IsOpen();
    const bool on_band = slider_open && s_books_slider.PanelRect().Contains(g.start_x, g.start_y);
    switch (shelf::ClassifyBooksStroke(g, slider_open, s_books_slider.Dragging(), on_band)) {
        case shelf::BooksStroke::None:
            return;
        case shelf::BooksStroke::Light:
            if (slider_open) CloseBooksSlider();
            OpenLight();
            return;
        case shelf::BooksStroke::Tap:
            BooksTap(g.start_x, g.start_y);
            return;
        case shelf::BooksStroke::Next:
            BooksTurn(+1);
            return;
        case shelf::BooksStroke::Prev:
            BooksTurn(-1);
            return;
        case shelf::BooksStroke::Slider:
            HandleBooksSliderAction(s_books_slider.TouchUp(g.end_x, g.end_y, g.kind == ui::GestureKind::SwipeDown));
            return;
    }
}

void HomeTap(int x, int y) {
    // The selected cover in the bottom frame opens too (TapTarget()).
    const shelf::HomeView::Hit hit = s_home.TapTarget(x, y);
    switch (hit.kind) {
        case shelf::HomeView::HitKind::None:
            return;
        case shelf::HomeView::HitKind::Shelf:
            ShowShelfFromHome();
            return;
        case shelf::HomeView::HitKind::Books:
            EnterBooks(viewer::Refresh::Gl16);
            return;
        case shelf::HomeView::HitKind::Open:
            if (const shelf::HomeView::Book* b = s_home.SelectedBook()) {
                if (b->epub) {
                    OpenEpub(b->path, true);
                } else {
                    OpenBook(b->path);
                }
            }
            return;
        case shelf::HomeView::HitKind::ShowInShelf:
            if (const shelf::HomeView::Book* b = s_home.SelectedBook()) {
                if (b->epub) {
                    EnterBooks(viewer::Refresh::Gl16, b->path);
                } else {
                    ShowBookInShelf(b->path);
                }
            }
            return;
        case shelf::HomeView::HitKind::Book: {
            // Selects only: the top frame shows it.
            // Drawn: the top frame and the two covers whose frame changes
            // (from the kept pictures, F2 / F3); one area update over them.
            const int before = s_home.Selected();
            if (!s_home.Select(hit.index)) return;
            const int64_t t0 = esp_timer_get_time();
            ui::Canvas canvas(epd_hl_get_framebuffer(MetalioEpd_Hl()), epd_width(), epd_height());
            s_home.DrawTop(canvas);
            const std::string top_note = HomeDrawNote();
            s_home.DrawCell(canvas, before);
            s_home.DrawCell(canvas, hit.index);
            const int draw_ms = static_cast<int>((esp_timer_get_time() - t0) / 1000);
            const ui::Rect top = s_home.TopRect();
            const ui::Rect a = s_home.CellArea(before);
            const ui::Rect b = s_home.CellArea(hit.index);
            const int y1 = std::max(top.y + top.h, std::max(a.y + a.h, b.y + b.h));
            int update_ms = 0;
            viewer::ShowArea(0, top.y, epd_height(), y1 - top.y, viewer::Refresh::Gl16,
                             viewer::WaveformSet::Trimmed, &update_ms); // (20. H1)
            ESP_LOGI(TAG, "home: selected %d (%s) | draw %d ms (top: %s), GL16 %d ms", hit.index + 1,
                     s_home.SelectedBook()->path.c_str(), draw_ms, top_note.c_str(), update_ms);
            return;
        }
    }
}

// A page of covers (swipes, the page keys): its first book selected.
void HomeTurn(int delta) {
    if (!s_home.Turn(delta)) return;
    ESP_LOGI(TAG, "home: page %d/%d", s_home.Page() + 1, s_home.PageCount());
    ShowHomeBody(viewer::Refresh::Gl16, shelf::HomeView::kTop | shelf::HomeView::kBottom, true);
    HomeShown();
}

void HandleHomeStroke(const ui::Gesture& g) {
    if (g.kind == ui::GestureKind::SwipeDown && g.from_top_edge) {
        OpenLight();
    } else if (g.kind == ui::GestureKind::Tap) {
        HomeTap(g.start_x, g.start_y);
    } else if (g.kind == ui::GestureKind::SwipeLeft) {
        HomeTurn(+1); // as the bookshelf: page 1 on the left
    } else if (g.kind == ui::GestureKind::SwipeRight) {
        HomeTurn(-1);
    }
}

void OpenBook(const std::string& path) {
    // A wait begins (the thumbnail task, the archive, the first page): the
    // rails the tap switched on go off first (panel_power.h).
    PanelPower_Off();
    shelf::thumb_worker::Pause(); // the card and the CPU go to reading
    s_shelf.DropPrepared(); // the pages drawn ahead: their PSRAM back to the reader
    s_home.DropPrepared();  // (the home screen's too; its pictures go after the opening)
    ESP_LOGI(TAG, "opening %s", path.c_str());
    if (viewer::ReaderOpen(path.c_str())) {
        s_mode = Mode::Reading;
        // The history (recent.txt): its top is the bookmark; the large cover
        // is made once the reading is over (the worker is paused meanwhile).
        shelf::last_book::Record(path, OpenedStamp(), ds::RecentBooksMax());
        shelf::thumb_worker::RequestCover(path);
        HistoryChanged();
        s_history_books = std::max(s_history_books, 1); // (the house on the bookshelf)
        s_home.ForgetPictures(); // the reader's PSRAM; made again at the next home screen
        return;
    }
    ESP_LOGW(TAG, "could not open %s", path.c_str());
    // (When this close fails too, the book stays open under the bookshelf;
    // the next OpenBook() closes it first, or fails again.)
    viewer::ReaderClose();
    EnterShelf(path);
}

bool ComposeEpubUnder(); // the EPUB screen under the frontlight panel (below)
bool CloseEpubOverlays(); // the EPUB reader's panels (below)
void LeaveEpub(); // the EPUB screens left, the book closed (below)

// The caller closes the image quality panel first. `to_home`: the home
// screen after it (role ホーム), else the bookshelf's page with the book.
void CloseBook(bool to_home = false) {
    const std::string path = viewer::ReaderBookPath();
    if (!viewer::ReaderClose()) {
        // The page worker is still inside the book (comic_reader.h): the
        // book stays open and on screen; closing can be asked for again.
        ESP_LOGW(TAG, "book not closed; still reading it");
        viewer::ReaderSetOverlay(nullptr); // the callers closed the slider
        viewer::ReaderRedraw();
        return;
    }
    ESP_LOGI(TAG, "book closed%s", to_home ? ": home" : "");
    if (to_home) {
        ShowHome(viewer::Refresh::Gc16);
    } else {
        EnterShelf(path);
    }
}

void ShowUsbScreen(); // the USB screen (below)

void RedrawEpub(viewer::Refresh refresh); // (below)

void RedrawCurrent() {
    if (s_mode == Mode::Epub) {
        RedrawEpub(viewer::Refresh::Gc16);
    } else if (s_mode == Mode::Reading) {
        viewer::ReaderRedraw();
    } else if (s_mode == Mode::Shelf) {
        ShowShelf(viewer::Refresh::Gc16, false);
    } else if (s_mode == Mode::Home) {
        ShowHomeScreen(viewer::Refresh::Gc16);
    } else if (s_mode == Mode::Books) {
        ShowBooks(viewer::Refresh::Gc16, false);
    } else {
        ShowUsbScreen();
    }
}

// ---- Bookshelf page slider -------------------------------------------------
//
// As the reader's (page 1 on the left here, as the page dots; the page's
// first name next to the number): the number and knob follow the finger
// with DU, the jump comes when it lifts and the slider stays; a tap outside
// it (no book opens) or a swipe down on it closes it.

std::string ShelfSliderCaption(int page) {
    return s_shelf.FirstName(page);
}

void ShowShelfSlider(viewer::Refresh refresh) {
    ui::Canvas canvas(epd_hl_get_framebuffer(MetalioEpd_Hl()), epd_width(), epd_height());
    s_shelf_slider.Draw(canvas);
    const ui::Rect r = s_shelf_slider.PanelRect();
    viewer::ShowArea(r.x, r.y, r.w, r.h, refresh);
    s_shelf_slider_drawn_us = esp_timer_get_time();
    s_shelf_slider_stale = false;
}

void OpenShelfSlider() {
    s_shelf_slider.SetFirstOnLeft(true);
    s_shelf_slider.SetCaption(ShelfSliderCaption);
    s_shelf_slider.Open(s_shelf.Page(), s_shelf.PageCount());
    ShowShelfSlider(viewer::Refresh::Gl16);
    ESP_LOGI(TAG, "bookshelf slider open at %d/%d", s_shelf.Page() + 1, s_shelf.PageCount());
}

// The bookshelf back under the slider's band (its last row and the dots).
void ShelfSliderClosed() {
    const ui::Rect band = s_shelf_slider.PanelRect();
    s_shelf_slider.Close();
    ui::Canvas canvas(epd_hl_get_framebuffer(MetalioEpd_Hl()), epd_width(), epd_height());
    s_shelf.Draw(canvas);
    viewer::ShowArea(band.x, band.y, band.w, band.h, viewer::Refresh::Gc16); // no ghost of it left
    ESP_LOGI(TAG, "bookshelf slider closed");
}

void CloseShelfSlider() {
    if (s_shelf_slider.IsOpen()) ShelfSliderClosed();
}

void HandleShelfSliderAction(ui::PageSlider::Action action) {
    using Action = ui::PageSlider::Action;
    switch (action) {
        case Action::None:
            return;
        case Action::Moved:
            s_shelf_slider_stale = true; // drawn by the loop, spaced out
            return;
        case Action::Jump:
            ESP_LOGI(TAG, "bookshelf slider: page %d", s_shelf_slider.Target() + 1);
            if (s_shelf.GoToPage(s_shelf_slider.Target())) {
                ShowShelf(viewer::Refresh::Gl16, true); // the slider drawn with it
            } else {
                ShowShelfSlider(viewer::Refresh::Gl16);
            }
            return;
        case Action::Settled:
            ShowShelfSlider(viewer::Refresh::Gl16);
            return;
        case Action::Close:
            ShelfSliderClosed();
            return;
        case Action::Button:  // no button on this slider
            return;
    }
}

// Bookshelf navigation, then the panel update (an open slider follows).
void ShelfTurn(int delta) {
    if (!s_shelf.Turn(delta)) return;
    if (s_shelf_slider.IsOpen()) s_shelf_slider.SetShown(s_shelf.Page());
    ShowShelf(viewer::Refresh::Gl16, true);
}

void ShelfUp() {
    if (s_shelf.Up()) ShowShelf(viewer::Refresh::Gl16, true);
}

void ShelfTap(int x, int y) {
    const shelf::ShelfView::Hit hit = s_shelf.HitTest(x, y);
    switch (hit.kind) {
        case shelf::ShelfView::HitKind::None:
            return;
        case shelf::ShelfView::HitKind::Up:
            ShelfUp();
            return;
        case shelf::ShelfView::HitKind::Folder:
            if (s_shelf.Load(hit.path)) ShowShelf(viewer::Refresh::Gl16, true);
            return;
        case shelf::ShelfView::HitKind::Book:
            OpenBook(hit.path);
            return;
        case shelf::ShelfView::HitKind::Pages:
            OpenShelfSlider();
            return;
        case shelf::ShelfView::HitKind::Epub:
            EnterBooks(viewer::Refresh::Gl16); // the header's books icon (stage E4)
            return;
        case shelf::ShelfView::HitKind::Home:
            LoadHome();
            s_home.SelectNewest(); // coming to the screen: the book read last
            if (!s_home.Empty()) ShowHomeScreen(viewer::Refresh::Gl16);
            return;
    }
}

// Called every loop on the bookshelf: show new thumbnails (spaced out
// while more are coming), pick other folder covers where one failed.
void PollThumbs() {
    static int64_t next_cover_check = 0;
    if (s_mode == Mode::Books && !s_light.IsOpen()) {
        // Index lines and thumbnails of the page's books: the rows again, spaced out.
        s_books_made += shelf::thumb_worker::TakeIndexed() + shelf::thumb_worker::TakeMade();
        if (s_books_made == 0) return;
        const int64_t now = esp_timer_get_time();
        if (now - s_books_drawn_us < kThumbRedrawUs && shelf::thumb_worker::Busy()) return;
        const int64_t t0 = esp_timer_get_time();
        shelf::epub_index::SaveIfChanged(shelf::epub_books::IndexFile());
        const bool changed = s_books.Refresh();
        ESP_LOGI(TAG, "EPUB bookshelf: %d index line(s) / thumbnail(s): %s (index written, rows asked: %d ms)",
                 s_books_made, changed ? "drawn again" : "nothing shown changed",
                 static_cast<int>((esp_timer_get_time() - t0) / 1000));
        s_books_made = 0;
        s_books_drawn_us = now;
        if (changed) ShowBooks(viewer::Refresh::Gl16, false);
        return;
    }
    // Not under the frontlight panel or the book menu: the redraw would wipe it.
    if (s_mode == Mode::Home && !s_light.IsOpen() && !s_shelf_menu.IsOpen()) {
        // Thumbnails (the covers below, the top one while it has no large
        // cover) and large covers: the body again, spaced out.
        const int made = shelf::thumb_worker::TakeMade();
        const int covers = shelf::thumb_worker::TakeCoversMade();
        if (made + covers > 0) s_home.InvalidatePrepared(); // (the pages drawn ahead may show them)
        s_home_thumbs_made += made;
        s_home_covers_made += covers;
        if (s_home_thumbs_made + s_home_covers_made == 0) return;
        const int64_t now = esp_timer_get_time();
        if (now - s_home_drawn_us < kThumbRedrawUs && shelf::thumb_worker::Busy()) return;
        // Only what the screen shows changes (F5): the page's covers that
        // had no thumbnail, the selected book's large cover; a cover of a
        // book not selected changes nothing on the screen.
        const int changed = s_home.RefreshPictures();
        ESP_LOGI(TAG, "home: %d new thumbnail(s), %d large cover(s): %s", s_home_thumbs_made, s_home_covers_made,
                 changed == 0 ? "nothing shown changed" : "drawn again");
        s_home_thumbs_made = 0;
        s_home_covers_made = 0;
        s_home_drawn_us = now;
        if (changed != 0) ShowHomeBody(viewer::Refresh::Gl16, changed);
        return;
    }
    if (s_mode != Mode::Shelf || s_light.IsOpen() || s_shelf_menu.IsOpen()) return;
    const int64_t now = esp_timer_get_time();
    if (now >= next_cover_check) {
        next_cover_check = now + kCoverCheckUs;
        if (s_shelf.RefreshCovers()) shelf::thumb_worker::SetWanted(s_shelf.WantedThumbs());
    }
    const int made = shelf::thumb_worker::TakeMade();
    if (made > 0) s_shelf.InvalidatePrepared(); // (they may show a cover that came now)
    s_thumbs_made += made;
    if (s_thumbs_made == 0) return;
    if (now - s_shelf_drawn_us < kThumbRedrawUs && shelf::thumb_worker::Busy()) return;
    ESP_LOGI(TAG, "bookshelf: %d new thumbnail(s)", s_thumbs_made);
    ShowShelf(viewer::Refresh::Gl16, false);
}

// A key edge the bookshelf's drawing ahead took to see that a key moved
// (PollShelfPrep()): the main loop takes it first (TakeKeyEdge()). An edge
// only says "look at the keys"; the loop reads their states itself.
bool s_key_edge_seen = false;

bool TakeKeyEdge() {
    if (s_key_edge_seen) {
        s_key_edge_seen = false;
        return true;
    }
    return MetalioKeys_TakeEdge();
}

bool BezelTapPending(); // a single bezel tap waiting for its second one (below)

// How long one loop may draw ahead (docs/shelf-ja.md):
// steps follow each other until this, nothing else to do, or an input.
constexpr int64_t kPrepBurstUs = 100 * 1000;

// The bookshelf's pages around the shown one, drawn ahead while it waits
// (docs/shelf-ja.md): short steps (one tile's data
// or one tile's drawing, a thumbnail read from the card at most), in this
// task, so never during a panel update (ShowFrame() / ShowArea() run here
// too). While nothing waits, steps follow each other within the loop, up to
// kPrepBurstUs (one step a loop left about 16 ms of the loop's wait between
// steps: 300 ms of a page's 470); between them it looks for an input and
// stops at once: a finger (the touch interrupt's count), a key's edge, the
// power key's click. Then the loop goes on as before (its wait, the touch
// and keys read, the other work). One step a loop as before while a key is
// held (its long press), a bezel tap waits for its second one, or the
// rails are on (switched off on time). Not while a finger is down, nor
// under the panels and the menu (Draw() is not called under them), nor
// while the thumbnail task makes the page's own thumbnails (its card reads
// come first) or a redraw for new ones is due. Freed off the bookshelf.
// Steps of `step` (a view's PrepareStep()) until it has none, kPrepBurstUs,
// or an input (shared by the bookshelf and the home screen).
template <typename Step>
void RunPrepBurst(bool key_held, Step&& step) {
    if (s_key_edge_seen) return; // the loop looks at the keys first
    const bool one_step = key_held || BezelTapPending() || PanelPower_IsOn();
    const int64_t t0 = esp_timer_get_time();
    const uint32_t irqs = metalio_touch_stats().irqs;
    while (step()) {
        if (one_step || esp_timer_get_time() - t0 >= kPrepBurstUs) return;
        if (metalio_touch_stats().irqs != irqs) return; // a finger: the loop reads it
        if (MetalioKeys_HasPowerClick()) return;
        if (MetalioKeys_TakeEdge()) {
            s_key_edge_seen = true; // (kept for the loop)
            return;
        }
    }
}

void PollShelfPrep(bool touch_down, bool key_held) {
    if (s_mode != Mode::Shelf) {
        s_shelf.DropPrepared();
        return;
    }
    if (touch_down || s_light.IsOpen() || s_shelf_menu.IsOpen() || s_shelf_slider.Dragging()) return;
    if (s_thumbs_made > 0) return; // the page is drawn again soon: ahead after it
    if (s_shelf.MissingThumbs() > 0 && shelf::thumb_worker::Busy()) return;
    RunPrepBurst(key_held, [] { return s_shelf.PrepareStep(); });
}

// The home screen's next and previous pages, drawn ahead as the
// bookshelf's (docs/home-ja.md; the same gates and
// bursts). Not while the page's own pictures are being made (the thumbnail
// task first) or their redraw is due. Freed off the home screen.
void PollHomePrep(bool touch_down, bool key_held) {
    if (s_mode != Mode::Home) {
        s_home.DropPrepared();
        return;
    }
    if (touch_down || s_light.IsOpen() || s_shelf_menu.IsOpen()) return;
    if (s_home_thumbs_made + s_home_covers_made > 0) return; // a redraw is due: ahead after it
    if (s_home.MissingPictures() > 0 && shelf::thumb_worker::Busy()) return;
    RunPrepBurst(key_held, [] { return s_home.PrepareStep(); });
}

// USB disk mode: requested by a long BOOT press; left when the vendor
// worker reports the gadget off again (or failed to start).
int s_usb_hint = -1;

// The USB screen (ui/usb_screen, docs/ui-ja.md): the status
// shown, and when a start that failed goes back to the bookshelf (its
// reason stays readable a moment first).
ui::UsbStatus s_usb_status = ui::UsbStatus::Preparing;
int64_t s_usb_leave_us = 0;
constexpr int64_t kUsbFailureShowUs = 4 * 1000 * 1000;
// A new status is shown once it has held this long (a cable going in
// flickers: reset, set-up). With the frame number read every 200 ms, a cable
// out shows about 0.8 s later, then the label's update (about 0.5 s).
ui::UsbStatus s_usb_seen = ui::UsbStatus::Preparing;
int64_t s_usb_seen_us = 0;
constexpr int64_t kUsbSettleUs = 600 * 1000;
// What the disk went through, logged once the serial port is back (it is
// the PC's USB while the disk is on; the card is the PC's too).
struct UsbLogEntry {
    int64_t us;
    uint8_t hint;
    uint8_t status;
    bool mounted;
    bool suspended; // logged only (unplugging does not suspend the bus here)
    bool frames;    // the frame number moving
};
constexpr int kUsbLogMax = 48;
UsbLogEntry s_usb_log[kUsbLogMax];
int s_usb_log_count = 0;
int s_usb_log_dropped = 0;
int64_t s_usb_log_start_us = 0;
int64_t s_usb_log_due_us = 0; // after the disk: when to log the list
constexpr int64_t kUsbLogDelayUs = 4 * 1000 * 1000;

// The link while the disk is on (docs/ui-ja.md).
// TinyUSB cannot tell here: its "unplugged" needs a VBUS session end, which
// this board's setup does not watch (self_powered false, no VBUS pin), and a
// cable pulled out does not even suspend the bus (tud_mounted() 1,
// tud_suspended() 0 throughout, seen on the device). So the main loop reads
// the USB controller's frame number (DSTS.SOFFN) while the disk is on: a PC
// that uses the bus sends a start of frame every 125 us, so it moves between
// two reads; still: no PC (cable out, PC asleep or gone). It followed every
// cable out and in on the device. The charger's VBUS status
// read 0 throughout, connected or not: not used.
struct UsbLink {
    bool frames_moving = false;
    uint32_t last_frame = 0xFFFFFFFFu;
    int64_t next_frame_us = 0;
};
UsbLink s_usb_link;
constexpr int64_t kUsbFrameEveryUs = 200 * 1000;

#if CONFIG_IDF_TARGET_ESP32S31
// The S31's USB OTG HS controller (TinyUSB's DWC2_HS_REG_BASE) and its
// device status register (DSTS, +0x808): frame number in bits 8..21.
constexpr uintptr_t kUsbDstsAddr = 0x20300000UL + 0x808;
uint32_t UsbFrameNumber() {
    return (*reinterpret_cast<volatile uint32_t*>(kUsbDstsAddr) >> 8) & 0x3FFFu;
}
#else
uint32_t UsbFrameNumber() {
    return 0;
}
#endif

// Called every loop while the USB screen is up; the controller is read only
// while the vendor worker has it on (its clock runs then).
void SampleUsbLink(int64_t now_us, bool gadget_active) {
    if (!gadget_active) {
        s_usb_link.frames_moving = false;
        s_usb_link.last_frame = 0xFFFFFFFFu;
    } else if (now_us >= s_usb_link.next_frame_us) {
        const uint32_t frame = UsbFrameNumber();
        s_usb_link.frames_moving = s_usb_link.last_frame != 0xFFFFFFFFu && frame != s_usb_link.last_frame;
        s_usb_link.last_frame = frame;
        s_usb_link.next_frame_us = now_us + kUsbFrameEveryUs;
    }
}

// The vendor worker's state as the screen says it; false for the states
// the screen does not show (off, idle). While the disk is on, the link
// (UsbLink above): connected when the PC has set the disk up and its frames
// come. The card's owner is left to the vendor worker as it is.
bool UsbStatusOf(UsbVirtualDisk::UiHint hint, ui::UsbStatus* status) {
    using H = UsbVirtualDisk::UiHint;
    using S = ui::UsbStatus;
    switch (hint) {
        case H::Switching:
        case H::Enabling: *status = S::Preparing; return true;
        case H::EnabledHost:
        case H::EnabledLocal:
            *status = tud_mounted() && s_usb_link.frames_moving ? S::Connected : S::Waiting;
            return true;
        case H::Disabling: *status = S::Stopping; return true;
        case H::HostBusy: *status = S::CardBusy; return true;
        case H::EnableFailed: *status = S::StartFailed; return true;
        case H::DisableFailed: *status = S::StopFailed; return true;
        case H::NoSdCard: *status = S::NoCard; return true;
        case H::FormatRequired: *status = S::FormatRequired; return true;
        default: return false;
    }
}

// The whole USB screen (GC16), the panel off after it. The way out from the
// key settings; the battery as it was read last (not redrawn while on).
void ShowUsbScreen() {
    if (!MetalioEpd_Ready()) return;
    ui::UsbScreenData data;
    data.battery = s_battery_level;
    data.charging = s_battery_charging;
    data.status = s_usb_status;
    const usb_exit_hint::Steps steps = usb_exit_hint::Build(static_cast<int>(kUsbHoldUs / 1000000));
    data.exit_first = steps.first;
    data.exit_second = steps.second;
    ui::Canvas canvas(epd_hl_get_framebuffer(MetalioEpd_Hl()), epd_width(), epd_height());
    ui::DrawUsbScreen(canvas, data);
    viewer::ShowFrame(nullptr, nullptr, viewer::Refresh::Gc16);
    PanelPower_Off(); // the USB screen stays as it is
}

void NoteUsbChange(int hint, ui::UsbStatus status) {
    if (s_usb_log_count >= kUsbLogMax) {
        ++s_usb_log_dropped;
        return;
    }
    s_usb_log[s_usb_log_count++] = {esp_timer_get_time(), static_cast<uint8_t>(hint), static_cast<uint8_t>(status),
                                    tud_mounted(), tud_suspended(), s_usb_link.frames_moving};
}

void LogUsbChanges() {
    ESP_LOGI(TAG, "USB disk: %d change(s) while on%s", s_usb_log_count, s_usb_log_dropped ? " (more dropped)" : "");
    for (int i = 0; i < s_usb_log_count; ++i) {
        const UsbLogEntry& e = s_usb_log[i];
        ESP_LOGI(TAG, "  +%5lld ms: %s | mounted=%d suspended=%d frames=%s -> %s",
                 static_cast<long long>((e.us - s_usb_log_start_us) / 1000),
                 UsbVirtualDisk::HintText(static_cast<UsbVirtualDisk::UiHint>(e.hint)), e.mounted ? 1 : 0,
                 e.suspended ? 1 : 0, e.frames ? "moving" : "still",
                 e.status < static_cast<uint8_t>(ui::UsbStatus::Count)
                     ? ui::UsbStatusLabel(static_cast<ui::UsbStatus>(e.status))
                     : "-");
    }
    s_usb_log_count = 0;
    s_usb_log_dropped = 0;
}

// Only the status label and its note (GL16 over their area).
void ShowUsbStatus(ui::UsbStatus status) {
    s_usb_status = status;
    if (!MetalioEpd_Ready()) return;
    ui::Canvas canvas(epd_hl_get_framebuffer(MetalioEpd_Hl()), epd_width(), epd_height());
    ui::DrawUsbStatus(canvas, status);
    const ui::Rect r = ui::UsbStatusRect();
    viewer::ShowArea(r.x, r.y, r.w, r.h, viewer::Refresh::Gl16);
    PanelPower_Off();
    ESP_LOGI(TAG, "USB screen: %s", ui::UsbStatusLabel(status));
}

void DropLightUnder(); // the frontlight panel's kept bookshelf (below)

// The internal RAM the USB disk's start needs in single pieces: the MSC
// storage object with its buffer (CONFIG_TINYUSB_MSC_BUFSIZE + a little,
// MALLOC_CAP_DMA; esp_tinyusb tinyusb_msc.c), the vendor worker's stack
// (12288) and the TinyUSB task's (4096). A start that fails for good until
// a restart is suspected to be a fragmented heap: the free
// total and the largest piece before the start, and again at a failure
// (a warning, so the diagnostic records keep both).
void LogUsbHeap(const char* when, bool failed) {
    const unsigned free_int = static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    const unsigned largest_int = static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    const unsigned low_int = static_cast<unsigned>(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    const unsigned free_dma = static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_DMA));
    const unsigned largest_dma = static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_DMA));
    const unsigned need = static_cast<unsigned>(CONFIG_TINYUSB_MSC_BUFSIZE);
    if (failed) {
        ESP_LOGW(TAG,
                 "USB disk heap (%s): internal free %u largest %u lowest %u | DMA free %u largest %u | "
                 "needs single pieces of %u + (DMA), 12288 and 4096",
                 when, free_int, largest_int, low_int, free_dma, largest_dma, need);
    } else {
        ESP_LOGI(TAG,
                 "USB disk heap (%s): internal free %u largest %u lowest %u | DMA free %u largest %u | "
                 "needs single pieces of %u + (DMA), 12288 and 4096",
                 when, free_int, largest_int, low_int, free_dma, largest_dma, need);
    }
}

void ToggleUsbDisk() {
    auto& usb = UsbVirtualDisk::GetInstance();
    if (usb.IsBusy()) {
        ESP_LOGI(TAG, "USB disk busy (%s)", UsbVirtualDisk::HintText(usb.GetUiHint()));
        return;
    }
    if (!usb.IsGadgetActive()) {
        // Close the book and stop the thumbnails first: their files are on
        // the card the USB worker is about to unmount.
        shelf::thumb_worker::Pause();
        s_light.Close();
        DropLightUnder();
        s_slider.Close(); // ReaderClose() drops its overlay
        light::SaveNow();
        if (epub_view::IsOpen()) LeaveEpub(); // its place saved, its files closed
        if (viewer::ReaderIsOpen()) {
            s_shelf.ShowEntry(viewer::ReaderBookPath());
            if (!viewer::ReaderClose()) {
                // The page worker still reads the book (comic_reader.h): the
                // card is not given to the PC under it. Back to the page.
                ESP_LOGW(TAG, "USB disk: not started, the book could not be closed");
                viewer::ReaderSetOverlay(nullptr); // the slider was closed above
                RedrawCurrent();
                return;
            }
        }
        s_mode = Mode::Usb;
        s_usb_status = ui::UsbStatus::Preparing;
        s_usb_seen = ui::UsbStatus::Preparing;
        s_usb_seen_us = esp_timer_get_time();
        s_usb_leave_us = 0;
        s_usb_log_count = 0;
        s_usb_log_dropped = 0;
        s_usb_log_due_us = 0;
        s_usb_log_start_us = esp_timer_get_time();
        s_usb_link = UsbLink{};
        ShowUsbScreen();
        // The diagnostic records before the card goes to the PC (after the
        // USB screen, so its power-up is in them; the panel is off).
        diag::Flush("USB disk");
        ESP_LOGI(TAG, "USB disk: on");
        LogUsbHeap("before the start", false);
    } else {
        ESP_LOGI(TAG, "USB disk: off");
    }
    usb.Toggle();
}

// Called every loop: log hint changes, and come back to the book when the
// USB disk has stopped.
void PollUsbDisk() {
    auto& usb = UsbVirtualDisk::GetInstance();
    const int hint = static_cast<int>(usb.GetUiHint());
    if (hint != s_usb_hint) {
        s_usb_hint = hint;
        ESP_LOGI(TAG, "USB disk: %s (active=%d host=%d)",
                 UsbVirtualDisk::HintText(usb.GetUiHint()), usb.IsGadgetActive() ? 1 : 0,
                 usb.IsSdExportedToHost() ? 1 : 0);
    }
    if (s_mode != Mode::Usb) {
        if (s_usb_log_due_us != 0 && esp_timer_get_time() >= s_usb_log_due_us) {
            s_usb_log_due_us = 0;
            LogUsbChanges();
        }
        return;
    }
    // The screen follows the state: the status part alone, once a new text
    // has held kUsbSettleUs.
    ui::UsbStatus status;
    const int64_t now_us = esp_timer_get_time();
    SampleUsbLink(now_us, usb.IsGadgetActive());
    if (UsbStatusOf(usb.GetUiHint(), &status)) {
        static int s_usb_noted_hint = -1;
        static int s_usb_noted_link = -1; // frames moving, as last noted
        const int link = s_usb_link.frames_moving ? 1 : 0;
        if (status != s_usb_seen || hint != s_usb_noted_hint || link != s_usb_noted_link) {
            if (status != s_usb_seen) s_usb_seen_us = now_us;
            s_usb_seen = status;
            s_usb_noted_hint = hint;
            s_usb_noted_link = link;
            NoteUsbChange(hint, status);
        }
        if (s_usb_seen != s_usb_status && now_us - s_usb_seen_us >= kUsbSettleUs) ShowUsbStatus(s_usb_seen);
    }
    if (!usb.IsBusy() && !usb.IsGadgetActive()) {
        // Not started (no card, a failure): the reason stays a moment, then
        // the bookshelf. Leaving as asked: at once.
        ui::UsbStatus now_status;
        if (UsbStatusOf(usb.GetUiHint(), &now_status) && ui::UsbStatusIsStartFailure(now_status)) {
            const int64_t now = esp_timer_get_time();
            if (s_usb_leave_us == 0) {
                s_usb_leave_us = now + kUsbFailureShowUs;
                ESP_LOGW(TAG, "USB disk: not started (%s)", ui::UsbStatusLabel(now_status));
                LogUsbHeap("after the failed start", true);
            }
            if (now < s_usb_leave_us) return;
        }
        s_usb_leave_us = 0;
        NoteUsbChange(hint, ui::UsbStatus::Count); // off
        s_usb_log_due_us = esp_timer_get_time() + kUsbLogDelayUs;
        if (reader::TakeBookLibraryChanged()) ESP_LOGI(TAG, "SD card was on the PC; looking for books again");
        viewer::ReaderLoadSettings(); // the PC may have changed the files
        LoadDeviceSettings();
        s_shelves_stale = false; // all read again below
        if (ShelfRootPath() != s_shelf.Root()) {
            s_shelf.SetRoot(ShelfRootPath());
            s_shelf.Load(s_shelf.Root());
        }
        // Books and thumbnails may have changed: try failed ones again.
        shelf::thumb_worker::Forget();
        shelf::thumb_worker::RequestPrune(s_shelf.Root(), EpubRootPath());
        s_shelf.ForgetCovers();
        // The EPUB bookshelf: its folder's books (the index stands per book: size and time).
        CheckBooksPresent();
        s_books.ForgetCounts();
        s_books.ForgetPictures();
        s_books.SetRoot(EpubRootPath());
        s_books.Load(s_books.Root());
        // The PC may have removed books or changed thumbnails.
        s_home.ForgetPictures();
        MarkHomeStale();
        LoadHome();
        EnterShelf({});
    }
}

// Image quality panel over the page.
ui::QualityPanel s_panel;

// Put the current page and the panel into the framebuffer.
bool ComposePageWithPanel() {
    if (!viewer::ReaderComposeCurrent()) return false;
    ui::Canvas canvas(epd_hl_get_framebuffer(MetalioEpd_Hl()), epd_width(), epd_height());
    s_panel.Draw(canvas);
    return true;
}

// Update the panel from `top` (portrait y) to the bottom edge.
void ShowFromY(int top, viewer::Refresh refresh) {
    viewer::ShowArea(0, top, EPD_LOGICAL_W, EPD_LOGICAL_H - top, refresh);
}

void OpenPanel() {
    ui::QualityPanel::Options options;
    options.per_book = viewer::ReaderIsOpen();
    s_panel.Open(options);
    if (!ComposePageWithPanel()) {
        s_panel.Close();
        return;
    }
    ShowFromY(s_panel.SheetRect().y, viewer::Refresh::Gl16);
    ESP_LOGI(TAG, "quality panel open");
}

void ClosePanel() {
    const int top = s_panel.SheetRect().y;
    s_panel.Close();
    if (viewer::ReaderComposeCurrent()) {
        // GC16 where the sheet was, so it leaves no ghost behind.
        ShowFromY(top, viewer::Refresh::Gc16);
    }
    ESP_LOGI(TAG, "quality panel closed");
}

void ApplyPanelValue() {
    using reading_settings::Field;
    const Field field = s_panel.ChangedField();
    const uint8_t value = s_panel.ChangedValue();
    const int64_t t0 = esp_timer_get_time();
    if (s_panel.BookScope()) {
        reading_settings::SetOverride(field, value);
        viewer::ReaderSaveProgress();
    } else {
        reading_settings::SetGlobal(field, value);
        viewer::ReaderSaveSettings();
    }
    ESP_LOGI(TAG, "quality panel: %s = %s (%s)", reading_settings::FieldLabel(field),
             reading_settings::ValueLabel(field, value), s_panel.BookScope() ? "this book" : "common");
    const int64_t t1 = esp_timer_get_time();
    viewer::ReaderUpdateSettings();
    ESP_LOGI(TAG, "timing quality apply: save %d + settings (cache and store reset) %d ms",
             static_cast<int>((t1 - t0) / 1000), static_cast<int>((esp_timer_get_time() - t1) / 1000));
}

void HandlePanelTap(int x, int y) {
    const int old_top = s_panel.SheetRect().y;
    const ui::QualityPanel::Action action = s_panel.HandleTap(x, y);
    switch (action) {
        case ui::QualityPanel::Action::None:
            return;
        case ui::QualityPanel::Action::Close:
            if (viewer::ReaderComposeCurrent()) ShowFromY(old_top, viewer::Refresh::Gc16);
            ESP_LOGI(TAG, "quality panel closed");
            return;
        case ui::QualityPanel::Action::ValueChanged:
        case ui::QualityPanel::Action::Reset: {
            // Timing, for the log (docs/ui-ja.md 5.1).
            const int64_t t0 = esp_timer_get_time();
            if (action == ui::QualityPanel::Action::Reset) {
                reading_settings::ClearOverrides();
                viewer::ReaderSaveProgress();
                viewer::ReaderUpdateSettings();
                ESP_LOGI(TAG, "quality panel: this book's own settings dropped");
            } else {
                ApplyPanelValue();
            }
            const int64_t t1 = esp_timer_get_time();
            if (!ComposePageWithPanel()) return;
            const int64_t t2 = esp_timer_get_time();
            const bool image = action == ui::QualityPanel::Action::Reset ||
                               reading_settings::IsImageField(s_panel.ChangedField());
            if (image) {
                // The page itself changed: whole panel, clean.
                viewer::ShowFrame(nullptr, nullptr, viewer::Refresh::Gc16);
            } else {
                const int top = std::min(old_top, s_panel.SheetRect().y);
                ShowFromY(top, viewer::Refresh::Gl16);
            }
            const int64_t t3 = esp_timer_get_time();
            // "made": the page from the book ("full"), or from the kept
            // decoded ("decoded") or shrunk ("shaped") pictures (Q1 / Q2).
            ESP_LOGI(TAG, "timing quality change (%s): apply %d + page %d (made: %s) + update %d = %d ms",
                     image ? "image, GC16" : "screen, GL16", static_cast<int>((t1 - t0) / 1000),
                     static_cast<int>((t2 - t1) / 1000), viewer::ReaderLastMade(),
                     static_cast<int>((t3 - t2) / 1000), static_cast<int>((t3 - t0) / 1000));
            return;
        }
        case ui::QualityPanel::Action::ApplyCommon: {
            // The book's values become the common ones (the default of every
            // book without its own); the book keeps its own, so its page
            // does not change.
            reading_settings::ApplyToGlobal();
            if (!viewer::ReaderSaveSettings()) ESP_LOGW(TAG, "common settings not saved");
            s_panel.NoteApplied();
            ESP_LOGI(TAG, "quality panel: this book's settings made the common ones");
            if (!ComposePageWithPanel()) return;
            ShowFromY(s_panel.SheetRect().y, viewer::Refresh::Gl16);
            return;
        }
        case ui::QualityPanel::Action::Redraw: {
            if (!ComposePageWithPanel()) return;
            const int top = std::min(old_top, s_panel.SheetRect().y);
            ShowFromY(top, viewer::Refresh::Gl16);
            return;
        }
    }
}

// The sleep and shutdown screens (ComInkOS's LogoScreen), drawn by
// ui::DrawLogoScreen() (docs/ui-ja.md 7.): the picture over the screen's width
// in the middle of a black or white page (device setting "スリープ画面"), the
// mark's symbol and word under it, then the name and the version. Every
// screen with the picture comes here: the sleep, every power off without
// the cover (the key, the auto power-off, the charger's request, the
// power-off timer). The panel keeps it without power. Every pixel driven (GC16).
void ShowLogoScreen(ui::SleepMark mark) {
    if (!MetalioEpd_Ready()) return;
    // "表紙" (2): the dark picture here (power off; a sleep without a cover).
    const bool dark = ds::Get(ds::Setting::SleepScreen) != 1;
    ui::Canvas canvas(epd_hl_get_framebuffer(MetalioEpd_Hl()), epd_width(), epd_height());
    if (dark) {
        // A mostly black page over the bookshelf kept its ghost even with the
        // full refresh: clear the panel to white first.
        canvas.Fill(15);
        viewer::ShowFullRefresh();
    }
    ui::DrawLogoScreen(canvas, mark, dark, esp_app_get_description()->version);
    // The full refresh of the HOME double tap (GC16 with the full standard
    // waveform): the short one left the bookshelf's ghost behind.
    viewer::ShowFullRefresh();
}

void ShowShutdownScreen() {
    ShowLogoScreen(ui::SleepMark::PowerOff);
    ESP_LOGI(TAG, "shutdown screen shown");
}

// Before the SD card goes away (sleep, power off): the book's place saved
// and the book closed (its worker stopped, its files closed), the thumbnail
// task idle, the frontlight values saved. Returns the book that was open
// ("" when none). Safe at any point after BringUp(), also before the
// thumbnail task and the light are started (the power-off timer wake).
std::string TidyBeforeCardLoss() {
    std::string book;
    // An EPUB: its place saved, its task stopped; opened again at the wake (stage E4).
    if (epub_view::IsOpen()) {
        book = epub_view::BookPath();
        epub_view::Close();
    }
    shelf::epub_index::SaveIfChanged(shelf::epub_books::IndexFile());
    if (viewer::ReaderIsOpen()) {
        book = viewer::ReaderBookPath();
        viewer::ReaderSaveProgress();
        // Its worker stops and its files close before the card goes. When
        // the worker does not stop (10 s), the card goes all the same: there
        // is nothing better to do on the way to sleep or power off.
        if (!viewer::ReaderClose()) ESP_LOGE(TAG, "book not closed before the card goes");
    }
    shelf::thumb_worker::Pause();
    light::SaveNow();
    return book;
}

bool ComposeCoverFromBook(); // the sleep's cover (below)
bool ComposeCoverOfOpenBook();
void ShowCoverScreen(ui::SleepMark mark);
bool CoverScreenChosen();

// Every power off comes through here: the power key held 3 s, the charger's
// request (PowerOff_Request()), the auto power-off, the power-off timer
// while asleep. (deep_sleep's own fallback calls PowerOff_Execute() after
// EnterSleep() has tidied up.) The open book is opened again at the next
// start (resume_book.h); `keep_resume`: the power-off timer ending a sleep,
// whose book EnterSleep() recorded (no book is open now).
// "スリープ画面" = 表紙 and a book open (docs/power-ja.md
// 5.2): its first page with the power-off mark, made before the book closes
// as for the sleep (5 s at most; else the picture, and the power off goes on).
// `cover_ok` false: the picture at once (the charger's request: little battery).
bool ShowPowerOffOverSleepCover();

// `over_sleep_cover`: the power-off timer while asleep, the cover sleep
// screen still on the panel: its mark becomes the power off's (the cover kept;
// the picture when that fails).
void PowerOffSafely(bool keep_resume = false, bool cover_ok = true, bool over_sleep_cover = false) {
    auto& usb = UsbVirtualDisk::GetInstance();
    if (usb.IsGadgetActive() || usb.IsBusy()) {
        ESP_LOGI(TAG, "power off: stopping the USB disk first");
        usb.DisableIfActive();
        const int64_t deadline = esp_timer_get_time() + kUsbOffWaitUs;
        while ((usb.IsGadgetActive() || usb.IsBusy()) && esp_timer_get_time() < deadline) {
            vTaskDelay(pdMS_TO_TICKS(50));
        }
    }
    // The cover while the book is still open (none from the bookshelf or the USB disk).
    const bool cover = cover_ok && CoverScreenChosen() && ComposeCoverOfOpenBook();
    // After the USB disk (the card is ours again), before the card is unmounted.
    const std::string book = TidyBeforeCardLoss();
    if (!book.empty()) {
        resume_book::Record(book);
    } else if (!keep_resume) {
        resume_book::Clear();
    }
    if (cover) {
        ShowCoverScreen(ui::SleepMark::PowerOff);
    } else if (!(over_sleep_cover && ShowPowerOffOverSleepCover())) {
        ShowShutdownScreen();
    }
    // The diagnostic records with the panel off and the card still ours (diag.h).
    diag::Flush("power off");
    PowerOff_Execute();
}

// ---- Frontlight panel ----------------------------------------------------

constexpr int64_t kLightDuEveryUs = 250 * 1000; // fast redraws while a value moves
int64_t s_light_drawn_us = 0;
bool s_light_stale = false; // values moved since the controls were last drawn

// The screen under the panels into the framebuffer.
bool ComposeUnder() {
    if (s_mode == Mode::Reading) return viewer::ReaderComposeCurrent();
    if (s_mode == Mode::Epub) return ComposeEpubUnder();
    if (s_mode != Mode::Shelf && s_mode != Mode::Home && s_mode != Mode::Books) return false;
    ui::Canvas canvas(epd_hl_get_framebuffer(MetalioEpd_Hl()), epd_width(), epd_height());
    if (s_mode == Mode::Books) {
        DrawBooks(canvas);
    } else if (s_mode == Mode::Home) {
        s_home.Draw(canvas);
    } else {
        s_shelf.Draw(canvas);
    }
    return true;
}

void ShowRect(const ui::Rect& r, viewer::Refresh refresh) {
    viewer::ShowArea(r.x, r.y, r.w, r.h, refresh);
}

// The bookshelf under the frontlight panel, kept from its opening
// (docs/ui-ja.md): closing puts it back
// instead of drawing the shelf again (its thumbnails read from the card,
// about 300 ms). Nothing draws the shelf while the panel is open (thumbnail,
// clock and battery redraws wait for it to close), so it stays right. The
// reader's page comes from its prepared frame quickly: not kept. PSRAM;
// without it, the shelf is drawn again as before.
uint8_t* s_light_under = nullptr;

void DropLightUnder() {
    heap_caps_free(s_light_under);
    s_light_under = nullptr;
}

void OpenLight() {
    ui::LightPanel::Options options;
    options.battery = s_battery_level; // read every second by the main loop
    options.charging = s_battery_charging;
    s_light.Open(options);
    if (!ComposeUnder()) {
        s_light.Close();
        return;
    }
    DropLightUnder();
    if (s_mode == Mode::Shelf || s_mode == Mode::Home || s_mode == Mode::Books) {
        // Copied before the panel update starts (no PSRAM copy during one).
        const size_t bytes = viewer::FrameBytes();
        s_light_under = static_cast<uint8_t*>(heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM));
        if (s_light_under != nullptr) std::memcpy(s_light_under, epd_hl_get_framebuffer(MetalioEpd_Hl()), bytes);
    }
    {
        ui::Canvas canvas(epd_hl_get_framebuffer(MetalioEpd_Hl()), epd_width(), epd_height());
        s_light.Draw(canvas);
    }
    ShowRect(s_light.SheetRect(), viewer::Refresh::Gl16);
    ESP_LOGI(TAG, "frontlight panel open%s", s_light_under != nullptr ? " (shelf kept)" : "");
}

// The screen under the panel back in the framebuffer: the kept bookshelf,
// else drawn again.
bool RestoreUnderLight() {
    if (s_light_under != nullptr && (s_mode == Mode::Shelf || s_mode == Mode::Home || s_mode == Mode::Books)) {
        std::memcpy(epd_hl_get_framebuffer(MetalioEpd_Hl()), s_light_under, viewer::FrameBytes());
        DropLightUnder();
        return true;
    }
    DropLightUnder();
    return ComposeUnder();
}

// `clean_all`: the refresh button, a GC16 of the whole screen underneath.
void CloseLight(bool clean_all) {
    const ui::Rect sheet = s_light.SheetRect();
    s_light.Close();
    light::SaveNow();
    if (RestoreUnderLight()) {
        if (clean_all) {
            viewer::ShowFrame(nullptr, nullptr, viewer::Refresh::Gc16);
        } else {
            ShowRect(sheet, viewer::Refresh::Gc16); // no ghost of the sheet left
        }
    }
    ESP_LOGI(TAG, "frontlight panel closed%s", clean_all ? " (clean redraw)" : "");
}

// The panel's controls again. The sheet is opaque and the framebuffer still
// holds it over the screen below (OpenLight()), and only the controls'
// rows are updated: the screen below is not drawn again (L1). While a value
// moves (DU) only what moves is drawn (the values, the capsules: L4); the
// clean redraw after it (GL16) draws the whole sheet.
void ShowLightControls(viewer::Refresh refresh) {
    // Timing, for the log (docs/ui-ja.md 5.2).
    // "under": nothing is drawn under the panel since L1 (kept for comparing).
    const int64_t t0 = esp_timer_get_time();
    const int64_t t1 = esp_timer_get_time();
    const bool moving = refresh == viewer::Refresh::Du;
    {
        ui::Canvas canvas(epd_hl_get_framebuffer(MetalioEpd_Hl()), epd_width(), epd_height());
        if (moving) {
            s_light.DrawControls(canvas);
        } else {
            s_light.Draw(canvas);
        }
    }
    const int64_t t2 = esp_timer_get_time();
    const ui::Rect r = s_light.ControlsRect();
    ShowRect(r, refresh);
    const int64_t t3 = esp_timer_get_time();
    ESP_LOGI(TAG,
             "timing light controls (%s, %s, since last %d ms): under %d + panel %d (%s) + update %d = %d ms (rows %d)",
             moving ? "DU" : "GL16", s_mode == Mode::Reading ? "reading" : s_mode == Mode::Home ? "home" : "shelf",
             static_cast<int>((t0 - s_light_drawn_us) / 1000), static_cast<int>((t1 - t0) / 1000),
             static_cast<int>((t2 - t1) / 1000), moving ? "controls" : "sheet", static_cast<int>((t3 - t2) / 1000),
             static_cast<int>((t3 - t0) / 1000), r.h);
    s_light_drawn_us = esp_timer_get_time();
    s_light_stale = false;
}

void HandleLightAction(ui::LightPanel::Action action) {
    using Action = ui::LightPanel::Action;
    switch (action) {
        case Action::None:
            return;
        case Action::Changed:
            s_light_stale = true; // drawn by the loop, spaced out
            return;
        case Action::Settled:
            ShowLightControls(viewer::Refresh::Gl16);
            ESP_LOGI(TAG, "frontlight %s, brightness %d, warmth %d", light::IsOn() ? "on" : "off",
                     light::Brightness(), light::Warmth());
            return;
        case Action::Refresh:
            CloseLight(true);
            return;
        case Action::Close:
            CloseLight(false);
            return;
    }
}

// Volume keys: brightness up / down (turns the light on).
void ChangeBrightness(int delta) {
    if (!light::IsOn() && delta < 0) return;
    light::SetBrightness(light::IsOn() ? light::Brightness() + delta : light::Brightness());
    ESP_LOGI(TAG, "frontlight %d", light::Brightness());
    if (s_light.IsOpen()) ShowLightControls(viewer::Refresh::Gl16);
}

// Bezel keys under the screen: touches at raw y about TOUCH_VK_Y, outside
// the panel's logical area (vendor lv_adapter_epdiy_touch HitCoverKey; the
// tolerance is wider here until checked on the device).
enum class BezelKey : uint8_t { None, Home, Prev, Next };
constexpr int kBezelTol = 50;

BezelKey HitBezelKey(int raw_x, int raw_y) {
    if (raw_y < TOUCH_VK_Y - kBezelTol || raw_y > TOUCH_VK_Y + kBezelTol) return BezelKey::None;
    if (std::abs(raw_x - TOUCH_VK_HOME_X) <= kBezelTol) return BezelKey::Home;
    if (std::abs(raw_x - TOUCH_VK_PREV_X) <= kBezelTol) return BezelKey::Prev;
    if (std::abs(raw_x - TOUCH_VK_NEXT_X) <= kBezelTol) return BezelKey::Next;
    return BezelKey::None;
}

const char* BezelKeyName(BezelKey key) {
    switch (key) {
        case BezelKey::Home: return "HOME";
        case BezelKey::Prev: return "PREV";
        case BezelKey::Next: return "NEXT";
        default: return "none";
    }
}

// ---- Page slider -----------------------------------------------------------

constexpr int64_t kSliderDuEveryUs = 250 * 1000; // fast redraws while the knob moves
int64_t s_slider_drawn_us = 0;
bool s_slider_stale = false; // the target moved since the slider was last drawn

// While the slider is in use the reader prepares only the page asked for
// (focus only), until kSliderFocusHoldUs after the last jump; a knob that
// rests on a page for kSliderRestUs starts preparing it before the finger
// lifts (prefetch).
constexpr int64_t kSliderFocusHoldUs = 1000 * 1000;
constexpr int64_t kSliderRestUs = 300 * 1000;
bool s_slider_focus = false;
int64_t s_slider_focus_until = 0;
int s_slider_rest_page = -1;
int64_t s_slider_rest_since = 0;
int s_slider_prefetched = -1;

void SliderFocus(bool on) {
    if (on == s_slider_focus) return;
    s_slider_focus = on;
    viewer::ReaderSetFocusOnly(on);
}

// Called every loop while the slider is open.
void PollSliderPrefetch(int64_t now_us) {
    if (s_slider.Dragging()) {
        const int target = s_slider.Target();
        if (target != s_slider_rest_page) {
            s_slider_rest_page = target;
            s_slider_rest_since = now_us;
        } else if (target != s_slider_prefetched && target != viewer::ReaderPage() &&
                   now_us - s_slider_rest_since >= kSliderRestUs) {
            viewer::ReaderPrefetch(target);
            s_slider_prefetched = target;
        }
        return;
    }
    if (s_slider_focus && now_us >= s_slider_focus_until) SliderFocus(false);
}

// Reader overlay: the slider over every page shown while it is open.
void DrawSliderOverlay(uint8_t* frame) {
    ui::Canvas canvas(frame, epd_width(), epd_height());
    s_slider.Draw(canvas);
}

// Draw the slider over what the framebuffer holds (the page) and update its band.
void ShowSlider(viewer::Refresh refresh) {
    DrawSliderOverlay(epd_hl_get_framebuffer(MetalioEpd_Hl()));
    ShowRect(s_slider.PanelRect(), refresh);
    s_slider_drawn_us = esp_timer_get_time();
    s_slider_stale = false;
}

void OpenSlider() {
    // Fresh state (a USB disk or book change may have left a stale one).
    s_slider_focus = false;
    s_slider_prefetched = -1;
    viewer::ReaderSetFocusOnly(false);
    s_slider.Open(viewer::ReaderPage(), viewer::ReaderPageCount());
    if (!viewer::ReaderComposeCurrent()) {
        s_slider.Close();
        return;
    }
    viewer::ReaderSetOverlay(DrawSliderOverlay);
    ShowSlider(viewer::Refresh::Gl16);
    ESP_LOGI(TAG, "page slider open at %d/%d", viewer::ReaderPage() + 1, viewer::ReaderPageCount());
}

void CloseSlider() {
    const ui::Rect band = s_slider.PanelRect();
    s_slider.Close();
    SliderFocus(false);
    s_slider_prefetched = -1;
    viewer::ReaderSetOverlay(nullptr);
    if (viewer::ReaderComposeCurrent()) ShowRect(band, viewer::Refresh::Gc16); // no ghost of it left
    ESP_LOGI(TAG, "page slider closed");
}

// Page turn in the reader, keeping an open slider in step.
void TurnPage(int delta) {
    if (s_slider.IsOpen()) {
        const int last = std::max(0, viewer::ReaderPageCount() - 1);
        s_slider.SetShown(std::clamp(viewer::ReaderPage() + delta, 0, last)); // drawn with the page
    }
    viewer::ReaderTurn(delta);
}

void HandleSliderAction(ui::PageSlider::Action action) {
    using Action = ui::PageSlider::Action;
    switch (action) {
        case Action::None:
            return;
        case Action::Moved:
            s_slider_stale = true; // drawn by the loop, spaced out
            return;
        case Action::Settled:
            // A page prepared ahead but not jumped to: back to the shown one.
            if (s_slider_prefetched >= 0) viewer::ReaderPrefetch(viewer::ReaderPage());
            s_slider_prefetched = -1;
            s_slider_focus_until = esp_timer_get_time() + kSliderFocusHoldUs;
            ShowSlider(viewer::Refresh::Gl16);
            return;
        case Action::Jump:
            // The number first (the page may take a moment), then the page.
            if (s_slider_stale) ShowSlider(viewer::Refresh::Du);
            SliderFocus(true); // a tap on the track jumps without a drag
            viewer::ReaderJump(s_slider.Target());
            s_slider_stale = false;
            s_slider_prefetched = -1;
            s_slider_focus_until = esp_timer_get_time() + kSliderFocusHoldUs;
            return;
        case Action::Close:
            CloseSlider();
            return;
        case Action::Button:  // no button on this slider
            return;
    }
}

// ---- Device settings: key roles, touch page turns --------------------------

void Pulse() {
    MetalioVibe_Pulse(); // ignored at intensity 0 (vibration off)
}

// ---- Bookshelf menu (a book held 0.8 s; docs/shelf-ja.md) ----
//
// Items are offered only when they work for that book now, and with none
// the long press is not one at all: add an
// item to kShelfMenu with its own check.
enum ShelfMenuId : int { kMenuUseAsCover = 1, kMenuAutoCover = 2, kMenuForget = 3 };

// The book's folder can have a cover: a folder below the shelf's top one.
bool HasCoverFolder(const std::string& book) {
    const std::string folder = shelf::folder_cover::FolderOf(book);
    return !folder.empty() && folder != s_shelf.Root() && shelf::last_book::FolderContains(s_shelf.Root(), book);
}

bool UseAsCoverWorks(const std::string& book) {
    return HasCoverFolder(book) && !shelf::folder_cover::IsChosen(book);
}

bool AutoCoverWorks(const std::string& book) {
    return HasCoverFolder(book) && shelf::folder_cover::IsChosen(book);
}

struct ShelfMenuEntry {
    int id;
    const char* label;
    bool (*works)(const std::string& book);
};
constexpr ShelfMenuEntry kShelfMenu[] = {
    {kMenuUseAsCover, "フォルダのサムネイルに使用", UseAsCoverWorks},
    {kMenuAutoCover, "サムネイルを自動に戻す", AutoCoverWorks},
};

std::vector<ui::ItemMenu::Item> ShelfMenuItems(const std::string& book) {
    std::vector<ui::ItemMenu::Item> items;
    for (const ShelfMenuEntry& e : kShelfMenu) {
        if (e.works(book)) items.push_back({e.id, e.label});
    }
    return items;
}

// A book held at portrait (x, y): its menu, when it has an item (a pulse
// says so). False when nothing opened: the release is then a plain tap.
bool OpenShelfMenu(int x, int y) {
    std::string book;
    std::vector<ui::ItemMenu::Item> items;
    if (s_mode == Mode::Home) {
        // A cover in the bottom frame: out of the history (the book stays).
        const shelf::HomeView::Hit hit = s_home.HitTest(x, y);
        if (hit.kind != shelf::HomeView::HitKind::Book) return false;
        book = s_home.Books()[static_cast<size_t>(hit.index)].path;
        items.push_back({kMenuForget, "履歴から消す"});
    } else {
        const shelf::ShelfView::Hit hit = s_shelf.HitTest(x, y);
        if (hit.kind != shelf::ShelfView::HitKind::Book) return false; // folders, "up": nothing
        book = hit.path;
        items = ShelfMenuItems(book);
    }
    if (!s_shelf_menu.Open(shelf::BookTitle(book), items)) {
        ESP_LOGI(TAG, "book held, no menu item for it: %s", book.c_str());
        return false;
    }
    s_shelf_menu_book = book;
    Pulse();
    CloseShelfSlider(); // the menu comes alone
    ui::Canvas canvas(epd_hl_get_framebuffer(MetalioEpd_Hl()), epd_width(), epd_height());
    s_shelf_menu.Draw(canvas);
    viewer::ShowArea(s_shelf_menu.BoxRect().x, s_shelf_menu.BoxRect().y, s_shelf_menu.BoxRect().w,
                     s_shelf_menu.BoxRect().h, viewer::Refresh::Gl16);
    ESP_LOGI(TAG, "book menu: %s", book.c_str());
    return true;
}

// The bookshelf back where the menu was.
void ShowUnderShelfMenu(const ui::Rect& box) {
    ui::Canvas canvas(epd_hl_get_framebuffer(MetalioEpd_Hl()), epd_width(), epd_height());
    if (s_mode == Mode::Home) {
        s_home.Draw(canvas);
    } else {
        s_shelf.Draw(canvas);
    }
    viewer::ShowArea(box.x, box.y, box.w, box.h, viewer::Refresh::Gl16);
}

void CloseShelfMenu() {
    if (!s_shelf_menu.IsOpen()) return;
    const ui::Rect box = s_shelf_menu.BoxRect();
    s_shelf_menu.Close();
    ShowUnderShelfMenu(box);
}

// A stroke while the menu is open: a tap picks or closes; swipes do nothing.
void HandleShelfMenuStroke(const ui::Gesture& g) {
    if (g.kind != ui::GestureKind::Tap) return;
    const ui::Rect box = s_shelf_menu.BoxRect();
    const int id = s_shelf_menu.HandleTap(g.start_x, g.start_y);
    if (id == ui::ItemMenu::kNothing) return;
    if (id == kMenuUseAsCover) {
        if (!shelf::folder_cover::Set(s_shelf_menu_book)) ESP_LOGW(TAG, "folder cover not saved");
        s_shelf.ForgetCovers(); // seen in the folder above
    } else if (id == kMenuAutoCover) {
        if (!shelf::folder_cover::Clear(shelf::folder_cover::FolderOf(s_shelf_menu_book))) {
            ESP_LOGW(TAG, "folder cover not saved");
        }
        s_shelf.ForgetCovers();
    } else if (id == kMenuForget) {
        if (!shelf::recent_books::Remove(s_shelf_menu_book)) ESP_LOGW(TAG, "history not saved");
        ESP_LOGI(TAG, "home: %s out of the history", s_shelf_menu_book.c_str());
        HistoryChanged();
        LoadHome(shelf::HomeView::WhenGone::SamePlace);
        // The whole screen changes (the covers move up); none left: the bookshelf.
        if (s_home.Empty()) {
            EnterShelf({});
        } else {
            ShowHomeScreen(viewer::Refresh::Gl16);
        }
        return;
    }
    ShowUnderShelfMenu(box);
}

// Close the panel or slider over the screen; true when there was one.
bool CloseOverlays() {
    if (!s_light.IsOpen() && CloseEpubOverlays()) return true;
    if (s_shelf_menu.IsOpen()) {
        CloseShelfMenu();
        return true;
    }
    if (s_shelf_slider.IsOpen()) {
        CloseShelfSlider();
        return true;
    }
    if (s_books_slider.IsOpen() && !s_light.IsOpen()) {
        CloseBooksSlider();
        return true;
    }
    if (s_light.IsOpen()) {
        CloseLight(false);
    } else if (s_slider.IsOpen()) {
        CloseSlider();
    } else if (s_panel.IsOpen()) {
        ClosePanel();
    } else {
        return false;
    }
    return true;
}

// Back (reading -> bookshelf, bookshelf -> up a folder), closing a panel first.
void HandleBack() {
    if (s_light.IsOpen()) {
        CloseLight(false);
    } else if (s_slider.IsOpen()) {
        CloseSlider();
    } else if (s_shelf_slider.IsOpen()) {
        CloseShelfSlider();
    } else if (s_books_slider.IsOpen()) {
        CloseBooksSlider();
    } else if (s_mode == Mode::Books) {
        // Up a folder; the top folder: the home screen, when it has books
        // (as the comics' bookshelf).
        if (s_books.Up()) {
            ShowBooks(viewer::Refresh::Gl16, true);
            return;
        }
        LoadHome();
        if (!s_home.Empty()) ShowHome(viewer::Refresh::Gl16);
    } else if (s_mode == Mode::Reading) {
        s_panel.Close();
        CloseBook();
    } else if (s_mode == Mode::Shelf) {
        if (!s_shelf.AtRoot()) {
            ShelfUp();
            return;
        }
        // The bookshelf's top folder: the home screen, when it has books.
        LoadHome();
        s_home.SelectNewest(); // coming to the screen: the book read last
        if (!s_home.Empty()) ShowHomeScreen(viewer::Refresh::Gl16);
    }
    // The home screen: nothing (the top screen).
}

// ---- Home (role ホーム, docs/home-ja.md 6.) ----------------------
//
// Where the role goes, in one place: the home screen of the books read
// lately (docs/home-ja.md); while the history
// is empty, the bookshelf's top folder, its first page (as before).
bool AtHome() {
    LoadHome();
    if (!s_home.Empty()) return s_mode == Mode::Home;
    return s_mode == Mode::Shelf && s_shelf.AtRoot() && s_shelf.Page() == 0;
}

// The home screen into the framebuffer and on the panel (`refresh`: GC16
// from a book or over a closed panel, GL16 within the bookshelf).
// `arrive`: coming to the screen (the role, a book closed): the newest book
// selected; false keeps the selection (back from a sleep on it).
void ShowHome(viewer::Refresh refresh, bool arrive) {
    ApplyPendingShelfSettings();
    LoadHome();
    if (arrive) s_home.SelectNewest();
    if (!s_home.Empty()) {
        ShowHomeScreen(refresh);
        return;
    }
    s_mode = Mode::Shelf;
    if (!s_shelf.Load(s_shelf.Root(), 0)) ESP_LOGW(TAG, "home: the bookshelf folder cannot be listed");
    ShowShelf(refresh, true);
}

void CloseBook(bool to_home);

// Reading (the quality panel, the page slider or the frontlight panel open
// too): the place saved, the book closed, home; the book stays when it
// cannot be closed (as CloseBook()). The bookshelf: home, unless already
// there (no update). The home screen (docs/home-ja.md
// 6.1): the bookshelf, as the header's 本棚 button (the key goes between the
// two). An open frontlight panel or bookshelf slider closes with the same
// update; already home with the history empty (home is the bookshelf's top),
// it only closes. The book menu and the settings only close (DoRole()).
void GoHome() {
    const bool light_open = s_light.IsOpen();
    if (s_mode == Mode::Reading) {
        if (light_open) {
            // The sheet goes with the book's page: no update of its own.
            s_light.Close();
            light::SaveNow();
            DropLightUnder();
        }
        s_panel.Close();
        s_slider.Close();
        SliderFocus(false);
        CloseBook(/*to_home=*/true);
        return;
    }
    if (s_mode != Mode::Shelf && s_mode != Mode::Home && s_mode != Mode::Books) return;
    if (s_mode == Mode::Books) {
        // The EPUB bookshelf: home (the comics' bookshelf while the history is empty).
        const bool covered = light_open || s_books_slider.IsOpen();
        if (light_open) {
            s_light.Close();
            light::SaveNow();
            DropLightUnder();
        }
        s_books_slider.Close();
        LoadHome();
        const viewer::Refresh refresh = covered ? viewer::Refresh::Gc16 : viewer::Refresh::Gl16;
        if (screen_cycle::Next(screen_cycle::Screen::Books, !s_home.Empty(), s_books_present) ==
            screen_cycle::Screen::Home) {
            ShowHome(refresh);
        } else {
            ShowShelfFromHome(refresh);
        }
        ESP_LOGI(TAG, "home key on the EPUB bookshelf");
        return;
    }
    if (s_mode == Mode::Shelf) {
        // The comics' bookshelf: the EPUB bookshelf next, when it has books (stage E4).
        LoadHome();
        if (screen_cycle::Next(screen_cycle::Screen::Comics, !s_home.Empty(), s_books_present) ==
            screen_cycle::Screen::Books) {
            const bool covered = light_open || s_shelf_slider.IsOpen();
            if (light_open) {
                s_light.Close();
                light::SaveNow();
                DropLightUnder();
            }
            s_shelf_slider.Close();
            EnterBooks(covered ? viewer::Refresh::Gc16 : viewer::Refresh::Gl16);
            ESP_LOGI(TAG, "home key on the bookshelf: the EPUB bookshelf");
            return;
        }
    }
    if (s_mode == Mode::Home) {
        // The home screen: to the bookshelf, where it was left.
        if (light_open) {
            // The sheet goes with the bookshelf's update: no update of its own.
            s_light.Close();
            light::SaveNow();
            DropLightUnder();
        }
        ShowShelfFromHome(light_open ? viewer::Refresh::Gc16 : viewer::Refresh::Gl16);
        ESP_LOGI(TAG, "home key on the home screen: the bookshelf");
        return;
    }
    if (AtHome()) {
        if (light_open) {
            CloseLight(false);
        } else if (s_shelf_slider.IsOpen()) {
            CloseShelfSlider();
        }
        return;
    }
    const bool covered = light_open || s_shelf_slider.IsOpen();
    if (light_open) {
        s_light.Close();
        light::SaveNow();
        DropLightUnder();
    }
    s_shelf_slider.Close();
    // Over a panel that just closed, GC16 as its own close (no ghost of it).
    ShowHome(covered ? viewer::Refresh::Gc16 : viewer::Refresh::Gl16);
    ESP_LOGI(TAG, "home");
}

// What a key does (device setting "ボタンの割り当て").
void OpenSettings();
void CloseSettings();
void ShowSettings();
void EnterSleep(const char* why);
void FullRefresh();

// The USB disk on or off by a key (role UsbDisk; BOOT held 2 s by default):
// the USB screen replaces everything, the settings too.
void UsbDiskByKey() {
    s_shelf_menu.Close(); // the USB screen replaces it
    s_shelf_slider.Close();
    s_books_slider.Close();
    if (s_mode == Mode::Settings) {
        s_settings.Close();
        s_mode = s_settings_back;
    }
    s_panel.Close();
    ToggleUsbDisk();
}

// ---- EPUB (stage E2 entry, stage E3 reader: docs/epub-ja.md) --
//
// The EPUB bookshelf "書籍" (above, stage E4) opens a book (epub_view.h);
// it goes into the history (kind epub) and the home screen. A sleep or a
// power off close the book (its place saved) and open it again at the wake
// or the next start (a light sleep: under its kept page); the USB disk
// closes it, back to the bookshelf.
//
// Reading (stage E3), as the comic reader: a swipe down from the top edge
// opens the frontlight panel, a swipe up from the bottom edge the text
// settings panel, a tap on the bottom strip the slider (the share of the
// book; its "目次" button opens the table of contents); other taps and
// swipes turn the page (columns: the left is the next page).
bool s_epub_reading = false; // in Mode::Epub: a book (else the list)
ui::TextPanel s_epub_panel;  // the text settings panel
ui::PageSlider s_epub_slider; // the share of the book (0..1000)
ui::TocList s_toc;           // the table of contents over the page
int64_t s_epub_slider_drawn_us = 0;
bool s_epub_slider_stale = false;

// Over each page the reader puts on the panel: the open panel or slider.
void EpubOverlay(uint8_t* frame) {
    if (!s_epub_panel.IsOpen() && !s_epub_slider.IsOpen()) return;
    ui::Canvas canvas(frame, epd_width(), epd_height());
    if (s_epub_panel.IsOpen()) {
        s_epub_panel.SetModel(epub_view::PanelModel()); // the values just applied
        s_epub_panel.Draw(canvas);
    }
    if (s_epub_slider.IsOpen()) s_epub_slider.Draw(canvas);
}

// The status bar of an EPUB page (the comic's settings; stage E3: the
// chapter with the page count, the share and the bar over the whole book).
ui::StatusBarStyle EpubStatusStyle() {
    using S = ds::Setting;
    ui::StatusBarStyle style;
    style.position = static_cast<ui::StatusBarStyle::Position>(ds::Get(S::StatusBar));
    style.page_count = ds::Get(S::StatusPageCount) != 0;
    style.percent = ds::Get(S::StatusPercent) != 0;
    const uint8_t bar = ds::Get(S::StatusProgress);
    style.progress = bar != 0;
    style.thickness = bar != 0 ? bar - 1 : 0;
    style.title = ds::Get(S::StatusTitle) != 0;
    style.battery = ds::Get(S::StatusBattery) != 0;
    style.clock = ds::Get(S::StatusClock) != 0;
    return style;
}

// The status bar's place for the EPUB layout (its band kept free of text).
epub::TextSettings::StatusPlace EpubStatusPlace() {
    using P = epub::TextSettings::StatusPlace;
    switch (EpubStatusStyle().position) {
        case ui::StatusBarStyle::Position::Hidden: return P::None;
        case ui::StatusBarStyle::Position::Top: return P::Top;
        default: return P::Bottom;
    }
}

void DrawEpubStatus(uint8_t* frame, const epub_view::PageStatus& st, const char* book_path) {
    const ui::StatusBarStyle style = EpubStatusStyle();
    if (style.position == ui::StatusBarStyle::Position::Hidden) return;
    ui::ReadingStatus status;
    status.page = st.page;
    status.page_count = st.page_count > 0 ? st.page_count : st.page + 1;
    status.page_count_known = st.page_count > 0;
    status.chapter = st.chapter;
    status.chapter_count = st.chapter_count;
    status.permille = st.permille;
    status.right_to_left = st.vertical;
    status.battery = s_battery_level;
    status.charging = s_battery_charging;
    clock_fields::DateTime now;
    if (style.clock && rtc_clock::Now(&now)) {
        status.hour = now.hour;
        status.minute = now.minute;
    }
    if (style.title) status.title = (st.title && *st.title) ? st.title : shelf::BookTitle(book_path);
    ui::Canvas canvas(frame, epd_width(), epd_height());
    ui::DrawStatusBar(canvas, status, style);
}

// The reader's panels and screens closed without an update (the caller shows what follows).
void DropEpubOverlays() {
    s_epub_panel.Close();
    s_epub_slider.Close();
    s_toc.Close();
}

// The book opened (from the EPUB bookshelf, the home screen, a start or a
// wake): into the history (kind epub), its large cover made later (stage E4).
void EpubOpened(const std::string& path) {
    s_epub_reading = true;
    shelf::recent_books::Touch(path, OpenedStamp(), shelf::recent_books::Kind::Epub, ds::RecentBooksMax());
    shelf::thumb_worker::RequestCover(path);
    HistoryChanged();
    s_history_books = std::max(s_history_books, 1); // (the house on the bookshelves)
    s_home.ForgetPictures();  // the reader's PSRAM; made again at the next home screen
    s_books.ForgetPictures();
}

// An EPUB that did not open: why, on the screen for 3 s (the screen it was
// opened from comes back after it).
void ShowEpubNotOpened(const std::string& message) {
    ESP_LOGW(TAG, "EPUB: not opened: %s", message.c_str());
    s_epub_reading = false;
    epub_view::MessageDraw(epd_hl_get_framebuffer(MetalioEpd_Hl()), "開けません", message.c_str());
    viewer::ShowFrame(nullptr, nullptr, viewer::Refresh::Gc16);
    vTaskDelay(pdMS_TO_TICKS(3000));
}

// Not opened: back to the home screen when opened from there, else the
// EPUB bookshelf at the book. Nothing goes into the history.
void OpenEpub(const std::string& path, bool from_home) {
    PanelPower_Off(); // a wait begins (panel_power.h)
    shelf::thumb_worker::Pause(); // the card and the CPU go to the book
    s_shelf.DropPrepared(); // the pages drawn ahead: their PSRAM back before the book (as OpenBook())
    s_home.DropPrepared();
    shelf::epub_index::SaveIfChanged(shelf::epub_books::IndexFile());
    s_books_slider.Close();
    s_shelf_slider.Close();
    s_shelf_menu.Close();
    DropEpubOverlays();
    s_mode = Mode::Epub;
    ESP_LOGI(TAG, "EPUB: opening %s", path.c_str());
    std::string message;
    epub_view::SetStatusPlace(EpubStatusPlace());
    if (epub_view::Open(path, &message) == epub_view::OpenResult::Ok) {
        EpubOpened(path);
        return;
    }
    ShowEpubNotOpened(message);
    if (from_home) {
        ShowHome(viewer::Refresh::Gc16, false);
        return;
    }
    EnterBooks(viewer::Refresh::Gc16, path);
}

// A comic or an EPUB, by its name (a start, a wake).
void OpenAnyBook(const std::string& path) {
    if (shelf::IsEpubBook(path)) {
        OpenEpub(path);
    } else {
        OpenBook(path);
    }
}

// The book closed (its place saved), the EPUB bookshelf at its page.
void CloseEpubToList() {
    const std::string path = epub_view::BookPath();
    DropEpubOverlays();
    epub_view::Close();
    s_epub_reading = false;
    EnterBooks(viewer::Refresh::Gc16, path);
}

// Out of the EPUB screens: the book closed (when one is open).
void LeaveEpub() {
    DropEpubOverlays();
    if (epub_view::IsOpen()) epub_view::Close();
    s_epub_reading = false;
}

void ShowToc(viewer::Refresh refresh) {
    const int64_t t0 = esp_timer_get_time();
    ui::Canvas canvas(epd_hl_get_framebuffer(MetalioEpd_Hl()), epd_width(), epd_height());
    s_toc.Draw(canvas);
    const int64_t t1 = esp_timer_get_time();
    int update_ms = 0;
    viewer::ShowFrame(nullptr, &update_ms, refresh, viewer::WaveformSet::Trimmed);
    ESP_LOGI(TAG, "EPUB table of contents page %d/%d: drawn %d ms, %s %d ms", s_toc.Page() + 1, s_toc.PageCount(),
             static_cast<int>((t1 - t0) / 1000), viewer::RefreshName(refresh), update_ms);
}

void RedrawEpub(viewer::Refresh refresh) {
    if (s_epub_reading && s_toc.IsOpen()) {
        ShowToc(refresh);
        return;
    }
    if (s_epub_reading && epub_view::Redraw(refresh)) return;
    EnterBooks(refresh); // no book open: the EPUB bookshelf
}

// The screen under the frontlight panel (ComposeUnder()).
bool ComposeEpubUnder() {
    return s_epub_reading && epub_view::ComposeCurrent();
}

// ---- The text settings panel ---------------------------------------------------

void ShowEpubPanel(viewer::Refresh refresh) {
    const int64_t t0 = esp_timer_get_time();
    {
        ui::Canvas canvas(epd_hl_get_framebuffer(MetalioEpd_Hl()), epd_width(), epd_height());
        s_epub_panel.Draw(canvas);
    }
    const int64_t t1 = esp_timer_get_time();
    const ui::Rect r = s_epub_panel.SheetRect();
    int update_ms = 0;
    viewer::ShowArea(r.x, r.y, r.w, r.h, refresh, viewer::WaveformSet::Full, &update_ms);
    ESP_LOGI(TAG, "EPUB text panel: drawn %d ms, %s %d ms", static_cast<int>((t1 - t0) / 1000),
             viewer::RefreshName(refresh), update_ms);
}

void OpenEpubPanel() {
    s_epub_slider.Close();
    s_epub_panel.Open(epub_view::PanelModel());
    ShowEpubPanel(viewer::Refresh::Gl16);
    ESP_LOGI(TAG, "EPUB text panel open");
}

void CloseEpubPanel() {
    const int top = s_epub_panel.SheetRect().y;
    s_epub_panel.Close();
    if (epub_view::ComposeCurrent()) ShowFromY(top, viewer::Refresh::Gc16); // no ghost of the sheet left
    ESP_LOGI(TAG, "EPUB text panel closed");
}

void HandleEpubPanelTap(int x, int y) {
    using Action = ui::TextPanel::Action;
    switch (s_epub_panel.HandleTap(x, y)) {
        case Action::None:
            return;
        case Action::Redraw:
            ShowEpubPanel(viewer::Refresh::Gl16);
            return;
        case Action::Close: {
            const int top = s_epub_panel.SheetRect().y;
            if (epub_view::ComposeCurrent()) ShowFromY(top, viewer::Refresh::Gc16);
            ESP_LOGI(TAG, "EPUB text panel closed");
            return;
        }
        case Action::Changed:
            // Laid out (or drawn) again and shown with the panel over it.
            if (!epub_view::ApplySetting(s_epub_panel.ChangedField(), s_epub_panel.ChangedValue())) {
                ShowEpubPanel(viewer::Refresh::Gl16);
            }
            return;
    }
}

// ---- The slider (the share of the book) and the table of contents ------------

std::string EpubSliderLabel(int permille) {
    char text[16];
    std::snprintf(text, sizeof(text), "%d%%", permille / 10);
    return text;
}

std::string EpubSliderCaption(int permille) {
    return epub_view::TitleAtPermille(permille);
}

void ShowEpubSlider(viewer::Refresh refresh) {
    ui::Canvas canvas(epd_hl_get_framebuffer(MetalioEpd_Hl()), epd_width(), epd_height());
    s_epub_slider.Draw(canvas);
    const ui::Rect r = s_epub_slider.PanelRect();
    viewer::ShowArea(r.x, r.y, r.w, r.h, refresh);
    s_epub_slider_drawn_us = esp_timer_get_time();
    s_epub_slider_stale = false;
}

void OpenEpubSlider() {
    s_epub_panel.Close();
    // Columns (right to left): the start on the right, as the comic reader.
    s_epub_slider.SetFirstOnLeft(!epub_view::BookVertical());
    s_epub_slider.SetLabel(EpubSliderLabel);
    s_epub_slider.SetCaption(EpubSliderCaption);
    s_epub_slider.SetButton("目次");
    s_epub_slider.Open(epub_view::Permille(), 1001);
    ShowEpubSlider(viewer::Refresh::Gl16);
    ESP_LOGI(TAG, "EPUB slider open at %d.%d%%", epub_view::Permille() / 10, epub_view::Permille() % 10);
}

void CloseEpubSlider() {
    const ui::Rect band = s_epub_slider.PanelRect();
    s_epub_slider.Close();
    if (epub_view::ComposeCurrent()) viewer::ShowArea(band.x, band.y, band.w, band.h, viewer::Refresh::Gc16);
    ESP_LOGI(TAG, "EPUB slider closed");
}

void OpenToc() {
    s_epub_slider.Close();
    s_epub_panel.Close();
    std::vector<ui::TocList::Entry> entries;
    int current = -1;
    epub_view::TocEntries(&entries, &current);
    s_toc.Open(entries, current);
    ShowToc(viewer::Refresh::Gl16);
    ESP_LOGI(TAG, "EPUB table of contents open: %d entries, current %d", static_cast<int>(entries.size()), current + 1);
}

void CloseToc() {
    s_toc.Close();
    epub_view::Redraw(viewer::Refresh::Gc16);
}

void EpubTurn(int delta) {
    if (!epub_view::Turn(delta)) return;
    if (s_epub_slider.IsOpen()) {
        // The slider drawn with the page shows the old share: its own update after.
        s_epub_slider.SetShown(epub_view::Permille());
        ShowEpubSlider(viewer::Refresh::Gl16);
    }
}

void HandleEpubSliderAction(ui::PageSlider::Action action) {
    using Action = ui::PageSlider::Action;
    switch (action) {
        case Action::None:
            return;
        case Action::Moved:
            s_epub_slider_stale = true; // drawn by the loop, spaced out
            return;
        case Action::Jump:
            ESP_LOGI(TAG, "EPUB slider: %d.%d%%", s_epub_slider.Target() / 10, s_epub_slider.Target() % 10);
            if (epub_view::GotoPermille(s_epub_slider.Target())) {
                s_epub_slider.SetShown(epub_view::Permille());
                ShowEpubSlider(viewer::Refresh::Gl16);
            } else {
                ShowEpubSlider(viewer::Refresh::Gl16);
            }
            return;
        case Action::Settled:
            ShowEpubSlider(viewer::Refresh::Gl16);
            return;
        case Action::Close: {
            // Closed by the slider: the page again under its band.
            const ui::Rect band = s_epub_slider.PanelRect();
            if (epub_view::ComposeCurrent()) viewer::ShowArea(band.x, band.y, band.w, band.h, viewer::Refresh::Gc16);
            ESP_LOGI(TAG, "EPUB slider closed");
            return;
        }
        case Action::Button:
            OpenToc();
            return;
    }
}

// The reader's panels and screens closed with their updates; false when none was open.
// The page on screen got its chapter laid out (shown before its page count,
// docs/epub-ja.md): the status bar's band alone drawn
// again, once nothing covers it (a panel, the slider, the table of contents,
// the frontlight panel: closing them draws the page with the count).
void PollEpubStatus() {
    if (!s_epub_reading || !epub_view::PollStatus()) return;
    if (s_light.IsOpen() || s_epub_panel.IsOpen() || s_epub_slider.IsOpen() || s_toc.IsOpen()) return;
    const ui::StatusBarStyle style = EpubStatusStyle();
    const ui::Rect band = ui::StatusBarRect(style);
    if (band.h == 0 || !style.page_count) {
        epub_view::DrawStatus();  // nothing of it on screen: the flag cleared
        return;
    }
    const int64_t t0 = esp_timer_get_time();
    if (!epub_view::DrawStatus()) return;
    const int64_t t1 = esp_timer_get_time();
    int update_ms = 0;
    viewer::ShowArea(band.x, band.y, band.w, band.h, viewer::Refresh::Gl16, viewer::WaveformSet::Full, &update_ms);
    const epub_view::PageStatus st = epub_view::ShownStatus();
    ESP_LOGI(TAG, "status bar drawn again: the chapter's pages are known (%d/%d, chapter %d/%d): drawn %d ms, GL16 %d ms",
             st.page + 1, st.page_count, st.chapter, st.chapter_count, static_cast<int>((t1 - t0) / 1000), update_ms);
}

bool CloseEpubOverlays() {
    if (s_mode != Mode::Epub) return false;
    if (s_toc.IsOpen()) {
        CloseToc();
    } else if (s_epub_panel.IsOpen()) {
        CloseEpubPanel();
    } else if (s_epub_slider.IsOpen()) {
        CloseEpubSlider();
    } else {
        return false;
    }
    return true;
}

// The page turn a stroke makes in a book (device settings "タップでページ送り"
// and "スワイプでページ送り" on or off). The direction is the book's: set in
// columns (right to left), the left half and a swipe to the right are the
// next page; set in lines, the right half and a swipe to the left.
int EpubTouchTurn(const ui::Gesture& g) {
    const bool columns = epub_view::BookVertical();
    if (g.kind == ui::GestureKind::Tap) {
        if (ds::Tap() == ds::TapTurn::None) return 0;
        const bool left = g.start_x < EPD_LOGICAL_W / 2;
        return left == columns ? +1 : -1;
    }
    if (ds::Get(ds::Setting::SwipeTurn) == 0) return 0;
    if (g.kind == ui::GestureKind::SwipeRight) return columns ? +1 : -1;
    if (g.kind == ui::GestureKind::SwipeLeft) return columns ? -1 : +1;
    return 0;
}

void HandleEpubReadingStroke(const ui::Gesture& g) {
    if (s_toc.IsOpen()) {
        if (g.kind == ui::GestureKind::Tap) {
            int index = -1;
            switch (s_toc.HitTest(g.start_x, g.start_y, &index)) {
                case ui::TocList::Hit::Back:
                    CloseToc();
                    return;
                case ui::TocList::Hit::Entry:
                    s_toc.Close();
                    ESP_LOGI(TAG, "EPUB table of contents: entry %d", index + 1);
                    if (!epub_view::GotoToc(index)) epub_view::Redraw(viewer::Refresh::Gc16);
                    return;
                case ui::TocList::Hit::None:
                    return;
            }
        } else if (g.kind == ui::GestureKind::SwipeLeft || g.kind == ui::GestureKind::SwipeRight) {
            if (s_toc.Turn(g.kind == ui::GestureKind::SwipeLeft ? +1 : -1)) ShowToc(viewer::Refresh::Gl16);
        }
        return;
    }
    if (s_epub_slider.IsOpen()) {
        // Sideways swipes on the page still turn it (the slider follows).
        const bool sideways = g.kind == ui::GestureKind::SwipeLeft || g.kind == ui::GestureKind::SwipeRight;
        if (sideways && !s_epub_slider.Dragging()) {
            const int delta = EpubTouchTurn(g);
            if (delta != 0) EpubTurn(delta);
        } else {
            HandleEpubSliderAction(s_epub_slider.TouchUp(g.end_x, g.end_y, g.kind == ui::GestureKind::SwipeDown));
        }
    } else if (s_epub_panel.IsOpen()) {
        if (g.kind == ui::GestureKind::Tap) {
            HandleEpubPanelTap(g.start_x, g.start_y);
        } else if (g.kind == ui::GestureKind::SwipeDown) {
            CloseEpubPanel();
        }
    } else if (g.kind == ui::GestureKind::SwipeDown && g.from_top_edge) {
        OpenLight();
    } else if (g.kind == ui::GestureKind::SwipeUp && g.from_bottom_edge) {
        OpenEpubPanel();
    } else if (g.kind == ui::GestureKind::Tap && ui::PageSlider::IsOpenStrip(g.start_y)) {
        OpenEpubSlider();
    } else {
        const int delta = EpubTouchTurn(g);
        if (delta != 0) EpubTurn(delta);
    }
}

void HandleEpubStroke(const ui::Gesture& g) {
    if (s_epub_reading) HandleEpubReadingStroke(g);
}

// The roles in the EPUB screens (the whole-device ones are done before, in DoRole()).
void EpubRole(ds::ButtonRole role) {
    using Role = ds::ButtonRole;
    switch (role) {
        case Role::Settings:
            OpenSettings();
            return;
        case Role::LightUp:
        case Role::LightDown:
            ChangeBrightness(role == Role::LightUp ? kBrightnessStep : -kBrightnessStep);
            return;
        case Role::Back:
            if (s_light.IsOpen()) {
                CloseLight(false);
            } else if (CloseEpubOverlays()) {
                // a panel, the slider or the table of contents closed
            } else {
                CloseEpubToList(); // the EPUB bookshelf at the book
            }
            return;
        case Role::Home:
            if (s_light.IsOpen()) {
                s_light.Close();
                light::SaveNow();
                DropLightUnder();
            }
            LeaveEpub();
            ShowHome(viewer::Refresh::Gc16);
            return;
        case Role::Redraw:
            if (!CloseOverlays()) RedrawEpub(viewer::Refresh::Gc16);
            return;
        case Role::Previous:
        case Role::Next: {
            const int delta = role == Role::Next ? +1 : -1;
            if (s_light.IsOpen()) {
                CloseLight(false);
            } else if (s_toc.IsOpen()) {
                if (s_toc.Turn(delta)) ShowToc(viewer::Refresh::Gl16);
            } else if (s_epub_panel.IsOpen()) {
                CloseEpubPanel();
            } else if (s_epub_reading) {
                EpubTurn(delta); // keeps an open slider in step
            }
            return;
        }
        default:
            return;
    }
}

void DoRole(ds::ButtonRole role) {
    using Role = ds::ButtonRole;
    if (role == Role::UsbDisk) {
        UsbDiskByKey(); // also while the disk is on: the way out
        return;
    }
    if (s_mode == Mode::Usb) return; // the card is the PC's
    if (role == Role::Screenshot) {
        // Any screen, the settings too: the framebuffer as it is. A pulse
        // when the file is written.
        // While reading, a note of how the page was made goes with it.
        if (screenshot::Save(s_mode == Mode::Reading ? viewer::ReaderPageNote() : nullptr)) Pulse();
        return;
    }
    if (role == Role::Sleep) {
        EnterSleep("key"); // from any screen, as the power key's sleep
        return;
    }
    if (role == Role::FullRefresh) {
        FullRefresh(); // whatever is on the screen, the settings too
        return;
    }
    if (s_shelf_menu.IsOpen()) {
        // The bookshelf's menu: back / home / redraw close it, the settings
        // open over it; page and light keys wait.
        if (role == Role::Back || role == Role::Home || role == Role::Redraw) {
            CloseShelfMenu();
        } else if (role == Role::Settings) {
            s_shelf_menu.Close(); // the settings cover the screen
            OpenSettings();
        }
        return;
    }
    if (s_mode == Mode::Settings) {
        // Keys in the settings: back / home / settings leave, page keys page the rows.
        if (role == Role::Back || role == Role::Home || role == Role::Settings) {
            CloseSettings();
        } else if ((role == Role::Previous || role == Role::Next) &&
                   s_settings.Turn(role == Role::Next ? +1 : -1)) {
            ShowSettings();
        }
        return;
    }
    if (s_mode == Mode::Epub) {
        EpubRole(role);
        return;
    }
    switch (role) {
        case Role::Settings:
            OpenSettings();
            return;
        case Role::None:
        case Role::Screenshot: // done above
        case Role::UsbDisk:
        case Role::FullRefresh:
        case Role::Sleep:
        case Role::Count:
            return;
        case Role::LightUp:
        case Role::LightDown:
            ChangeBrightness(role == Role::LightUp ? kBrightnessStep : -kBrightnessStep);
            return;
        case Role::Back:
            HandleBack();
            return;
        case Role::Redraw:
            if (!CloseOverlays()) RedrawCurrent();
            return;
        case Role::Previous:
        case Role::Next: {
            const int delta = role == Role::Next ? +1 : -1;
            if (s_light.IsOpen()) {
                CloseLight(false);
            } else if (s_mode == Mode::Reading) {
                if (s_panel.IsOpen()) {
                    ClosePanel();
                } else {
                    TurnPage(delta); // keeps an open slider in step
                }
            } else if (s_mode == Mode::Home) {
                HomeTurn(delta);
            } else if (s_mode == Mode::Books) {
                BooksTurn(delta);
            } else {
                ShelfTurn(delta);
            }
            return;
        }
        case Role::Home:
            GoHome();
            return;
    }
}

// A long press or a double tap (device settings "ボタンの長押し", "タッチ
// ボタンの長押し", "タッチボタンのダブルタップ"). In the settings, only the
// roles that leave them or act on the whole device: a held page key does
// not page the rows. `pulse`: a long press says so now (a double tap's
// second tap already did).
void DoGestureRole(ds::ButtonRole role, bool pulse) {
    using Role = ds::ButtonRole;
    if (role == Role::None) return;
    if (s_mode == Mode::Usb && role != Role::UsbDisk) return;
    if (s_mode == Mode::Settings && role != Role::Settings && role != Role::UsbDisk && role != Role::Screenshot &&
        role != Role::Sleep && role != Role::FullRefresh) {
        return;
    }
    if (pulse) Pulse();
    DoRole(role);
}

constexpr int64_t kLongPressUs = 800 * 1000; // a long press of any key...
// ...but kUsbHoldUs when its role is the USB disk: entered by mistake, it closes the book.
int64_t HoldUs(ds::ButtonRole role) {
    return role == ds::ButtonRole::UsbDisk ? kUsbHoldUs : kLongPressUs;
}
// The same for a key's long role, 0 when it has none (key_events::Press).
int64_t KeyHoldUs(ds::ButtonRole role) {
    return role == ds::ButtonRole::None ? 0 : HoldUs(role);
}

ds::Setting BezelSetting(BezelKey key) {
    switch (key) {
        case BezelKey::Home: return ds::Setting::RoleTouchHome;
        case BezelKey::Prev: return ds::Setting::RoleTouchPrev;
        default: return ds::Setting::RoleTouchNext;
    }
}

ds::Setting BezelLongSetting(BezelKey key) {
    switch (key) {
        case BezelKey::Home: return ds::Setting::LongTouchHome;
        case BezelKey::Prev: return ds::Setting::LongTouchPrev;
        default: return ds::Setting::LongTouchNext;
    }
}

ds::Setting BezelDoubleSetting(BezelKey key) {
    switch (key) {
        case BezelKey::Home: return ds::Setting::DoubleTouchHome;
        case BezelKey::Prev: return ds::Setting::DoubleTouchPrev;
        default: return ds::Setting::DoubleTouchNext;
    }
}

// ---- Settings screen (HOME long press by default) ----------------------------

// The clock for the settings' "日付と時刻" row: now, or where setting it
// starts when it never was (the build time).
void SetSettingsClock() {
    clock_fields::DateTime now;
    const bool valid = rtc_clock::Now(&now);
    s_settings.SetClock(valid, valid ? now : rtc_clock::BuildTime());
}

void ShowSettings() {
    ui::Canvas canvas(epd_hl_get_framebuffer(MetalioEpd_Hl()), epd_width(), epd_height());
    SetSettingsClock();
    s_settings.Draw(canvas);
    viewer::ShowFrame(nullptr, nullptr, viewer::Refresh::Gl16, viewer::WaveformSet::Trimmed);
}

void OpenSettings() {
    if (s_mode == Mode::Usb || s_mode == Mode::Settings) return;
    CloseOverlays();
    s_panel.Close();
    s_settings_back = s_mode;
    s_mode = Mode::Settings;
    s_settings.Open();
    ShowSettings();
    ESP_LOGI(TAG, "settings opened");
}

// Back to the screen under the settings, clean (GC16): the book's page, or
// the bookshelf (its folder may have changed).
// What closing the settings applies to the bookshelves and the home screen,
// without drawing (also before a sleep with the
// settings open): the folders read again (their thumbnails' tone too), the
// EPUB bookshelf's books looked for, the history read again.
void ApplySettingsToShelves() {
    if (ShelfRootPath() != s_shelf.Root()) {
        s_shelf.SetRoot(ShelfRootPath());
        s_shelf.ForgetCovers();
        s_shelf.Load(s_shelf.Root());
    } else if (!s_shelf.Reload()) {
        s_shelf.Load(s_shelf.Root());
    }
    // The EPUB bookshelf's folder may have changed, the thumbnails' tone too.
    if (EpubRootPath() != s_books.Root()) {
        s_books.SetRoot(EpubRootPath());
        s_books.ForgetCounts();
        s_books.Load(s_books.Root());
    }
    s_books.ForgetPictures();
    CheckBooksPresent();
    // The count may have changed, the history been cleared.
    HistoryChanged();
    LoadHome();
}

void CloseSettings() {
    if (s_mode != Mode::Settings) return;
    s_settings.Close();
    s_mode = s_settings_back;
    ESP_LOGI(TAG, "settings closed");
    // Over a book: the bookshelves follow when they are next entered.
    if (s_mode == Mode::Epub || s_mode == Mode::Reading) s_shelves_stale = true;
    if (s_mode == Mode::Epub) {
        epub_view::SetStatusPlace(EpubStatusPlace()); // a moved status bar: the text laid out again
        RedrawEpub(viewer::Refresh::Gc16); // the book's page, or the list
        return;
    }
    if (s_mode == Mode::Reading) {
        // The common quality values may have changed: a book without its
        // own settings takes them (pages made again when needed).
        viewer::ReaderApplySettings();
        return;
    }
    ApplySettingsToShelves();
    if (s_mode == Mode::Home && !s_home.Empty()) {
        ShowHomeScreen(viewer::Refresh::Gc16);
        return;
    }
    if (s_mode == Mode::Books) {
        EnterBooks(viewer::Refresh::Gc16);
        return;
    }
    s_mode = Mode::Shelf;
    ShowShelf(viewer::Refresh::Gc16, true);
}

// Folders at the top of the card, for "本棚のフォルダ" (the data folder and
// names starting with '.' left out).
// The SD card's top folders, and `current` first when it is not one of them
// (a folder that is gone, or deeper): the bookshelf's or the EPUB one's.
std::vector<std::string> ShelfFolderChoices(const std::string& current) {
    std::vector<std::string> folders;
    std::vector<shelf::Entry> entries;
    if (shelf::ListFolder(METALIO_SD_MOUNT_POINT, &entries)) {
        for (const shelf::Entry& e : entries) {
            if (e.dir && !e.name.empty() && e.name[0] != '.') folders.push_back("/" + e.name);
        }
    }
    if (std::find(folders.begin(), folders.end(), current) == folders.end()) folders.insert(folders.begin(), current);
    return folders;
}

void HandleSettingsAction(ui::SettingsScreen::Action action) {
    using Action = ui::SettingsScreen::Action;
    switch (action) {
        case Action::None: return;
        case Action::Close: CloseSettings(); return;
        case Action::Redraw: break;
        case Action::PopupChanged: {
            // A + / - in the date and time pop-up: the pop-up alone, without
            // a flash (as the frontlight panel's values).
            ui::Canvas canvas(epd_hl_get_framebuffer(MetalioEpd_Hl()), epd_width(), epd_height());
            s_settings.Draw(canvas);
            const ui::Rect r = s_settings.PopupArea();
            viewer::ShowArea(r.x, r.y, r.w, r.h, viewer::Refresh::Gl16);
            return;
        }
        case Action::ClockSet:
            if (!rtc_clock::Set(s_settings.ClockValue())) {
                s_settings.ShowMessage("日付と時刻", "時計に書き込めませんでした。");
            }
            break;
        case Action::ValueChanged:
            ESP_LOGI(TAG, "setting %s = %s", ds::Key(s_settings.ChangedSetting()),
                     ds::ValueLabel(s_settings.ChangedSetting(), ds::Get(s_settings.ChangedSetting())));
            // No key left for the settings: HOME's long press is again (shown on the redraw).
            if (ds::EnsureSettingsReachable()) ESP_LOGI(TAG, "no key opened the settings: HOME long press does again");
            if (!ds::Save(kDeviceSettingsFile)) ESP_LOGW(TAG, "device settings not saved");
            ApplyDeviceSettings();
            break;
        case Action::QualityChanged: {
            const reading_settings::Field field = s_settings.ChangedQuality();
            if (field == reading_settings::Field::Count) {
                ESP_LOGI(TAG, "common quality settings reset");
            } else {
                ESP_LOGI(TAG, "common quality: %s = %s", reading_settings::FieldLabel(field),
                         reading_settings::ValueLabel(field, reading_settings::GlobalValue(field)));
            }
            if (!viewer::ReaderSaveSettings()) ESP_LOGW(TAG, "common quality settings not saved");
            break;
        }
        case Action::FolderPicked:
            if (s_settings.PickedEpubFolder()) {
                if (ds::SetEpubShelfFolder(s_settings.PickedFolder())) {
                    ESP_LOGI(TAG, "EPUB bookshelf folder: %s", ds::EpubShelfFolder().c_str());
                    if (!ds::Save(kDeviceSettingsFile)) ESP_LOGW(TAG, "device settings not saved");
                }
            } else if (ds::SetShelfFolder(s_settings.PickedFolder())) {
                ESP_LOGI(TAG, "bookshelf folder: %s", ds::ShelfFolder().c_str());
                if (!ds::Save(kDeviceSettingsFile)) ESP_LOGW(TAG, "device settings not saved");
            }
            break;
        case Action::PickFolder: s_settings.ShowFolders(ShelfFolderChoices(ds::ShelfFolder()), ds::ShelfFolder()); break;
        case Action::PickEpubFolder:
            s_settings.ShowFolders(ShelfFolderChoices(ds::EpubShelfFolder()), ds::EpubShelfFolder(), true);
            break;
        case Action::About: {
            std::vector<ui::SettingsScreen::InfoLine> lines;
            for (const system_info::Item& item : system_info::About()) lines.push_back({item.label, item.value});
            s_settings.ShowInfo("このデバイスについて", lines);
            break;
        }
        case Action::ClearHistory: {
            const bool cleared = shelf::recent_books::Clear();
            const int covers = shelf::DeleteAllCovers();
            ESP_LOGI(TAG, "history cleared (%s), %d large covers", cleared ? "ok" : "failed", covers);
            s_settings.ShowMessage("履歴を消す", cleared ? "最近読んだ本の履歴を消しました。" : "消せませんでした。");
            break;
        }
        case Action::ClearCache: {
            PanelPower_Off(); // deleting takes a while: not with the rails the tap switched on
            const int removed = system_info::ClearReadingCache();
            char text[64];
            if (removed >= 0) {
                std::snprintf(text, sizeof(text), "%d 個のファイルを消しました。", removed);
            } else {
                std::snprintf(text, sizeof(text), "消せませんでした。");
            }
            ESP_LOGI(TAG, "reading cache cleared: %d files", removed);
            s_settings.ShowMessage("読書キャッシュの削除", text);
            break;
        }
    }
    ShowSettings();
}

// A touch key twice within kDoubleTapUs: its double tap role (HOME: a full
// refresh of the panel by default). A key with a double tap does its single
// role once that time has passed without a second tap (PollBezelTap()), or
// when another key or the screen is touched first; a key without one does
// it at once (no delay for PREV / NEXT page turns by default).
constexpr int64_t kDoubleTapUs = 400 * 1000;
BezelKey s_tap_key = BezelKey::None; // first tap of a possible double tap

bool BezelTapPending() {
    return s_tap_key != BezelKey::None;
}
int64_t s_tap_us = 0;

void FullRefresh() {
    ESP_LOGI(TAG, "full refresh");
    viewer::ShowFullRefresh();
}

// The waiting single tap does its role now.
void FlushBezelTap() {
    if (s_tap_key == BezelKey::None) return;
    const BezelKey key = s_tap_key;
    s_tap_key = BezelKey::None;
    if (s_mode != Mode::Usb && s_mode != Mode::Settings) DoRole(ds::Role(BezelSetting(key)));
}

void HandleBezelKey(BezelKey key) {
    const ds::ButtonRole double_role = ds::Role(BezelDoubleSetting(key));
    // On the USB disk only a double tap for the USB disk does anything.
    if (s_mode == Mode::Usb && double_role != ds::ButtonRole::UsbDisk) return;
    Pulse();
    if (s_mode == Mode::Settings) {
        if (key == BezelKey::Home) {
            CloseSettings();
        } else if (s_settings.Turn(key == BezelKey::Next ? +1 : -1)) {
            ShowSettings();
        }
        return;
    }
    if (double_role == ds::ButtonRole::None) {
        FlushBezelTap();
        DoRole(ds::Role(BezelSetting(key)));
        return;
    }
    const int64_t now = esp_timer_get_time();
    if (s_tap_key == key && now - s_tap_us < kDoubleTapUs) {
        s_tap_key = BezelKey::None;
        ESP_LOGI(TAG, "bezel key %s double tap: %s", BezelKeyName(key),
                 ds::ValueLabel(BezelDoubleSetting(key), static_cast<uint8_t>(double_role)));
        DoGestureRole(double_role, false);
        return;
    }
    FlushBezelTap(); // another key's tap was waiting
    s_tap_key = key;
    s_tap_us = now;
}

void PollBezelTap(int64_t now_us) {
    if (s_tap_key != BezelKey::None && now_us - s_tap_us >= kDoubleTapUs) FlushBezelTap();
}

// Power key click (device setting "電源ボタンの短押し", a ButtonRole as the
// other keys since 2026-11-25). As before: the roles for the whole device
// (sleep, USB disk, screenshot, full refresh) act from any screen; other
// roles close the settings, or a panel or slider over the screen, first.
// On the USB disk, as the other keys (DoRole(): the USB disk role only).
void HandlePowerClick() {
    using Role = ds::ButtonRole;
    const Role role = ds::Role(ds::Setting::PowerShort);
    const bool whole_device =
        role == Role::Sleep || role == Role::UsbDisk || role == Role::Screenshot || role == Role::FullRefresh;
    if (whole_device || s_mode == Mode::Usb) {
        DoRole(role);
        return;
    }
    if (s_mode == Mode::Settings) {
        CloseSettings();
        return;
    }
    if (CloseOverlays()) return;
    DoRole(role);
}

// Page turn a touch stroke makes while reading (device settings "タップで
// ページ送り", "スワイプでページ送り"); 0 = none. Right-to-left books by
// default: a tap on the left half, a swipe to the right is the next page;
// the tap's other half is the previous page.
int TouchTurn(const ui::Gesture& g) {
    if (g.kind == ui::GestureKind::Tap) {
        const ds::TapTurn tap = ds::Tap();
        if (tap == ds::TapTurn::None) return 0;
        const bool left = g.start_x < EPD_LOGICAL_W / 2;
        return left == (tap == ds::TapTurn::LeftNext) ? +1 : -1;
    }
    if (ds::Get(ds::Setting::SwipeTurn) == 0) return 0;
    if (g.kind == ui::GestureKind::SwipeRight) return +1;
    if (g.kind == ui::GestureKind::SwipeLeft) return -1;
    return 0;
}

void HandleReadingStroke(const ui::Gesture& g) {
    if (s_slider.IsOpen()) {
        // Sideways swipes on the page still turn it (the slider follows).
        const bool sideways = g.kind == ui::GestureKind::SwipeLeft || g.kind == ui::GestureKind::SwipeRight;
        if (sideways && !s_slider.Dragging()) {
            const int delta = TouchTurn(g);
            if (delta != 0) TurnPage(delta);
        } else {
            HandleSliderAction(s_slider.TouchUp(g.end_x, g.end_y, g.kind == ui::GestureKind::SwipeDown));
        }
    } else if (s_panel.IsOpen()) {
        if (g.kind == ui::GestureKind::Tap) {
            HandlePanelTap(g.start_x, g.start_y);
        } else if (g.kind == ui::GestureKind::SwipeDown) {
            ClosePanel();
        }
    } else if (g.kind == ui::GestureKind::SwipeDown && g.from_top_edge) {
        OpenLight();
    } else if (g.kind == ui::GestureKind::SwipeUp && g.from_bottom_edge) {
        OpenPanel();
    } else if (g.kind == ui::GestureKind::Tap && ui::PageSlider::IsOpenStrip(g.start_y)) {
        OpenSlider();
    } else {
        const int delta = TouchTurn(g);
        if (delta != 0) viewer::ReaderTurn(delta);
    }
}

void HandleShelfStroke(const ui::Gesture& g) {
    if (s_shelf_slider.IsOpen()) {
        // The slider up: a drag on it, a tap outside or a swipe down on it
        // closes it; left / right swipes on the shelf still turn its pages.
        if (g.kind == ui::GestureKind::SwipeDown && g.from_top_edge && !s_shelf_slider.Dragging()) {
            CloseShelfSlider();
            OpenLight();
            return;
        }
        const bool on_band = s_shelf_slider.PanelRect().Contains(g.start_x, g.start_y);
        const bool sideways = g.kind == ui::GestureKind::SwipeLeft || g.kind == ui::GestureKind::SwipeRight;
        if (!s_shelf_slider.Dragging() && sideways && !on_band) {
            ShelfTurn(g.kind == ui::GestureKind::SwipeLeft ? +1 : -1);
            return;
        }
        HandleShelfSliderAction(s_shelf_slider.TouchUp(g.end_x, g.end_y, g.kind == ui::GestureKind::SwipeDown));
        return;
    }
    if (g.kind == ui::GestureKind::SwipeDown && g.from_top_edge) {
        OpenLight();
    } else if (g.kind == ui::GestureKind::Tap) {
        ShelfTap(g.start_x, g.start_y);
    } else if (g.kind == ui::GestureKind::SwipeLeft) {
        // Sideways, as the page dots and the slider run (page 1 on the left;
        // 2026-11-26, up / down before): a swipe to the left is the next page.
        ShelfTurn(+1);
    } else if (g.kind == ui::GestureKind::SwipeRight) {
        ShelfTurn(-1);
    }
}

// Auto sleep and auto power-off (device settings "自動でスリープするまでの
// 時間", "自動で電源を切るまでの時間"): input resets both. The power-off time
// also does not run on external power.
int64_t s_last_input_us = 0;
int64_t s_off_from_us = 0; // the power-off time counts from here
int64_t s_ignore_power_until_us = 0; // a power click before this is the wake press
// After a light sleep's wake: every power click before this is ignored
// (the wake press, and more presses while the screen was still the sleep
// screen; 2026-11-26, one such press put the device straight back to sleep).
int64_t s_power_quiet_until_us = 0;
constexpr int64_t kWakeQuietUs = 800 * 1000; // after the first screen is up

void NoteInput() {
    s_last_input_us = esp_timer_get_time();
    s_off_from_us = s_last_input_us;
    s_input_us = s_last_input_us;
}

// On external power (USB cable: charging, or the gauge sees no discharge)
// the time does not run: nothing to save, and the serial port stays for
// development. The main loop's reading every second (ReadBattery()); before
// there is one (the power-off timer wake), the gauge is asked, at most every
// 30 s (I2C, main task only).
bool OnExternalPower(int64_t now_us) {
    static int64_t next_check = 0;
    static bool external = false;
    int cached_level = -1;
    bool cached_charging = false;
    bool cached_discharging = false;
    if (Bq27220Gauge::GetInstance().GetCachedBatteryLevel(cached_level, cached_charging, cached_discharging)) {
        external = cached_charging || !cached_discharging;
        return external;
    }
    if (now_us >= next_check) {
        next_check = now_us + 30 * 1000 * 1000;
        int level = -1;
        bool charging = false;
        bool discharging = false;
        external = Bq27220Gauge::GetInstance().GetBatteryLevel(level, charging, discharging) &&
                   (charging || !discharging);
    }
    return external;
}

void PollAutoPowerOff(int64_t now_us) {
    const int minutes = ds::AutoPowerOffMinutes();
    if (minutes <= 0 || s_mode == Mode::Usb || OnExternalPower(now_us)) {
        s_off_from_us = now_us; // counts from when it applies again
        return;
    }
    if (now_us - s_off_from_us < static_cast<int64_t>(minutes) * 60 * 1000 * 1000) return;
    ESP_LOGI(TAG, "no input for %d min: powering off", minutes);
    PowerOffSafely();
}

// ---- Sleep (deep_sleep.h) ----------------------------------------------------

// Sleep screen: ComInkOS's default one (the picture).
void ShowSleepScreen() {
    ShowLogoScreen(ui::SleepMark::Sleep);
}

// "スリープ画面" = 表紙 (docs/power-ja.md): the last book's first
// page over the whole screen, a small mark in the bottom right corner (the
// moon and "Sleep", ui/sleep_badge.h).
constexpr uint8_t kSleepScreenCover = 2;
constexpr int kCoverTimeoutMs = 5000; // making the first page; then the picture

// While a book is open (before it closes): its first page into the
// framebuffer, as for reading (from the page store when it is there).
bool ComposeCoverFromBook() {
    if (!MetalioEpd_Ready() || !viewer::ReaderIsOpen()) return false;
    const int64_t t0 = esp_timer_get_time();
    const bool ok = viewer::ReaderComposePage(0, kCoverTimeoutMs);
    ESP_LOGI(TAG, "cover %s (%d ms)", ok ? "made" : "not made", static_cast<int>((esp_timer_get_time() - t0) / 1000));
    return ok;
}

// The open book's cover into the framebuffer: a comic's first page, an
// EPUB's cover picture or its text cover (stage E4). False with no book open.
bool ComposeCoverOfOpenBook() {
    if (viewer::ReaderIsOpen()) return ComposeCoverFromBook();
    if (!MetalioEpd_Ready() || !epub_view::IsOpen()) return false;
    return shelf::epub_books::ComposeCover(epub_view::BookPath(), epd_hl_get_framebuffer(MetalioEpd_Hl()));
}

// The cover in the framebuffer, the mark over it (the sleep's, or the
// power off's on the power-off screen), every pixel driven.
// The cover sleep screen on the panel: set when it is shown
// before a sleep, with the framebuffer's CRC then; a later power-off timer
// relabels it only when the framebuffer is still that one.
bool s_sleep_cover_shown = false;
uint32_t s_sleep_cover_crc = 0;

uint32_t FramebufferCrc() {
    return esp_rom_crc32_le(0, epd_hl_get_framebuffer(MetalioEpd_Hl()), viewer::FrameBytes());
}

// The power-off timer over the cover sleep screen (light sleep: the
// framebuffer still holds it; deep sleep: the RTC note says the panel shows
// it, the framebuffer is new). The power-off mark in the sleep mark's own
// rectangle, only the pixels of the symbol and the word that differ changed
// (ui::RelabelSleepBadge()); an area update drives just those, the cover
// around untouched. A small GC16.
bool ShowPowerOffOverSleepCover() {
    if (!MetalioEpd_Ready()) return false;
    EpdiyHighlevelState* hl = MetalioEpd_Hl();
    const size_t bytes = viewer::FrameBytes();
    uint8_t* scratch_frame = static_cast<uint8_t*>(heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM));
    if (scratch_frame == nullptr) return false;
    ui::Canvas front(epd_hl_get_framebuffer(hl), epd_width(), epd_height());
    ui::Canvas back(epd_hl_get_back_framebuffer(hl), epd_width(), epd_height());
    ui::Canvas scratch(scratch_frame, epd_width(), epd_height());
    const ui::Rect r = ui::RelabelSleepBadge(front, back, scratch, ui::SleepMark::PowerOff);
    heap_caps_free(scratch_frame);
    int update_ms = 0;
    const bool ok = viewer::ShowArea(r.x, r.y, r.w, r.h, viewer::Refresh::Gc16, viewer::WaveformSet::Full, &update_ms);
    ESP_LOGI(TAG, "power-off screen: the sleep cover's label relabelled (%s, %d ms)", ok ? "ok" : "failed",
             update_ms);
    return ok;
}

void ShowCoverScreen(ui::SleepMark mark) {
    ui::Canvas canvas(epd_hl_get_framebuffer(MetalioEpd_Hl()), epd_width(), epd_height());
    ui::DrawSleepBadge(canvas, mark);
    viewer::ShowFullRefresh();
    ESP_LOGI(TAG, "%s screen: cover", mark == ui::SleepMark::Sleep ? "sleep" : "power-off");
}

bool CoverScreenChosen() {
    return ds::Get(ds::Setting::SleepScreen) == kSleepScreenCover;
}

// The power-off timer for the sleep: what is left of the auto power-off
// time (all of it on external power, where it does not run).
uint64_t SleepPowerOffUs(int minutes, bool external, int64_t now_us) {
    if (minutes <= 0) return 0;
    const int64_t full = static_cast<int64_t>(minutes) * 60 * 1000 * 1000;
    const int64_t left = external ? full : full - (now_us - s_off_from_us);
    return static_cast<uint64_t>(std::max<int64_t>(left, 10 * 1000 * 1000));
}

// External power now, from the gauge's current (charging, or not
// discharging: the same line as GetBatteryLevel()'s); OnExternalPower()
// when it cannot be read. For the power-off timer's wake, where the cached
// level is from before the sleep (or not there yet after a start).
bool ExternalPowerNow() {
    int16_t ma = 0;
    if (Bq27220Gauge::GetInstance().ReadCurrentMa(ma)) return ma >= -5;
    return OnExternalPower(esp_timer_get_time());
}

// The BH1098's background query (first seconds after a start) ends before
// the sleep: the chip is not asked while asleep, and an exchange cut short
// would read as a chip that needs its power reset.
void WaitBh1098Query() {
    const int64_t until = esp_timer_get_time() + 6 * 1000 * 1000;
    while (s_bh1098_query && esp_timer_get_time() < until) {
        PollBh1098Query();
        if (s_bh1098_query) vTaskDelay(pdMS_TO_TICKS(50));
    }
}

// The sleep began on the home screen (a wake without a book goes back there).
bool s_sleep_from_home = false;
// ... on the EPUB bookshelf (stage E4).
bool s_sleep_from_books = false;

// The screen shown, for the log.
const char* ScreenName() {
    switch (s_mode) {
        case Mode::Reading: return "book page";
        case Mode::Home: return "home";
        case Mode::Usb: return "USB disk";
        case Mode::Settings: return "settings";
        case Mode::Epub: return "EPUB book";
        case Mode::Books: return "EPUB bookshelf";
        default: return "bookshelf";
    }
}

// ---- The screen kept for a light sleep's wake ----------------------------
//
// docs/power-ja.md: before the sleep, the page on screen
// (without the status bar, from the read-ahead) or the bookshelf goes into a
// PSRAM frame of its own; at the wake it goes on the panel first (the status
// bar or the header drawn with the values now, a full GC16), and only then
// is the book opened again, without an update. The framebuffer is not used
// for it before the sleep: the cover sleep screen's CRC (the power-off
// timer's relabel) stays as it was.
uint8_t* s_kept_frame = nullptr;
kept_screen::Meta s_kept;
constexpr int kKeepPageTimeoutMs = 300; // the page not ready by then: nothing kept

uint32_t KeptFrameCrc() {
    return esp_rom_crc32_le(0, s_kept_frame, viewer::FrameBytes());
}

void DropKeptScreen() {
    heap_caps_free(s_kept_frame);
    s_kept_frame = nullptr;
    s_kept = kept_screen::Meta{};
}

// In EnterSleep(), the panels closed, before the cover is made (it moves the
// read-ahead) and before the book closes. The bookshelf is drawn into the
// kept frame afresh (the framebuffer may hold the settings screen, a panel
// or a menu): the screen the wake goes to in any case.
void KeepScreenForWake() {
    DropKeptScreen();
    if (s_mode != Mode::Reading && s_mode != Mode::Shelf && s_mode != Mode::Home && s_mode != Mode::Epub &&
        s_mode != Mode::Books) {
        return;
    }
    const int64_t t0 = esp_timer_get_time();
    s_kept_frame = static_cast<uint8_t*>(heap_caps_malloc(viewer::FrameBytes(), MALLOC_CAP_SPIRAM));
    if (s_kept_frame == nullptr) {
        ESP_LOGW(TAG, "no screen kept for the wake: no memory");
        return;
    }
    kept_screen::Meta meta;
    if (s_mode == Mode::Reading) {
        if (!viewer::ReaderIsOpen() || !viewer::ReaderKeepPage(s_kept_frame, kKeepPageTimeoutMs)) {
            ESP_LOGI(TAG, "no screen kept for the wake: the page is not ready");
            DropKeptScreen();
            return;
        }
        meta.kind = kept_screen::Kind::Book;
        meta.book = viewer::ReaderBookPath();
        meta.page = viewer::ReaderPage();
        meta.half = viewer::ReaderHalf();
        meta.split = viewer::ReaderPageSplit();
        meta.page_count = viewer::ReaderPageCount();
        meta.waveforms = static_cast<uint8_t>(viewer::ReaderWaveforms());
    } else if (s_mode == Mode::Epub) {
        // The page with its status bar as it is (the overlays closed above);
        // the wake opens the book under it (stage E4).
        if (!epub_view::IsOpen() || !epub_view::ComposeCurrent()) {
            ESP_LOGI(TAG, "no screen kept for the wake: no EPUB page");
            DropKeptScreen();
            return;
        }
        std::memcpy(s_kept_frame, epd_hl_get_framebuffer(MetalioEpd_Hl()), viewer::FrameBytes());
        meta.kind = kept_screen::Kind::EpubPage;
        meta.book = epub_view::BookPath();
        meta.page_crc = epub_view::ShownPageCrc();
    } else if (s_mode == Mode::Books) {
        ui::Canvas canvas(s_kept_frame, epd_width(), epd_height());
        DrawBooks(canvas);
        meta.kind = kept_screen::Kind::Books;
    } else if (s_mode == Mode::Home) {
        ui::Canvas canvas(s_kept_frame, epd_width(), epd_height());
        s_home.SetBattery(s_battery_level, s_battery_charging);
        SetShelfClock();
        s_home.Draw(canvas);
        meta.kind = kept_screen::Kind::Home;
    } else {
        ui::Canvas canvas(s_kept_frame, epd_width(), epd_height());
        s_shelf.SetBattery(s_battery_level, s_battery_charging);
        SetShelfClock();
        s_shelf.Draw(canvas);
        meta.kind = kept_screen::Kind::Shelf;
    }
    meta.crc = KeptFrameCrc();
    s_kept = meta;
    const int ms = static_cast<int>((esp_timer_get_time() - t0) / 1000);
    if (meta.kind == kept_screen::Kind::Book) {
        ESP_LOGI(TAG, "screen kept for the wake: page %d/%d%s (%d ms)", meta.page + 1, meta.page_count,
                 meta.half != 0 ? " (second half)" : "", ms);
    } else {
        ESP_LOGI(TAG, "screen kept for the wake: the %s (%d ms)",
                 meta.kind == kept_screen::Kind::Home       ? "home screen"
                 : meta.kind == kept_screen::Kind::EpubPage ? "EPUB page"
                 : meta.kind == kept_screen::Kind::Books    ? "EPUB bookshelf"
                                                            : "bookshelf",
                 ms);
    }
}

// At the wake: the kept screen on the panel, when it is there, unchanged,
// and the screen the wake goes to. False: nothing shown (the wake opens the
// book or draws the bookshelf as before). The kept frame stays for the
// comparison after the book opens (the caller drops it).
bool ShowKeptScreen(const std::string& book) {
    const bool there = s_kept_frame != nullptr;
    const char* why = kept_screen::WhyNotShown(s_kept, there, there ? KeptFrameCrc() : 0, book);
    if (why[0] != '\0') {
        if (s_kept.kind != kept_screen::Kind::None) ESP_LOGW(TAG, "kept screen not used: %s", why);
        return false;
    }
    uint8_t* fb = epd_hl_get_framebuffer(MetalioEpd_Hl());
    std::memcpy(fb, s_kept_frame, viewer::FrameBytes());
    int update_ms = 0;
    bool ok = false;
    if (s_kept.kind == kept_screen::Kind::Book) {
        DrawReadingStatus(fb, s_kept.page, s_kept.page_count, s_kept.book.c_str());
        ok = viewer::ShowFrame(nullptr, &update_ms, viewer::Refresh::Gc16,
                               static_cast<viewer::WaveformSet>(s_kept.waveforms));
    } else if (s_kept.kind == kept_screen::Kind::EpubPage) {
        // Its status bar as it was; the book's own after it opens (OpenEpubUnderKeptPage()).
        // The full waveform, as the EPUB pages (epub_view.cc Show()).
        ok = viewer::ShowFrame(nullptr, &update_ms, viewer::Refresh::Gc16, viewer::WaveformSet::Full);
    } else {
        ui::Canvas canvas(fb, epd_width(), epd_height());
        s_shelf.SetBattery(s_battery_level, s_battery_charging);
        s_home.SetBattery(s_battery_level, s_battery_charging);
        s_books.SetBattery(s_battery_level, s_battery_charging);
        SetShelfClock();
        if (s_kept.kind == kept_screen::Kind::Home) {
            s_home.DrawHeader(canvas);
        } else if (s_kept.kind == kept_screen::Kind::Books) {
            s_books.DrawHeader(canvas);
        } else {
            s_shelf.DrawHeader(canvas);
        }
        ok = viewer::ShowFrame(nullptr, &update_ms, viewer::Refresh::Gc16, viewer::WaveformSet::Trimmed);
    }
    ESP_LOGI(TAG, "kept screen shown (%s, GC16 %d ms%s)",
             s_kept.kind == kept_screen::Kind::Book       ? "book page"
             : s_kept.kind == kept_screen::Kind::Home     ? "home screen"
             : s_kept.kind == kept_screen::Kind::EpubPage ? "EPUB page"
             : s_kept.kind == kept_screen::Kind::Books    ? "EPUB bookshelf"
                                                          : "bookshelf",
             update_ms, ok ? "" : ", failed");
    return ok; // failed: the usual path draws it all again
}

// The book behind the kept page, opened without an update; redrawn when the
// reader's page is not the one on the panel. Not opened: the bookshelf over
// it (as OpenBook()).
void OpenBookUnderKeptPage(const std::string& book) {
    PanelPower_Off(); // as OpenBook(): a wait begins
    shelf::thumb_worker::Pause();
    s_shelf.DropPrepared(); // (EnterSleep() dropped them already; as OpenBook())
    s_home.DropPrepared();
    ESP_LOGI(TAG, "resuming %s under the kept page (light sleep)", book.c_str());
    viewer::QuietOpen opened;
    if (!viewer::ReaderOpenQuiet(book.c_str(), s_kept_frame, &opened)) {
        ESP_LOGW(TAG, "could not open %s", book.c_str());
        viewer::ReaderClose();
        EnterShelf(book);
        return;
    }
    s_mode = Mode::Reading;
    shelf::last_book::Record(book, OpenedStamp(), ds::RecentBooksMax());
    HistoryChanged();
    if (kept_screen::SameScreen(s_kept, opened.page, opened.half, opened.taken, opened.crc)) {
        ESP_LOGI(TAG, "kept page: the book's page as it is");
        return;
    }
    ESP_LOGW(TAG, "kept page differs from the book's (page %d%s, %s): redrawn", opened.page + 1,
             opened.half != 0 ? "b" : "", opened.taken ? "another frame" : "not taken");
    viewer::ReaderRedraw();
}

// The EPUB behind the kept page (stage E4): opened without an update when
// its first page is the kept one; then the status bar's band alone (its
// clock, battery). Not opened: the EPUB bookshelf at it.
void OpenEpubUnderKeptPage(const std::string& book) {
    PanelPower_Off();
    shelf::thumb_worker::Pause();
    s_shelf.DropPrepared(); // (EnterSleep() dropped them already; as OpenEpub())
    s_home.DropPrepared();
    DropEpubOverlays();
    s_mode = Mode::Epub;
    ESP_LOGI(TAG, "resuming %s under the kept page (light sleep)", book.c_str());
    bool same = false;
    epub_view::QuietOpen quiet;
    quiet.page_crc = s_kept.page_crc;
    quiet.same = &same;
    std::string message;
    epub_view::SetStatusPlace(EpubStatusPlace());
    if (epub_view::Open(book, &message, &quiet) != epub_view::OpenResult::Ok) {
        ShowEpubNotOpened(message);
        EnterBooks(viewer::Refresh::Gc16, book);
        return;
    }
    EpubOpened(book);
    if (!same) return; // shown again by Open()
    const ui::Rect band = ui::StatusBarRect(EpubStatusStyle());
    if (band.h > 0) {
        int update_ms = 0;
        viewer::ShowArea(band.x, band.y, band.w, band.h, viewer::Refresh::Gl16, viewer::WaveformSet::Full, &update_ms);
        ESP_LOGI(TAG, "kept EPUB page: the book's page as it is; status bar drawn again (GL16 %d ms)", update_ms);
    }
}

// Back from a light sleep (docs/power-ja.md): what a
// start does after BringUp(), for what the sleep changed. The board is back
// (light_sleep::Sleep()); the memory, the settings and the bookshelf's list
// were kept. The book reopened (or the bookshelf), with a full refresh as
// at a start; the light as at a start (起動時にライトを戻す).
void ResumeAfterLightSleep(const std::string& book, const light_sleep::Result& slept) {
    const int64_t wake_us = esp_timer_get_time() - slept.restore_us;
    // The sleep's card record goes, as at a start (a reset from here on
    // starts on the bookshelf, as after a start).
    resume_book::Take();
    s_sleep_cover_shown = false; // the screen changes now
    // esp_timer went on through the sleep: idle times count from the wake,
    // whose press is input; its release is not a click.
    NoteInput();
    // The gauge's level: measured again (its filter would take the time
    // asleep as one step), the old one shown until then.
    Bq27220Gauge::GetInstance().ResetFilter();
    s_battery_fails = 0;
    light::Load(ds::Get(ds::Setting::LightOnAtBoot) != 0);
    // Stage 3a: the screen kept before the sleep first, then the book.
    const bool kept = ShowKeptScreen(book);
    const int64_t first_shown_us = esp_timer_get_time();
    int64_t opened_us = 0;
    if (kept && s_kept.kind == kept_screen::Kind::Book) {
        OpenBookUnderKeptPage(book);
        opened_us = esp_timer_get_time();
    } else if (kept && s_kept.kind == kept_screen::Kind::EpubPage) {
        OpenEpubUnderKeptPage(book);
        opened_us = esp_timer_get_time();
    } else if (kept && s_kept.kind == kept_screen::Kind::Home) {
        s_mode = Mode::Home;
        HomeShown(); // the thumbnail worker again
    } else if (kept && s_kept.kind == kept_screen::Kind::Books) {
        s_mode = Mode::Books;
        BooksShown(true); // the thumbnail worker again
    } else if (kept) {
        s_mode = Mode::Shelf;
        ShelfShown(true); // the thumbnail worker again
    } else if (!book.empty()) {
        ESP_LOGI(TAG, "resuming %s (light sleep)", book.c_str());
        OpenAnyBook(book); // back to its bookshelf when it cannot be opened
        opened_us = esp_timer_get_time();
    } else if (s_sleep_from_home) {
        ShowHome(viewer::Refresh::Gc16, false); // the bookshelf when the history went empty
    } else if (s_sleep_from_books) {
        EnterBooks(viewer::Refresh::Gc16);
    } else {
        s_mode = Mode::Shelf;
        ShowShelf(viewer::Refresh::Gc16, true);
    }
    DropKeptScreen();
    const int64_t shown_us = kept ? first_shown_us : esp_timer_get_time();
    // Power presses while the device woke (the screen still the sleep
    // screen) and for a moment after are not new requests: dropped. A press
    // still held is the wake press (or a new one): its release is ignored
    // once, within 3 s. The power key held 3 s still powers off (its own
    // path, MetalioKeys_TakeShutdownPulse()).
    int dropped = 0;
    while (MetalioKeys_TakePowerClick()) ++dropped;
    s_power_quiet_until_us = shown_us + kWakeQuietUs;
    s_ignore_power_until_us = MetalioKeys_IsDown(kKeyPower) ? shown_us + 3 * 1000 * 1000 : 0;
    if (dropped > 0) ESP_LOGI(TAG, "%d power click(s) during the wake: ignored", dropped);
    // "kept frame": shown first, the book opened after (stage 3a);
    // "opened": the book opened and its page shown in one.
    const int64_t done_us = esp_timer_get_time();
    ESP_LOGI(TAG,
             "wake timing (light sleep%s, %s, %s): slept %lld s | from the wake: board back %lld, shown %lld, "
             "book open %lld, done %lld ms (%s) | SD %s, %d tries",
             slept.cancelled ? " cancelled" : "", ScreenName(), kept ? "kept frame" : "opened", static_cast<long long>(slept.slept_us / 1000000),
             static_cast<long long>(slept.restore_us / 1000), static_cast<long long>((shown_us - wake_us) / 1000),
             static_cast<long long>(opened_us ? (opened_us - wake_us) / 1000 : 0),
             static_cast<long long>((done_us - wake_us) / 1000), esp_err_to_name(slept.err),
             slept.sd_ok ? "mounted" : "NOT MOUNTED", slept.sd_tries);
    if (!slept.sd_ok) {
        // No card until the next start: the books and the records are not reachable.
        ESP_LOGE(TAG, "the SD card was not mounted again after the light sleep (%d tries)", slept.sd_tries);
    }
}

// A line about the sleep on the card (READER_DATA_DIR/sleep_log.txt): what
// the serial port misses around a sleep (a light sleep not entered, the
// deep sleep instead, a cancel). Kept small: started again past 16 KB.
constexpr const char* kSleepLogFile = READER_DATA_DIR "/sleep_log.txt";
constexpr long kSleepLogMaxBytes = 16 * 1024;

void NoteSleepEvent(const char* format, ...) __attribute__((format(printf, 1, 2)));
void NoteSleepEvent(const char* format, ...) {
    char text[200];
    va_list args;
    va_start(args, format);
    std::vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    ESP_LOGI(TAG, "sleep log: %s", text);
    if (!MetalioSd_Ok()) return;
    struct stat st = {};
    const bool big = stat(kSleepLogFile, &st) == 0 && st.st_size > kSleepLogMaxBytes;
    FILE* f = std::fopen(kSleepLogFile, big ? "w" : "a");
    if (f == nullptr) return;
    char when[32] = "-";
    clock_fields::DateTime now;
    if (rtc_clock::Now(&now)) {
        std::snprintf(when, sizeof(when), "%04d-%02d-%02d %02d:%02d", now.year, now.month, now.day, now.hour,
                      now.minute);
    }
    std::fprintf(f, "%s (%lld s after the start): %s\n", when,
                 static_cast<long long>(esp_timer_get_time() / 1000000), text);
    std::fclose(f);
}

// Light sleep until the power key, or until the power-off timer: then off
// (as FinishTimerWake()), or asleep again on external power. Returns true
// after the power key's wake (the app goes on), false when the light sleep
// could not be armed (the board is back; the caller deep sleeps instead).
bool LightSleepAndWake(const std::string& book, uint64_t off_us, int minutes) {
    for (;;) {
        const light_sleep::Result slept = light_sleep::Sleep(off_us, true);
        if (slept.cancelled) {
            // The power key while going to sleep: awake again, as after a wake.
            NoteSleepEvent("light sleep cancelled by the power key (%s)", slept.why);
            ResumeAfterLightSleep(book, slept);
            return true;
        }
        if (!slept.entered) {
            ESP_LOGW(TAG, "light sleep not armed (%s, %s): deep sleep instead", slept.why,
                     esp_err_to_name(slept.err));
            NoteSleepEvent("light sleep not entered (%s, %s): deep sleep instead", slept.why,
                           esp_err_to_name(slept.err));
            return false;
        }
        if (slept.wake == light_sleep::Wake::Timer) {
            if (minutes > 0 && ExternalPowerNow()) {
                ESP_LOGI(TAG, "power-off timer on external power: sleeping again");
                off_us = SleepPowerOffUs(minutes, true, esp_timer_get_time());
                continue;
            }
            ESP_LOGI(TAG, "power-off timer ran out while asleep: powering off");
            // The cover sleep screen relabelled when the framebuffer is still it.
            const bool over_cover = s_sleep_cover_shown && FramebufferCrc() == s_sleep_cover_crc;
            if (s_sleep_cover_shown && !over_cover) ESP_LOGW(TAG, "sleep cover changed: the power-off picture");
            PowerOffSafely(true, true, over_cover); // the book recorded before the sleep is opened at the next start
            for (;;) vTaskDelay(portMAX_DELAY);
        }
        ResumeAfterLightSleep(book, slept);
        return true;
    }
}

// Save everything, show the sleep screen and sleep. A light sleep: the power
// key brings the book that was open back (EnterSleep() returns); a deep
// sleep: the device starts again on it. Not from the USB disk.
void EnterSleep(const char* why) {
    if (s_mode == Mode::Usb) return;
    s_sleep_from_home = false;
    s_sleep_from_books = false;
    ESP_LOGI(TAG, "sleep (%s)", why);
    WaitBh1098Query();
    if (s_mode == Mode::Settings) {
        s_settings.Close();
        s_mode = s_settings_back;
        // As CloseSettings() leaves them, before the screen under the
        // settings is kept for the wake (KeepScreenForWake() draws it). Over
        // a book: closed before the sleep and opened again at the wake, with
        // the settings then.
        if (s_mode != Mode::Reading && s_mode != Mode::Epub) {
            ApplySettingsToShelves();
            if (s_mode == Mode::Home && s_home.Empty()) s_mode = Mode::Shelf; // the history cleared
        }
        ESP_LOGI(TAG, "settings closed for the sleep");
    }
    s_light.Close();
    s_slider.Close();
    s_panel.Close();
    s_shelf_menu.Close();
    s_shelf_slider.Close();
    s_books_slider.Close();
    s_shelf.DropPrepared(); // drawn again after the wake
    s_home.DropPrepared();
    DropEpubOverlays(); // an EPUB stays open: its cover, its page kept; closed with the card (stage E4)
    if (s_mode == Mode::Epub && !epub_view::IsOpen()) s_mode = Mode::Books;
    s_sleep_from_home = s_mode == Mode::Home; // (the settings closed above: the screen under them)
    s_sleep_from_books = s_mode == Mode::Books;
    // The screen the wake shows first (stage 3a), before the cover moves the
    // read-ahead and before the book closes.
    if (ds::Get(ds::Setting::SleepMode) != 0) KeepScreenForWake();
    // The cover: made from the open book before it closes. From the
    // bookshelf, and whenever it cannot be made, the picture (a cover kept from
    // an earlier sleep would not be the book read last).
    const bool want_cover = CoverScreenChosen();
    const bool cover = want_cover && ComposeCoverOfOpenBook();
    const std::string book = TidyBeforeCardLoss(); // opened again at the wake
    // Also on the card: the RTC note is lost to a flat battery or a reset,
    // and the power-off timer may end the sleep (FinishTimerWake()).
    if (!book.empty()) {
        resume_book::Record(book);
    } else {
        resume_book::Clear();
    }
    const int64_t now = esp_timer_get_time();
    const int minutes = ds::AutoPowerOffMinutes();
    const uint64_t off_us = SleepPowerOffUs(minutes, OnExternalPower(now), now);
    if (cover) {
        ShowCoverScreen(ui::SleepMark::Sleep);
        s_sleep_cover_crc = FramebufferCrc();
    } else {
        ShowSleepScreen();
    }
    s_sleep_cover_shown = cover;
    // The diagnostic records before the card goes (the sleep screen is up, the panel off).
    diag::Flush("sleep");
    // Light sleep (device.txt sleepMode=1, the default); the deep sleep
    // when it is chosen or the light sleep could not be armed.
    if (ds::Get(ds::Setting::SleepMode) != 0 && LightSleepAndWake(book, off_us, minutes)) return;
    DropKeptScreen(); // the deep sleep starts again from nothing
    if (ds::Get(ds::Setting::SleepMode) == 0) NoteSleepEvent("deep sleep (sleepMode=0)");
    deep_sleep::Enter(book, off_us, minutes, cover, s_sleep_from_home, s_sleep_from_books);
}

void PollAutoSleep(int64_t now_us) {
    const int minutes = ds::AutoSleepMinutes();
    if (minutes <= 0 || s_mode == Mode::Usb) {
        s_last_input_us = now_us;
        return;
    }
    if (now_us - s_last_input_us < static_cast<int64_t>(minutes) * 60 * 1000 * 1000) return;
    ESP_LOGI(TAG, "no input for %d min: sleeping", minutes);
    EnterSleep("auto");
}

// Started by the power-off timer while asleep: power off, or (on external
// power, where the time does not run) sleep again for the whole time. The
// panel still shows the sleep screen; the light stays off.
[[noreturn]] void FinishTimerWake() {
    const int64_t now = esp_timer_get_time();
    if (ExternalPowerNow() && s_wake.power_off_minutes > 0) {
        ESP_LOGI(TAG, "power-off timer on external power: sleeping again");
        deep_sleep::Enter(s_wake.book, SleepPowerOffUs(s_wake.power_off_minutes, true, now),
                          s_wake.power_off_minutes, s_wake.cover, s_wake.home, s_wake.books);
    }
    ESP_LOGI(TAG, "power-off timer ran out while asleep: powering off");
    PowerOffSafely(true, true, s_wake.cover); // the book EnterSleep() recorded is opened at the next start
    for (;;) vTaskDelay(portMAX_DELAY);
}

// The keys with a short and a long role (BOOT, VOL+, VOL-; kKeyPower has its own).
constexpr int kRoleKeys = 3;
const ds::Setting kKeyShort[kRoleKeys] = {ds::Setting::RoleBoot, ds::Setting::RoleVolumeUp,
                                          ds::Setting::RoleVolumeDown};
const ds::Setting kKeyLong[kRoleKeys] = {ds::Setting::LongBoot, ds::Setting::LongVolumeUp,
                                         ds::Setting::LongVolumeDown};

// No input for this long before the diagnostic records are written (diag::Poll()).
constexpr int64_t kDiagQuietUs = 3 * 1000 * 1000;

void MainLoop() {
    bool key_down[kKeyCount] = {};
    // A press of a role key (key_events.h): when it went down, whether its
    // short role waits for the release, whether its long role was done.
    key_events::Press press[kRoleKeys];
    bool touch_down = false;
    BezelKey bezel = BezelKey::None; // the stroke started on a bezel key
    int64_t touch_down_us = 0;
    bool bezel_long_done = false; // this bezel key press already did its long press
    // A book held on the bookshelf: looked at once (kLongPressUs); its menu
    // opened (the release then does nothing).
    bool shelf_hold_checked = false;
    bool shelf_hold_done = false;
    // app_main logs the status once right before the loop starts.
    int64_t next_status = esp_timer_get_time() + kStatusPeriodUs;
    int64_t next_battery = esp_timer_get_time() + kBatteryPeriodUs;

    for (;;) {
        diag::SetScreen(ScreenName()); // for a failed power-up's record
        PollBh1098Query();
        light_sleep::ReportReset(); // the previous boot's sleep trace again (10, 30, 60 s)
        if (MetalioKeys_TakeShutdownPulse()) {
            // Power held 3 s: off now, while it is still held (the vibration
            // says so; the rails may only drop once it is let go).
            Pulse();
            PowerOffSafely();
        }
        // The charger's request (the battery is low): the picture at once, no cover.
        if (PowerOff_Requested()) PowerOffSafely(false, false);
        // A key held: its long role now, without waiting for the release
        // (BOOT 2 s: the USB disk, by default).
        for (int i = 0; i < kRoleKeys; ++i) {
            if (!key_down[i]) continue;
            const ds::ButtonRole role = ds::Role(kKeyLong[i]);
            if (press[i].WhileDown(esp_timer_get_time(), KeyHoldUs(role)) != key_events::Action::Long) continue;
            ESP_LOGI(TAG, "%s held: %s", kKeyNames[i], ds::ValueLabel(kKeyLong[i], static_cast<uint8_t>(role)));
            DoGestureRole(role, true);
        }
        PollUsbDisk();
        PanelPower_Tick();
        // The page's pictures are kept while the quality panel is open over it
        // (docs/ui-ja.md); freed when it closes.
        viewer::ReaderSetQualityMemo(s_mode == Mode::Reading && s_panel.IsOpen());
        PollBezelTap(esp_timer_get_time());

        if (TakeKeyEdge()) {
            // The role keys run from what the keys task recorded
            // (key_events.h), not from their state now: a press and its
            // release both made while this loop was blocked (a panel update,
            // about 0.5 s) are still a press. Presses in between collapse
            // into one.
            for (int i = 0; i < kRoleKeys; ++i) {
                MetalioKeyEvents ev;
                if (!MetalioKeys_TakeEvents(i, &ev)) continue;
                key_events::Taken t;
                t.down_at_take = ev.down_at_take;
                t.released = ev.released;
                t.released_us = ev.released_us;
                t.pressed = ev.pressed;
                t.pressed_us = ev.pressed_us;
                t.press_ended = ev.press_ended;
                t.press_ended_us = ev.press_ended_us;
                key_events::Edge edges[key_events::kMaxEdges];
                const int64_t now_us = esp_timer_get_time();
                const int n = key_events::EdgesFor(key_down[i], t, now_us, edges);
                for (int e = 0; e < n; ++e) {
                    const bool down = edges[e].down;
                    key_down[i] = down;
                    NoteInput();
                    const int64_t ago_ms = (now_us - edges[e].at_us) / 1000;
                    if (ago_ms >= 100) {
                        ESP_LOGI(TAG, "key %s %s (%d ms ago)", kKeyNames[i], down ? "down" : "up",
                                 static_cast<int>(ago_ms));
                    } else {
                        ESP_LOGI(TAG, "key %s %s", kKeyNames[i], down ? "down" : "up");
                    }
                    // A short press does its role at the press (the volume
                    // keys), or at the release when the key has a long press
                    // (which is then done when its time is up, above) and for
                    // BOOT always. A release seen late of a press held long
                    // enough does the long role (once) instead of the short one.
                    const ds::ButtonRole long_role = ds::Role(kKeyLong[i]);
                    const key_events::Action act =
                        down ? press[i].OnDown(edges[e].at_us,
                                               i == kKeyBoot || long_role != ds::ButtonRole::None)
                             : press[i].OnUp(edges[e].at_us, KeyHoldUs(long_role));
                    if (act == key_events::Action::Short) {
                        Pulse();
                        DoRole(ds::Role(kKeyShort[i]));
                    } else if (act == key_events::Action::Long) {
                        ESP_LOGI(TAG, "%s held: %s (seen at the release)", kKeyNames[i],
                                 ds::ValueLabel(kKeyLong[i], static_cast<uint8_t>(long_role)));
                        DoGestureRole(long_role, true);
                    }
                }
            }
            // The power key: its state now (its click and hold come below,
            // latched by the keys task).
            for (int i = kRoleKeys; i < kKeyCount; ++i) {
                const bool down = MetalioKeys_IsDown(i);
                if (down == key_down[i]) continue;
                key_down[i] = down;
                NoteInput();
                ESP_LOGI(TAG, "key %s %s", kKeyNames[i], down ? "down" : "up");
                if (down) Pulse();
            }
        }
        if (MetalioKeys_TakePowerClick()) {
            NoteInput();
            if (esp_timer_get_time() < s_power_quiet_until_us) {
                ESP_LOGI(TAG, "power click right after the wake: ignored");
            } else if (esp_timer_get_time() < s_ignore_power_until_us) {
                // The press that woke the device (released during the start).
                ESP_LOGI(TAG, "power click (the wake press): ignored");
                s_ignore_power_until_us = 0;
            } else {
                ESP_LOGI(TAG, "power click");
                HandlePowerClick();
            }
        }

        metalio_touch_point_t point;
        const bool pressed = metalio_touch_read(&point);
        if (pressed && !touch_down) {
            NoteInput();
            bezel = HitBezelKey(point.raw_x, point.raw_y);
            touch_down_us = esp_timer_get_time();
            bezel_long_done = false;
            shelf_hold_checked = false;
            shelf_hold_done = false;
            // A single tap waiting for its second one is done first, unless this is that key again.
            if (bezel != s_tap_key) FlushBezelTap();
            ESP_LOGI(TAG, "touch down logical=(%d,%d) raw=(%d,%d)%s%s", point.x, point.y, point.raw_x,
                     point.raw_y, bezel != BezelKey::None ? " bezel key " : "",
                     bezel != BezelKey::None ? BezelKeyName(bezel) : "");
            // Power the panel up while the finger is still down, so the
            // update can start at release (when nothing follows, it goes
            // off again after PANEL_POWER_WARM_MS).
            if (s_mode != Mode::Usb) {
                const int ms = PanelPower_Warm();
                if (ms > 0) ESP_LOGI(TAG, "panel powered up at touch down (%d ms)", ms);
            }
            if (s_light.IsOpen() && bezel == BezelKey::None) {
                HandleLightAction(s_light.TouchDown(point.x, point.y, esp_timer_get_time()));
            } else if (s_slider.IsOpen() && bezel == BezelKey::None) {
                HandleSliderAction(s_slider.TouchDown(point.x, point.y));
                if (s_slider.Dragging()) {
                    SliderFocus(true);
                    s_slider_rest_page = s_slider.Target();
                    s_slider_rest_since = esp_timer_get_time();
                }
            } else if (s_mode == Mode::Shelf && s_shelf_slider.IsOpen() && !s_shelf_menu.IsOpen() &&
                       bezel == BezelKey::None) {
                HandleShelfSliderAction(s_shelf_slider.TouchDown(point.x, point.y));
            } else if (s_mode == Mode::Books && s_books_slider.IsOpen() && bezel == BezelKey::None) {
                HandleBooksSliderAction(s_books_slider.TouchDown(point.x, point.y));
            } else if (s_mode == Mode::Epub && s_epub_slider.IsOpen() && bezel == BezelKey::None) {
                HandleEpubSliderAction(s_epub_slider.TouchDown(point.x, point.y));
            }
        } else if (pressed && touch_down) {
            const int64_t now_us = esp_timer_get_time();
            if (bezel != BezelKey::None) {
                // A bezel key held: its long role now, with a vibration (HOME:
                // the settings open or close, by default); the release then
                // does nothing.
                const ds::ButtonRole role = ds::Role(BezelLongSetting(bezel));
                if (!bezel_long_done && role != ds::ButtonRole::None && now_us - touch_down_us >= HoldUs(role)) {
                    bezel_long_done = true;
                    if (s_tap_key == bezel) s_tap_key = BezelKey::None; // its earlier tap is dropped
                    ESP_LOGI(TAG, "bezel key %s held: %s", BezelKeyName(bezel),
                             ds::ValueLabel(BezelLongSetting(bezel), static_cast<uint8_t>(role)));
                    DoGestureRole(role, true);
                }
            } else if (s_light.IsOpen() && bezel == BezelKey::None) {
                HandleLightAction(s_light.TouchHeld(point.x, point.y, now_us));
                // While a value moves: fast black-and-white redraws, spaced out.
                if (s_light_stale && now_us - s_light_drawn_us >= kLightDuEveryUs) {
                    ShowLightControls(viewer::Refresh::Du);
                }
            } else if (s_slider.IsOpen() && bezel == BezelKey::None) {
                HandleSliderAction(s_slider.TouchHeld(point.x, point.y));
                if (s_slider_stale && now_us - s_slider_drawn_us >= kSliderDuEveryUs) {
                    ShowSlider(viewer::Refresh::Du);
                }
            } else if (s_mode == Mode::Epub && s_epub_slider.Dragging()) {
                HandleEpubSliderAction(s_epub_slider.TouchHeld(point.x, point.y));
                // While the knob moves: the share and the chapter's name (DU), spaced out.
                if (s_epub_slider_stale && now_us - s_epub_slider_drawn_us >= kSliderDuEveryUs) {
                    ShowEpubSlider(viewer::Refresh::Du);
                }
            } else if (s_mode == Mode::Shelf && s_shelf_slider.Dragging()) {
                HandleShelfSliderAction(s_shelf_slider.TouchHeld(point.x, point.y));
                // While the knob moves: the number, the name and the knob alone (DU), spaced out.
                if (s_shelf_slider_stale && now_us - s_shelf_slider_drawn_us >= kSliderDuEveryUs) {
                    ShowShelfSlider(viewer::Refresh::Du);
                }
            } else if (s_mode == Mode::Books && s_books_slider.Dragging()) {
                HandleBooksSliderAction(s_books_slider.TouchHeld(point.x, point.y));
                if (s_books_slider_stale && now_us - s_books_slider_drawn_us >= kSliderDuEveryUs) {
                    ShowBooksSlider(viewer::Refresh::Du);
                }
            } else if ((s_mode == Mode::Shelf || s_mode == Mode::Home) && !s_shelf_menu.IsOpen() &&
                       !shelf_hold_checked && now_us - touch_down_us >= kLongPressUs) {
                // A book held still: its menu. A finger that moved is a swipe.
                shelf_hold_checked = true;
                const bool still = std::abs(point.x - point.start_x) < ui::kSwipeMin &&
                                   std::abs(point.y - point.start_y) < ui::kSwipeMin;
                if (still) shelf_hold_done = OpenShelfMenu(point.start_x, point.start_y);
            }
        } else if (!pressed && touch_down) {
            s_input_us = esp_timer_get_time(); // (the bookshelf's log counts from here)
            if (bezel != BezelKey::None) {
                ESP_LOGI(TAG, "bezel key %s%s", BezelKeyName(bezel), bezel_long_done ? " (held)" : "");
                if (!bezel_long_done) HandleBezelKey(bezel);
                bezel_long_done = false;
            } else {
                const ui::Gesture g =
                    ui::ClassifyStroke(point.start_x, point.start_y, point.x, point.y, EPD_LOGICAL_H);
                ESP_LOGI(TAG, "touch up logical=(%d,%d) start=(%d,%d): %s%s%s", point.x, point.y,
                         point.start_x, point.start_y, ui::GestureName(g.kind),
                         g.from_bottom_edge ? " from bottom edge" : "", g.from_top_edge ? " from top edge" : "");
                if (shelf_hold_done) {
                    // The long press opened the book's menu: the release does nothing.
                } else if (s_mode == Mode::Settings) {
                    HandleSettingsAction(s_settings.HandleStroke(g));
                } else if (s_light.IsOpen()) {
                    HandleLightAction(s_light.TouchUp(point.x, point.y, g.kind == ui::GestureKind::SwipeUp));
                } else if (s_mode == Mode::Epub) {
                    HandleEpubStroke(g);
                } else if (s_mode == Mode::Reading) {
                    HandleReadingStroke(g);
                } else if ((s_mode == Mode::Shelf || s_mode == Mode::Home) && s_shelf_menu.IsOpen()) {
                    HandleShelfMenuStroke(g);
                } else if (s_mode == Mode::Shelf) {
                    HandleShelfStroke(g);
                } else if (s_mode == Mode::Home) {
                    HandleHomeStroke(g);
                } else if (s_mode == Mode::Books) {
                    HandleBooksStroke(g);
                }
                // USB disk: the card is the PC's.
            }
            bezel = BezelKey::None;
        }
        touch_down = pressed;

        // Not while a finger is down: the stroke's result comes first.
        if (!touch_down) PollThumbs();
        bool key_held = false;
        for (int i = 0; i < kKeyCount; ++i) key_held = key_held || key_down[i];
        PollShelfPrep(touch_down, key_held);
        PollHomePrep(touch_down, key_held);
        if (!touch_down && s_mode == Mode::Epub) PollEpubStatus();
        if (s_slider.IsOpen()) PollSliderPrefetch(esp_timer_get_time());
        light::Tick(s_mode != Mode::Usb);
        if (!touch_down) PollAutoPowerOff(esp_timer_get_time());
        if (!touch_down) PollAutoSleep(esp_timer_get_time());

        const int64_t now = esp_timer_get_time();
        if (now >= next_battery) {
            next_battery = now + kBatteryPeriodUs;
            // Once a second as well: the bookshelf's clock when its minute changed.
            const bool battery_changed = ReadBattery();
            if (battery_changed ||
                ((s_mode == Mode::Shelf || s_mode == Mode::Home || s_mode == Mode::Books) && !touch_down &&
                 ShelfClockChanged())) {
                UpdateShelfStatus();
            }
        }
        if (now >= next_status) {
            LogStatus();
            next_status = now + kStatusPeriodUs;
        }
        // The diagnostic records (diag.h) go to the card only when nothing
        // else is on: no finger or key, the rails off, not the USB disk, no
        // page made in the background, and a few seconds after the last input.
        const bool diag_quiet = !touch_down && !key_held && s_mode != Mode::Usb && !PanelPower_IsOn() &&
                                !BezelTapPending() && now - s_last_input_us >= kDiagQuietUs &&
                                viewer::BackgroundIdle();
        diag::Poll(diag_quiet);
        vTaskDelay(pdMS_TO_TICKS(kLoopMs));
    }
}

} // namespace

// The main task steps the panel's waveform phases and powers the panel up
// (short waits between I2C steps). At ESP-IDF's priority 1 it shared the
// 10 ms time slices with the page pipeline's helper tasks (ImageRows,
// JpegScans, the WebP worker: priority 1, no core affinity): a phase
// started up to 10 ms late, the power-up took 200-300 ms instead of 100
//. One above them, the helpers get this core only while the
// main task waits. Below the page cache worker (3).
constexpr UBaseType_t kMainTaskPriority = 2;

extern "C" void app_main(void) {
    MarkStart("app");
    diag::EarlyStart(); // the last log lines kept from here (D2; off again if the setting says so)
    s_log_ms_at_app = esp_log_timestamp();
    light_sleep::EarlyInit(); // the previous boot's sleep trace (a reset inside a sleep), the S31 bias
    vTaskPrioritySet(nullptr, kMainTaskPriority);
    // Release display bus holds left over from a previous sleep or reset.
    epd_board_metalio_eink4_plus_boot_release_holds();
    s_wake = deep_sleep::TakeWake();
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    InitNvs();
    LogBootInfo();

    BringUp();
    MarkStart("board");
    LoadDeviceSettings();
    if (s_wake.wake == deep_sleep::Wake::Timer) FinishTimerWake();
    light::Load(device_settings::Get(device_settings::Setting::LightOnAtBoot) != 0);
    Bench_Run(); // CIP_BENCH builds only
#ifdef CIP_GHOST
    // Ghosting investigation build: its test screen first (ghost_test.h).
    if (GhostTest_Run()) PowerOffSafely();
#endif
    viewer::ReaderLoadSettings();
    viewer::ReaderSetStatusDrawer(DrawReadingStatus);
    epub_view::SetStatusDrawer(DrawEpubStatus);
    epub_view::SetOverlay(EpubOverlay);
    MarkStart("settings");
#ifdef CIP_SLEEPTEST
    // Light sleep test build: the test first (sleep_test.h); the app as
    // usual after it.
    sleep_test::Run();
#endif
#ifdef CIP_AUDIOTEST
    // Audio test build: the speaker test first (audio_test.h); the app as
    // usual after it.
    audio_test::Run();
#endif
    s_shelf.SetRoot(ShelfRootPath());
    s_shelf.Load(s_shelf.Root());
    // The EPUB bookshelf (stage E4): its parts hooked in, whether it has books.
    shelf::epub_books::Init();
    s_books.SetSources(BooksInfo, BooksProgress, shelf::LoadThumb);
    s_books.SetRoot(EpubRootPath());
    CheckBooksPresent();
    LoadHome(); // the history (the house on the bookshelf, the screen at a start)
    MarkStart("shelf");
    // The tasks that stay for the session, before any stack that comes and
    // goes: a book resumed at the start took its read-ahead stack first, the
    // helpers landed behind it, and the 24 KB it gave back could not be had
    // again (docs/overview-ja.md 2.2).
    page_image::startHelpers();
    simd_start();
    shelf::thumb_worker::Start();
    shelf::thumb_worker::RequestPrune(s_shelf.Root(), EpubRootPath()); // once per boot, when idle
    ReadBattery(); // for the bookshelf's header (the gauge may still be in its start-up delay)
    LogStatus();
    // The release of the press that woke or switched on the device may come
    // as a click soon after (seen on the wake; on a power on, a click is
    // ignored the same way, so a resumed book does not turn its page).
    s_ignore_power_until_us = esp_timer_get_time() + 3 * 1000 * 1000;
    // The book that was open: the sleep's RTC note, else the card's record
    // of a power off (or of a sleep whose note was lost). The record goes
    // first, so a book that cannot be opened is not tried at every start.
    const std::string resume = resume_book::Take();
    const std::string book =
        s_wake.wake == deep_sleep::Wake::Button && !s_wake.book.empty() ? s_wake.book : resume;
    // Without a book: the screen the sleep began on (a deep sleep from the
    // home screen), else the setting "起動時の画面" (home while the history
    // has a book).
    const bool from_sleep = s_wake.wake == deep_sleep::Wake::Button;
    // A sleep's screen, else the setting (home / 本棚 / 書籍; screen_cycle::AtStart()).
    const screen_cycle::Screen start =
        from_sleep ? (s_wake.home ? screen_cycle::AtStart(0, !s_home.Empty(), s_books_present)
                                  : s_wake.books ? screen_cycle::AtStart(2, !s_home.Empty(), s_books_present)
                                                 : screen_cycle::Screen::Comics)
                   : screen_cycle::AtStart(ds::StartScreenChoice(), !s_home.Empty(), s_books_present);
    if (!book.empty()) {
        ESP_LOGI(TAG, "resuming %s (%s)", book.c_str(), book == s_wake.book ? "sleep" : "card record");
        OpenAnyBook(book); // back to its bookshelf when it cannot be opened
    } else if (start == screen_cycle::Screen::Home) {
        s_home.SelectNewest(); // (a start: the book read last)
        ShowHomeScreen(viewer::Refresh::Gc16);
    } else if (start == screen_cycle::Screen::Books) {
        EnterBooks(viewer::Refresh::Gc16);
    } else {
        ShowShelf(viewer::Refresh::Gc16, true);
    }
    MarkStart("shown");
    LogStartTiming(ScreenName());
    StartBh1098Query();
    for (const system_info::Item& item : system_info::About()) {
        ESP_LOGI(TAG, "about: %s = %s", item.label.c_str(), item.value.c_str());
    }
    MainLoop();
}
