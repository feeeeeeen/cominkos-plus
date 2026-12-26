/**
 * @file ghost_test.cc
 * @brief Ghosting investigation screen (see ghost_test.h). CIP_GHOST builds only.
 */

#include "ghost_test.h"

#ifdef CIP_GHOST

#include "bq27220_gauge.h"
#include "canvas.h"
#include "config.h"
#include "epd_logical.h"
#include "epdiy.h"
#include "my_waveform_stretch.h"
#include "metalio_epd.h"
#include "metalio_keys.h"
#include "metalio_touch.h"
#include "metalio_vibe.h"
#include "my_waveform.h"
#include "page_view.h"
#include "panel_power.h"
#include "system_info.h"

extern "C" {
#include "tps65185.h"
}

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace {

constexpr const char* TAG = "ghost";

// ---- Temperatures ----------------------------------------------------------

struct Temps {
    bool tps_ok = false;   // the thermistor conversion finished
    int tps_c = 0;
    int vcom_reg_mv = 0;   // VCOM1 / VCOM2 as the TPS65185 holds them (0: not read)
    bool gauge_ok = false;
    int gauge_deci_c = 0;  // battery gauge (its own sensor), 0.1 C
};

Temps s_last;

// TPS65185 thermistor (datasheet 8.3.6): READ_THERM starts one conversion,
// CONV_END tells it is done, TMST_VALUE is the temperature in C (two's
// complement). Its own timing, unlike tps_read_thermistor(): that one polls
// back to back and returns the old value after a timeout.
bool ReadTpsTemperature(int* celsius, uint8_t* tmst1) {
    constexpr uint8_t kReadTherm = 0x80;
    constexpr uint8_t kConvEnd = 0x20;
    if (tps_write_register(I2C_NUM_1, TPS_REG_TMST1, kReadTherm) != ESP_OK) return false;
    for (int i = 0; i < 50; ++i) {
        esp_rom_delay_us(1000);
        uint8_t v = 0;
        if (tps_read_register_ex(I2C_NUM_1, TPS_REG_TMST1, &v) != ESP_OK) return false;
        *tmst1 = v;
        if (v & kConvEnd) {
            uint8_t t = 0;
            if (tps_read_register_ex(I2C_NUM_1, TPS_REG_TMST_VALUE, &t) != ESP_OK) return false;
            *celsius = static_cast<int8_t>(t);
            return true;
        }
    }
    return false;
}

int ReadTpsVcomMv() {
    uint8_t lo = 0;
    uint8_t hi = 0;
    if (tps_read_register_ex(I2C_NUM_1, TPS_REG_VCOM1, &lo) != ESP_OK) return 0;
    if (tps_read_register_ex(I2C_NUM_1, TPS_REG_VCOM2, &hi) != ESP_OK) return 0;
    return ((hi & 1) << 8 | lo) * 10;
}

// ---- Conditions ------------------------------------------------------------

constexpr int kVcoms[] = {1000, 1200, 1400, 1600, 1800, 2000}; // magnitudes, mV
constexpr int kVcomCount = sizeof(kVcoms) / sizeof(kVcoms[0]);
constexpr int kIntervals[] = {1, 5, 30}; // s with the rails off between the two images
constexpr int kIntervalCount = sizeof(kIntervals) / sizeof(kIntervals[0]);

enum class Kind : uint8_t {
    Table,      // one GC16 with the variant's table
    Twice,      // GC16 (standard), then the same image again
    BlackWhite, // all black, all white, then the image (standard)
};

struct Variant {
    const char* label; // on the screen
    const char* log;   // in the log
    Kind kind;
    int erase_add;     // > 0 / saturation_add > 0: a stretched standard table
    int saturation_add;
    bool trimmed;      // the trimmed table (reading setting "波形 短め")
    int wait_ms = 0;   // Twice: between the two (the ink keeps moving after a drive)
};

constexpr Variant kVariants[] = {
    {"標準 GC16", "standard", Kind::Table, 0, 0, false},
    {"短め GC16", "trimmed", Kind::Table, 0, 0, true},
    {"消去 +2", "erase+2", Kind::Table, 2, 0, false},
    {"消去 +4", "erase+4", Kind::Table, 4, 0, false},
    {"黒押し +2", "saturation+2", Kind::Table, 0, 2, false},
    {"黒押し +4", "saturation+4", Kind::Table, 0, 4, false},
    {"消去 +4 黒押し +4", "erase+4 saturation+4", Kind::Table, 4, 4, false},
    {"2回描き", "twice", Kind::Twice, 0, 0, false},
    {"2回描き 間1秒", "twice, 1 s apart", Kind::Twice, 0, 0, false, 1000},
    {"2回描き 間3秒", "twice, 3 s apart", Kind::Twice, 0, 0, false, 3000},
    {"黒→白→目的", "black-white-target", Kind::BlackWhite, 0, 0, false},
};
constexpr int kVariantCount = sizeof(kVariants) / sizeof(kVariants[0]);

// GC16 of a waveform (mode type 2).
const EpdWaveformPhases* Gc16Phases(const EpdWaveform* wf) {
    if (wf == nullptr) return nullptr;
    for (int m = 0; m < wf->num_modes; ++m) {
        if (wf->mode_data[m]->type == 2) return wf->mode_data[m]->range_data[0];
    }
    return nullptr;
}

// A waveform with one GC16 mode around a stretched table, made once.
struct Built {
    uint8_t* data = nullptr;
    EpdWaveformPhases phases{};
    const EpdWaveformPhases* ranges[1] = {};
    EpdWaveformMode mode{};
    const EpdWaveformMode* modes[1] = {};
    EpdWaveform wf{};
};
Built s_built[kVariantCount];

const EpdWaveform* WaveformFor(int index) {
    const Variant& v = kVariants[index];
    if (v.trimmed) return my_waveform_fast() != nullptr ? my_waveform_fast() : &MY_WAVEFORM;
    if (v.erase_add == 0 && v.saturation_add == 0) return &MY_WAVEFORM;
    Built& b = s_built[index];
    if (b.wf.num_modes != 0) return &b.wf;
    const EpdWaveformPhases* src = Gc16Phases(&MY_WAVEFORM);
    if (src == nullptr) return &MY_WAVEFORM;
    b.data = static_cast<uint8_t*>(
        heap_caps_malloc(static_cast<size_t>(MY_WAVEFORM_STRETCH_MAX_PHASES) * 64, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (b.data == nullptr) {
        ESP_LOGE(TAG, "no memory for the %s table: standard instead", v.log);
        return &MY_WAVEFORM;
    }
    const int n = my_waveform_stretch(src->luts, src->phases, v.erase_add, v.saturation_add, b.data,
                                        MY_WAVEFORM_STRETCH_MAX_PHASES);
    if (n <= 0) {
        ESP_LOGE(TAG, "%s table not made: standard instead", v.log);
        heap_caps_free(b.data);
        b.data = nullptr;
        return &MY_WAVEFORM;
    }
    b.phases.phases = n;
    b.phases.luts = b.data;
    b.phases.phase_times = nullptr;
    b.ranges[0] = &b.phases;
    b.mode.type = 2;
    b.mode.temp_ranges = 1;
    b.mode.range_data = b.ranges;
    b.modes[0] = &b.mode;
    b.wf.num_modes = 1;
    b.wf.num_temp_ranges = 1;
    b.wf.mode_data = b.modes;
    b.wf.temp_intervals = MY_WAVEFORM.temp_intervals;
    ESP_LOGI(TAG, "%s table: %d phases (standard %d)", v.log, n, src->phases);
    return &b.wf;
}

int PhasesOf(int index) {
    const EpdWaveformPhases* p = Gc16Phases(WaveformFor(index));
    return p != nullptr ? p->phases : 0;
}

// ---- Screen ----------------------------------------------------------------

constexpr int kW = EPD_LOGICAL_W;
constexpr int kH = EPD_LOGICAL_H;
constexpr int kRowTop = 8;
constexpr int kRowH = 88;      // the three rows to tap (44 was too small to hit)
constexpr int kStatusH = 44;   // the status row under them
constexpr int kRowVcom = 0;
constexpr int kRowWaveform = 1;
constexpr int kRowInterval = 2;
constexpr int kRowStatus = 3;
constexpr int kHelpTop = kRowTop + 3 * kRowH + kStatusH + 4;
constexpr int kHelpH = 30;
constexpr int kHeaderH = kHelpTop + 2 * kHelpH + 6;   // 386
constexpr int kColumnTop = kHeaderH;
constexpr int kColumnH = 40;
constexpr int kBandsTop = kColumnTop + kColumnH;      // 426
constexpr int kMargin = 56;                            // band labels
// The previous image is a checkerboard, four cells across and two rows of
// cells to a band: a band darker on its left whatever was there before is
// the panel (or the front light), not ghosting; ghosting shows the cells.
constexpr int kCells = 4;
constexpr int kCellW = (kW - kMargin) / kCells;
constexpr int kBandLevels[] = {0, 4, 8, 12, 15};
constexpr int kBandCount = sizeof(kBandLevels) / sizeof(kBandLevels[0]);
constexpr int kBandH = (kH - kBandsTop) / kBandCount;

struct State {
    int vcom = 1;      // kVcoms index
    int variant = 0;   // kVariants index
    int interval = 0;  // kIntervals index
    int runs = 0;
    int boot_vcom_mv = EPD_VCOM_MV;
    char status[96] = "";
};

State s;

void DrawRow(ui::Canvas& c, int row, const char* text) {
    const int top = kRowTop + row * kRowH;
    const int h = row == kRowStatus ? kStatusH : kRowH;
    c.FillRect({0, top, kW, h}, 15);
    c.DrawTextIn({56, top, kW - 112, h}, text, 0, ui::Align::Left, ui_font::Size::Small);
    if (row != kRowStatus) {
        // Tapping the left / right half steps back / on.
        c.DrawTextIn({8, top, 40, h}, "<", 4, ui::Align::Center, ui_font::Size::Small);
        c.DrawTextIn({kW - 48, top, 40, h}, ">", 4, ui::Align::Center, ui_font::Size::Small);
        c.FillRect({0, top + h - 1, kW, 1}, 10); // where one row ends
    }
}

void DrawHeader(ui::Canvas& c) {
    char text[96];
    c.FillRect({0, 0, kW, kHeaderH}, 15);
    std::snprintf(text, sizeof(text), "VCOM  -%d mV%s", kVcoms[s.vcom],
                  kVcoms[s.vcom] == s.boot_vcom_mv ? "（起動時）" : "");
    DrawRow(c, kRowVcom, text);
    std::snprintf(text, sizeof(text), "波形  %s（%d 相）", kVariants[s.variant].label, PhasesOf(s.variant));
    DrawRow(c, kRowWaveform, text);
    std::snprintf(text, sizeof(text), "間隔  %d 秒", kIntervals[s.interval]);
    DrawRow(c, kRowInterval, text);
    DrawRow(c, kRowStatus, s.status);
    c.DrawTextIn({16, kHelpTop, kW - 32, kHelpH}, "行の左右をタップ: 値を変更  音量: 波形", 4,
                 ui::Align::Left, ui_font::Size::Small);
    c.DrawTextIn({16, kHelpTop + kHelpH, kW - 32, kHelpH}, "下をタップか電源: 試験  HOME/BOOT: 本棚へ", 4,
                 ui::Align::Left, ui_font::Size::Small);
    c.FillRect({0, kHeaderH - 2, kW, 2}, 0);
}

void DrawLabels(ui::Canvas& c) {
    c.FillRect({0, kColumnTop, kW, kColumnH}, 15);
    c.DrawTextIn({kMargin, kColumnTop, kW - kMargin, kColumnH}, "前: 帯の上段 黒白黒白 / 下段 白黒白黒", 0,
                 ui::Align::Center, ui_font::Size::Small);
    c.FillRect({0, kBandsTop, kMargin, kH - kBandsTop}, 15);
    char label[8];
    for (int i = 0; i < kBandCount; ++i) {
        std::snprintf(label, sizeof(label), "%d", kBandLevels[i]);
        c.DrawTextIn({0, kBandsTop + i * kBandH, kMargin, kBandH}, label, 0, ui::Align::Center,
                     ui_font::Size::Small);
    }
}

enum class Image : uint8_t { Before, Bands, Black, White };

// The whole frame for one step; the header and the labels stay the same
// in Before and Bands, only the test area changes.
void Compose(Image image) {
    ui::Canvas c(epd_hl_get_framebuffer(MetalioEpd_Hl()), epd_width(), epd_height());
    if (image == Image::Black || image == Image::White) {
        c.Fill(image == Image::Black ? 0 : 15);
        return;
    }
    DrawHeader(c);
    DrawLabels(c);
    const int area_h = kH - kBandsTop;
    if (image == Image::Before) {
        c.FillRect({kMargin, kBandsTop, kW - kMargin, area_h}, 15);
        for (int row = 0; row < kBandCount * 2; ++row) {
            const int top = kBandsTop + (row / 2) * kBandH + (row % 2) * (kBandH / 2);
            const int bottom = row == kBandCount * 2 - 1 ? kH
                               : row % 2 == 0 ? top + kBandH / 2 : kBandsTop + (row / 2 + 1) * kBandH;
            for (int col = row % 2; col < kCells; col += 2) {
                const int left = kMargin + col * kCellW;
                const int w = col == kCells - 1 ? kW - left : kCellW;
                c.FillRect({left, top, w, bottom - top}, 0);
            }
        }
        return;
    }
    for (int i = 0; i < kBandCount; ++i) {
        const int top = kBandsTop + i * kBandH;
        const int h = i == kBandCount - 1 ? kH - top : kBandH;
        c.FillRect({kMargin, top, kW - kMargin, h}, static_cast<uint8_t>(kBandLevels[i]));
    }
}

bool Draw(Image image, const EpdWaveform* wf, const char* what) {
    Compose(image);
    int ms = 0;
    const bool ok = viewer::ShowFrameWaveform(wf, &ms);
    const EpdWaveformPhases* p = Gc16Phases(wf);
    ESP_LOGI(TAG, "  %s: GC16 every pixel, %d phases, %d ms%s", what, p != nullptr ? p->phases : 0, ms,
             ok ? "" : " FAILED");
    return ok;
}

void ShowHeader() {
    ui::Canvas c(epd_hl_get_framebuffer(MetalioEpd_Hl()), epd_width(), epd_height());
    DrawHeader(c);
    viewer::ShowArea(0, 0, kW, kHeaderH, viewer::Refresh::Du);
}

void ApplyVcom() {
    // Taken at the next power-up (epd_board_poweron_once() writes it).
    PanelPower_Off();
    epd_set_vcom(static_cast<uint16_t>(kVcoms[s.vcom]));
    ESP_LOGI(TAG, "VCOM -%d mV from the next update", kVcoms[s.vcom]);
}

void RunTest() {
    ++s.runs;
    const Variant& v = kVariants[s.variant];
    const EpdWaveform* wf = WaveformFor(s.variant);
    ESP_LOGI(TAG, "test #%d: VCOM -%d mV, waveform %s (%d phases), interval %d s", s.runs, kVcoms[s.vcom], v.log,
             PhasesOf(s.variant), kIntervals[s.interval]);
    std::snprintf(s.status, sizeof(s.status), "試験 #%d  準備中", s.runs);
    // The previous image, twice: the second GC16 of the same image settles
    // whatever the screen showed before (as the HOME double tap does).
    Draw(Image::Before, &MY_WAVEFORM, "before (checkerboard)");
    Draw(Image::Before, &MY_WAVEFORM, "before, again");
    const Temps before = s_last;
    vTaskDelay(pdMS_TO_TICKS(kIntervals[s.interval] * 1000));

    char temps[48];
    if (before.tps_ok) {
        std::snprintf(temps, sizeof(temps), "TPS %d℃", before.tps_c);
    } else {
        std::snprintf(temps, sizeof(temps), "TPS 読めず");
    }
    if (before.gauge_ok) {
        const int t = before.gauge_deci_c;
        const size_t len = std::strlen(temps);
        std::snprintf(temps + len, sizeof(temps) - len, "  電池 %d.%d℃", t / 10, std::abs(t % 10));
    }
    std::snprintf(s.status, sizeof(s.status), "試験 #%d  %s", s.runs, temps);
    switch (v.kind) {
        case Kind::Table:
            Draw(Image::Bands, wf, "bands");
            break;
        case Kind::Twice:
            Draw(Image::Bands, &MY_WAVEFORM, "bands");
            if (v.wait_ms > 0) vTaskDelay(pdMS_TO_TICKS(v.wait_ms));
            Draw(Image::Bands, &MY_WAVEFORM, "bands, again");
            break;
        case Kind::BlackWhite:
            Draw(Image::Black, &MY_WAVEFORM, "all black");
            Draw(Image::White, &MY_WAVEFORM, "all white");
            Draw(Image::Bands, &MY_WAVEFORM, "bands");
            break;
    }
    ESP_LOGI(TAG, "test #%d done: look for the checkerboard in each band (upper row: black white black white)", s.runs);
}

int Step(int value, int delta, int count) {
    return (value + delta + count) % count;
}

enum class Tap : uint8_t { None, Row, Run };

// Bezel keys under the screen, as app_main's HitBezelKey().
constexpr int kBezelTol = 50;
enum class Bezel : uint8_t { None, Home, Prev, Next };

Bezel HitBezel(int raw_x, int raw_y) {
    if (raw_y < TOUCH_VK_Y - kBezelTol || raw_y > TOUCH_VK_Y + kBezelTol) return Bezel::None;
    if (std::abs(raw_x - TOUCH_VK_HOME_X) <= kBezelTol) return Bezel::Home;
    if (std::abs(raw_x - TOUCH_VK_PREV_X) <= kBezelTol) return Bezel::Prev;
    if (std::abs(raw_x - TOUCH_VK_NEXT_X) <= kBezelTol) return Bezel::Next;
    return Bezel::None;
}

void ChangeVariant(int delta) {
    s.variant = Step(s.variant, delta, kVariantCount);
    ESP_LOGI(TAG, "waveform: %s", kVariants[s.variant].log);
    ShowHeader();
}

// A tap at (x, y): a row's left / right half changes it, below the rows runs.
void HandleTap(int x, int y) {
    const int row = (y - kRowTop) / kRowH;
    const int delta = x < kW / 2 ? -1 : 1;
    if (y >= kRowTop && row == kRowVcom) {
        s.vcom = Step(s.vcom, delta, kVcomCount);
        ApplyVcom();
        ShowHeader();
    } else if (y >= kRowTop && row == kRowWaveform) {
        ChangeVariant(delta);
    } else if (y >= kRowTop && row == kRowInterval) {
        s.interval = Step(s.interval, delta, kIntervalCount);
        ESP_LOGI(TAG, "interval: %d s", kIntervals[s.interval]);
        ShowHeader();
    } else if (y >= kHeaderH) {
        RunTest();
    }
}

} // namespace

void GhostTest_LogTemperature(const char* what) {
    Temps t;
    uint8_t tmst1 = 0;
    const int64_t t0 = esp_timer_get_time();
    t.tps_ok = ReadTpsTemperature(&t.tps_c, &tmst1);
    t.vcom_reg_mv = ReadTpsVcomMv();
    uint16_t raw = 0;
    t.gauge_ok = Bq27220Gauge::GetInstance().ReadTemperatureDeciK(raw);
    if (t.gauge_ok) t.gauge_deci_c = static_cast<int>(raw) - 2731;
    const int ms = static_cast<int>((esp_timer_get_time() - t0) / 1000);
    s_last = t;
    // epd_ambient_temperature() is the board's fixed 25 C (no sensor in
    // epd_board_metalio_eink4_plus.c); the updates pass 25 C as well.
    if (t.gauge_ok) {
        ESP_LOGI(TAG, "temp (%s): TPS %s%d C (TMST1 0x%02x), TPS VCOM -%d mV, battery %d.%d C, epdiy %.0f C (%d ms)",
                 what, t.tps_ok ? "" : "not read, last ", t.tps_c, tmst1, t.vcom_reg_mv, t.gauge_deci_c / 10,
                 std::abs(t.gauge_deci_c % 10), static_cast<double>(epd_ambient_temperature()), ms);
    } else {
        ESP_LOGI(TAG, "temp (%s): TPS %s%d C (TMST1 0x%02x), TPS VCOM -%d mV, battery n/a, epdiy %.0f C (%d ms)",
                 what, t.tps_ok ? "" : "not read, last ", t.tps_c, tmst1, t.vcom_reg_mv,
                 static_cast<double>(epd_ambient_temperature()), ms);
    }
}

bool GhostTest_Run() {
    if (!MetalioEpd_Ready()) return false;
    s.boot_vcom_mv = -system_info::PanelVcomMv();
    s.vcom = 1;
    for (int i = 0; i < kVcomCount; ++i) {
        if (kVcoms[i] == s.boot_vcom_mv) s.vcom = i;
    }
    if (kVcoms[s.vcom] != s.boot_vcom_mv) ApplyVcom();
    std::snprintf(s.status, sizeof(s.status), "残像の調査版: 下をタップで試験");
    ESP_LOGI(TAG, "ghost test screen (boot VCOM -%d mV)", s.boot_vcom_mv);
    Compose(Image::Before);
    viewer::ShowFrameWaveform(&MY_WAVEFORM);

    // The power key's release after switching on may come as a click.
    const int64_t ignore_power_until = esp_timer_get_time() + 2 * 1000 * 1000;
    bool touch_down = false;
    Bezel bezel = Bezel::None;
    bool leave = false;
    bool power_off = false;
    while (!leave) {
        if (MetalioKeys_TakeShutdownPulse()) {
            power_off = true;
            break;
        }
        if (MetalioKeys_TakeEdge()) {
            // Indices as app_main: 0 BOOT, 1 VOL+, 2 VOL-, 3 POWER.
            static bool down[4] = {};
            for (int i = 0; i < 4; ++i) {
                const bool d = MetalioKeys_IsDown(i);
                if (d == down[i]) continue;
                down[i] = d;
                if (!d && i == 0) leave = true;
                if (d && i == 1) ChangeVariant(1);
                if (d && i == 2) ChangeVariant(-1);
            }
        }
        if (MetalioKeys_TakePowerClick() && esp_timer_get_time() >= ignore_power_until) {
            MetalioVibe_Pulse();
            RunTest();
        }
        metalio_touch_point_t p;
        const bool pressed = metalio_touch_read(&p);
        if (pressed && !touch_down) bezel = HitBezel(p.raw_x, p.raw_y);
        if (!pressed && touch_down) {
            MetalioVibe_Pulse();
            switch (bezel) {
                case Bezel::Home: leave = true; break;
                case Bezel::Prev: ChangeVariant(-1); break;
                case Bezel::Next: ChangeVariant(1); break;
                case Bezel::None: HandleTap(p.x, p.y); break;
            }
        }
        touch_down = pressed;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (kVcoms[s.vcom] != s.boot_vcom_mv) {
        PanelPower_Off();
        epd_set_vcom(static_cast<uint16_t>(s.boot_vcom_mv));
        ESP_LOGI(TAG, "VCOM back to -%d mV", s.boot_vcom_mv);
    }
    ESP_LOGI(TAG, "ghost test screen left%s", power_off ? " (power off)" : "");
    return power_off;
}

#else

bool GhostTest_Run() {
    return false;
}

void GhostTest_LogTemperature(const char*) {}

#endif // CIP_GHOST
