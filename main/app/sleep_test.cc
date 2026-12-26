/**
 * @file sleep_test.cc
 * @brief Light sleep test build (see sleep_test.h). The sleep and the board
 *        steps around it follow the vendor's power_hw_light_sleep_once()
 *        (reference/.../power_policy/power_hw.cc, MIT), on this firmware's
 *        board calls (the same ones main/app/deep_sleep.cc uses).
 */

#include "sleep_test.h"

#ifdef CIP_SLEEPTEST

#include "bq27220_gauge.h"
#include "canvas.h"
#include "cbz_book.h"
#include "comic_reader.h"
#include "config.h"
#include "cx25601n.h"
#include "epd_board_metalio_eink4_plus.h"
#include "epd_highlevel.h"
#include "frontlight.h"
#include "metalio_accel.h"
#include "metalio_epd.h"
#include "metalio_keys.h"
#include "metalio_sd.h"
#include "metalio_vibe.h"
#include "page_view.h"
#include "panel_power.h"
#include "pcf8563.h"
#include "power_off.h"
#include "light_sleep.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>

#include <driver/gpio.h>
#include <driver/rtc_io.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_rom_crc.h>
#include <esp_rom_sys.h>
#include <esp_sleep.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG_ENABLED
#include <driver/usb_serial_jtag.h>
#include <hal/usb_serial_jtag_ll.h>
#endif

#define TAG "SleepTest"

namespace sleep_test {

namespace {

constexpr int kMaxCycles = 500;
constexpr uint64_t kSleepUs = 3ull * 1000 * 1000; // each light sleep, unless the power key comes first
constexpr int kUpdateEvery = 5;                    // a panel update every 5th wake
constexpr int kLogEvery = 5;
constexpr size_t kPatternBytes = 4u << 20;
constexpr int kKeyPower = 3;                       // MetalioKeys index
constexpr int64_t kStopHoldUs = 1500 * 1000;       // the power key held this long at a wake: stop
constexpr const char* kStateFile = READER_DATA_DIR "/sleeptest_state.txt";
constexpr const char* kLogFile = READER_DATA_DIR "/sleeptest_log.txt";

struct State {
    int cycles = 0;
    int failures = 0;
    int resets = 0;  // resets while the test ran (counted at the next start)
    bool running = false;
};

struct Counts {
    int pattern = 0, frame = 0, sd = 0, i2c = 0, update = 0, sleep_err = 0, cancelled = 0;
    int64_t slept_us = 0, restore_us = 0, restore_max_us = 0, page_us = 0;
    int pages = 0, wakes = 0;
    unsigned last_cause = 0;
    size_t min_internal = SIZE_MAX, min_psram = SIZE_MAX;
};

State s_state;
std::string s_book;

bool LoadState() {
    FILE* f = std::fopen(kStateFile, "r");
    if (f == nullptr) return false;
    int running = 0;
    const int n = std::fscanf(f, "cycles=%d failures=%d resets=%d running=%d", &s_state.cycles, &s_state.failures,
                              &s_state.resets, &running);
    std::fclose(f);
    s_state.running = running != 0;
    return n == 4;
}

void SaveState() {
    FILE* f = std::fopen(kStateFile, "w");
    if (f == nullptr) return;
    std::fprintf(f, "cycles=%d failures=%d resets=%d running=%d\n", s_state.cycles, s_state.failures,
                 s_state.resets, s_state.running ? 1 : 0);
    std::fclose(f);
}

// A line to the log and to the card (the USB serial misses what comes
// around a sleep).
void Note(const char* line) {
    ESP_LOGW(TAG, "%s", line);
    if (!MetalioSd_Ok()) return;
    if (FILE* f = std::fopen(kLogFile, "a")) {
        std::fprintf(f, "%lld ms: %s\n", static_cast<long long>(esp_timer_get_time() / 1000), line);
        std::fclose(f);
    }
}

// ---- The checks ---------------------------------------------------------------

uint32_t s_rng = 0x2545F491u;

uint32_t Next() {
    s_rng ^= s_rng << 13;
    s_rng ^= s_rng >> 17;
    s_rng ^= s_rng << 5;
    return s_rng;
}

uint32_t Crc(const uint8_t* p, size_t n) {
    return esp_rom_crc32_le(0, p, n);
}

bool ReadBookPage() {
    viewer::CbzBook book;
    if (!book.Open(s_book.c_str())) return false;
    uint8_t* data = nullptr;
    size_t size = 0;
    const bool ok = book.PageCount() > 0 && book.Extract(0, &data, &size) && size > 0;
    std::free(data);
    book.Close();
    return ok;
}

bool ReadI2c() {
    int level = -1;
    bool charging = false;
    bool discharging = false;
    const bool gauge = !Bq27220Gauge::GetInstance().IsReady() ||
                       Bq27220Gauge::GetInstance().GetBatteryLevel(level, charging, discharging);
    struct tm tm = {};
    const bool rtc = Pcf8563::GetInstance().GetTime(tm, nullptr);
    return gauge && rtc;
}

void ShowResult(const char* why) {
    ui::Canvas canvas(epd_hl_get_framebuffer(MetalioEpd_Hl()), epd_width(), epd_height());
    canvas.Fill(15);
    char line[96];
    canvas.DrawTextIn({24, 160, 636, 56}, "ライトスリープの試験", 0, ui::Align::Left, ui_font::Size::Large,
                      ui_font::Weight::Bold);
    std::snprintf(line, sizeof(line), "%d / %d", s_state.cycles, kMaxCycles);
    canvas.DrawTextIn({24, 260, 636, 56}, line, 0, ui::Align::Left);
    std::snprintf(line, sizeof(line), "failures %d   resets %d", s_state.failures, s_state.resets);
    canvas.DrawTextIn({24, 330, 636, 56}, line, 0, ui::Align::Left);
    canvas.DrawTextIn({24, 400, 636, 56}, why, 0, ui::Align::Left, ui_font::Size::Small);
    canvas.DrawTextIn({24, 480, 636, 56}, "電源ボタンを押すと、ふつうに始まります", 4, ui::Align::Left,
                      ui_font::Size::Small);
    viewer::ShowFrame(nullptr, nullptr, viewer::Refresh::Gc16);
}

void WaitForClick() {
    // The press that stopped the test (or woke the device) is not the click.
    while (MetalioKeys_IsDown(kKeyPower)) {
        if (MetalioKeys_TakeShutdownPulse()) PowerOff_Execute();
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    vTaskDelay(pdMS_TO_TICKS(300));
    MetalioKeys_TakePowerClick();
    for (;;) {
        if (MetalioKeys_TakeShutdownPulse()) PowerOff_Execute();
        if (MetalioKeys_TakePowerClick()) return;
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

} // namespace

void Run() {
    char line[512];
    LoadState();
    if (s_state.running) {
        // The last run ended with a reset (or a power cut) inside a cycle:
        // the vendor's trace (logged at the start) tells which step.
        ++s_state.resets;
        std::snprintf(line, sizeof(line), "restart inside the test (reset %d) at cycle %d", s_state.resets,
                      s_state.cycles);
        Note(line);
    }
    if (s_state.cycles >= kMaxCycles) {
        ShowResult("済み（状態のファイルを消すと、やり直します）");
        WaitForClick();
        return;
    }
    char path[300];
    if (!viewer::FindFirstCbz(path, sizeof(path))) {
        ShowResult("本が見つかりません");
        WaitForClick();
        return;
    }
    s_book = path;
    if (!viewer::ReaderOpen(path)) {
        ShowResult("本を開けません");
        WaitForClick();
        return;
    }
    s_state.running = true;
    SaveState();

    uint8_t* pattern = static_cast<uint8_t*>(heap_caps_malloc(kPatternBytes, MALLOC_CAP_SPIRAM));
    if (pattern == nullptr) {
        ShowResult("PSRAM が足りません");
        WaitForClick();
        return;
    }
    for (size_t i = 0; i < kPatternBytes; i += 4) {
        const uint32_t v = Next();
        std::memcpy(pattern + i, &v, 4);
    }
    const uint32_t pattern_crc = Crc(pattern, kPatternBytes);
    std::snprintf(line, sizeof(line), "start at cycle %d (failures %d, resets %d), book %s", s_state.cycles,
                  s_state.failures, s_state.resets, path);
    Note(line);

    Counts c;
    const char* why = "上限の回数まで";
    while (s_state.cycles < kMaxCycles) {
        light_sleep::ReportReset();
        // The card goes away: no file open (the book closed, its worker stopped).
        viewer::ReaderClose();
        uint8_t* fb = epd_hl_get_framebuffer(MetalioEpd_Hl());
        const size_t fb_bytes = viewer::FrameBytes();
        const uint32_t fb_crc = Crc(fb, fb_bytes);

        const light_sleep::Result slept = light_sleep::Sleep(kSleepUs);
        const unsigned cause = slept.causes;
        const int64_t slept_us = slept.slept_us;
        const int64_t restore_us = slept.restore_us;
        // The power key pressed while it went to sleep: a cancel, as the app
        // treats it (awake again), counted apart; not a failure.
        if (slept.cancelled) {
            ++c.cancelled;
            std::snprintf(line, sizeof(line), "cycle %d: cancelled by the power key (%s)", s_state.cycles + 1,
                          slept.why);
            Note(line);
        }
        const esp_err_t err =
            slept.entered || slept.cancelled ? slept.err : (slept.err != ESP_OK ? slept.err : ESP_FAIL);
        ++s_state.cycles;
        bool failed = false;
        auto fail = [&](int& counter, const char* what) {
            ++counter;
            failed = true;
            std::snprintf(line, sizeof(line), "cycle %d: %s (cause 0x%x)", s_state.cycles, what, cause);
            Note(line);
        };
        if (err != ESP_OK) fail(c.sleep_err, esp_err_to_name(err));
        c.last_cause = cause;
        ++c.wakes;
        c.slept_us += slept_us;
        c.restore_us += restore_us;
        c.restore_max_us = std::max(c.restore_max_us, restore_us);

        if (Crc(pattern, kPatternBytes) != pattern_crc) fail(c.pattern, "PSRAM pattern changed");
        if (Crc(fb, fb_bytes) != fb_crc) fail(c.frame, "framebuffer changed");
        if (!ReadBookPage()) fail(c.sd, "card: book page not read");
        if (!ReadI2c()) fail(c.i2c, "I2C: gauge or RTC not read");
        c.min_internal = std::min(c.min_internal, heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        c.min_psram = std::min(c.min_psram, heap_caps_get_free_size(MALLOC_CAP_SPIRAM));

        if (s_state.cycles % kUpdateEvery == 0) {
            // A panel update: the book again (its page, GC16) and a page turned (GL16).
            const int before = viewer::g_update_failures;
            const int64_t t0 = esp_timer_get_time();
            bool ok = viewer::ReaderOpen(path);
            c.page_us += esp_timer_get_time() - t0;
            ++c.pages;
            ok = ok && (viewer::ReaderTurn(+1) || viewer::ReaderJump(0));
            if (!ok || viewer::g_update_failures != before) fail(c.update, "panel update failed");
        }
        if (failed) ++s_state.failures;
        SaveState();

        if (s_state.cycles % kLogEvery == 0 || failed) {
            std::snprintf(line, sizeof(line),
                          "cycle %d/%d failures %d resets %d (sleep %d pattern %d frame %d sd %d i2c %d update %d) | "
                          "slept avg %lld ms | wake->restored avg %lld max %lld ms | book+page avg %lld ms | "
                          "heap internal %u KB psram %u KB | cause 0x%x",
                          s_state.cycles, kMaxCycles, s_state.failures, s_state.resets, c.sleep_err, c.pattern,
                          c.frame, c.sd, c.i2c, c.update, static_cast<long long>(c.slept_us / c.wakes / 1000),
                          static_cast<long long>(c.restore_us / c.wakes / 1000),
                          static_cast<long long>(c.restore_max_us / 1000),
                          static_cast<long long>(c.pages ? c.page_us / c.pages / 1000 : 0),
                          static_cast<unsigned>(c.min_internal / 1024), static_cast<unsigned>(c.min_psram / 1024),
                          c.last_cause);
            Note(line);
        }

        // The power key held at a wake: stop here.
        if ((cause & (1u << ESP_SLEEP_WAKEUP_EXT1)) != 0) {
            const int64_t until = esp_timer_get_time() + kStopHoldUs;
            bool held = true;
            while (esp_timer_get_time() < until) {
                if (!MetalioKeys_IsDown(kKeyPower)) {
                    held = false;
                    break;
                }
                vTaskDelay(pdMS_TO_TICKS(20));
            }
            if (held) {
                why = "電源ボタンで止めました";
                Note("stopped by the power key");
                break;
            }
        }
    }
    viewer::ReaderClose();
    heap_caps_free(pattern);
    s_state.running = false;
    SaveState();
    std::snprintf(line, sizeof(line), "end: %d cycles, %d failures, %d resets", s_state.cycles, s_state.failures,
                  s_state.resets);
    Note(line);
    ShowResult(why);
    WaitForClick();
}

} // namespace sleep_test

#endif // CIP_SLEEPTEST
