/**
 * @file page_view.cc
 * @brief Page image -> 4 bpp frame -> panel.
 */

#include "page_view.h"

#include "fb_blit.h"
#include "hw_image.h"

#include "epd_logical.h"
#include "epdiy.h"
#include "metalio_epd.h"
#include "my_waveform.h"
#include "panel_power.h"
#include "psram_gate.h"
#ifdef CIP_GHOST
#include "ghost_test.h"
#endif

#include <atomic>
#include <cstring>

#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

// render.c: groups of 16 pixels of the last update marked unchanged / white, and all of them.
extern "C" void epd_idle_counts(uint32_t* unchanged, uint32_t* white, uint32_t* groups, uint32_t* eights,
                                uint32_t* fours);
// render_lcd.c: the periods between the phase starts of the last update.
extern "C" void epd_lcd_get_timing(int* average, int* minimum, int* maximum);
#ifdef CIP_FAULT
// render_lcd.c: this many of the coming updates fail midway.
extern "C" volatile int epd_lcd_test_fail_updates;
#endif

namespace viewer {

namespace {

constexpr const char* TAG = "page_view";
constexpr int kTemperatureC = 25; // Same fixed value as the vendor refresh path

int ElapsedMs(int64_t since_us) {
    return static_cast<int>((esp_timer_get_time() - since_us) / 1000);
}

} // namespace

size_t FrameBytes() {
    return static_cast<size_t>(epd_width()) / 2 * epd_height();
}

// RenderImage() and the steps of a page: page_render.cc.

const char* RefreshName(Refresh refresh) {
    switch (refresh) {
        case Refresh::Gl16: return "GL16";
        case Refresh::Du: return "DU";
        case Refresh::Gc16: break;
    }
    return "GC16";
}

const char* WaveformSetName(WaveformSet waveforms) {
    switch (waveforms) {
        case WaveformSet::Trimmed: return "trimmed";
        case WaveformSet::Gray8: return "gray8";
        case WaveformSet::Strong: return "strong";
        case WaveformSet::Full: break;
    }
    return "full";
}

namespace {

// EPDiy drawing mode for a refresh kind.
EpdDrawMode ModeFor(Refresh refresh) {
    switch (refresh) {
        case Refresh::Gl16: return MODE_GL16;
        case Refresh::Du: return MODE_DU;
        case Refresh::Gc16: break;
    }
    return MODE_GC16;
}

// Waveform for this update, chosen as the vendor's ProfileWaveform() does:
// trimmed GC16 / GL16 when available, the 8-gray GL for GL16 on Gray8,
// the stretched full tables on Strong.
const EpdWaveform* PickWaveform(Refresh refresh, WaveformSet waveforms) {
    if (refresh == Refresh::Du) return &MY_WAVEFORM; // DU as the test screen uses it
    if (waveforms == WaveformSet::Strong) {
        return my_waveform_strong() != nullptr ? my_waveform_strong() : &MY_WAVEFORM;
    }
    if (waveforms == WaveformSet::Gray8 && refresh == Refresh::Gl16 && my_waveform_gray8() != nullptr) {
        return my_waveform_gray8();
    }
    if (waveforms != WaveformSet::Full && my_waveform_fast() != nullptr) return my_waveform_fast();
    return &MY_WAVEFORM;
}

int s_last_power_on_ms = 0;

// A waveform phase that started late: the panel held the previous phase's
// voltages for longer than the waveform means (wrong grays, with no error
// from EPDiy). Seen when the task that steps the phases (this one) was kept
// off the CPU (docs/display-ja.md 8.). A phase is 11.8 ms.
void WarnLatePhases() {
    constexpr int kLateUs = 20000;
    static int s_seen[3] = {0, 0, 0};
    int avg = 0;
    int min = 0;
    int max = 0;
    epd_lcd_get_timing(&avg, &min, &max);
    // The numbers stay as they are when an update drew nothing.
    if (avg == s_seen[0] && min == s_seen[1] && max == s_seen[2]) return;
    s_seen[0] = avg;
    s_seen[1] = min;
    s_seen[2] = max;
    // How much of the difference frame the phases did not have to read
    // (lut_s31_fast.h): the line feeders' load in this update.
    uint32_t unchanged = 0;
    uint32_t white = 0;
    uint32_t groups = 0;
    uint32_t eights = 0;
    uint32_t fours = 0;
    epd_idle_counts(&unchanged, &white, &groups, &eights, &fours);
    if (groups > 0) {
        // Marks are for 16 pixels; what marks for 8 or 4 would cover, to compare.
        ESP_LOGI(TAG,
                 "update: %u%% of the 16-pixel groups unchanged, %u%% white on white (groups of 8: %u%%, of 4: %u%%; "
                 "phase avg %d us)",
                 static_cast<unsigned>(unchanged * 100 / groups), static_cast<unsigned>(white * 100 / groups),
                 static_cast<unsigned>(eights * 50 / groups), static_cast<unsigned>(fours * 25 / groups), avg);
    }
    if (max >= kLateUs) {
        ESP_LOGW(TAG, "late waveform phase: period avg %d min %d max %d us (core %d)", avg, min, max,
                 static_cast<int>(xPortGetCoreID()));
    }
}

// What prepares a page in the background right now (SetBackgroundStage()).
std::atomic<const char*> s_stage{"idle"};

// The panel does not show what EPDiy thinks it shows: an update failed
// midway and could not be redrawn. Until a whole-screen GC16 has driven
// every pixel, updates of only the changed pixels would leave the
// half-drawn image where the framebuffer did not change.
bool s_panel_unknown = false;

#ifdef CIP_FAULT
// Test builds (-DCIP_FAULT=K): every kFaultEvery-th update fails K times in
// a row, a third of the way into its waveform. -DCIP_FAULT_OLD=1 also brings
// back the handling before 2026-11-22 (whole screen: one more try; area:
// none), to see the image that stays (docs/development-ja.md 2.3).
constexpr int kFaultEvery = 4;
int s_fault_count = 0;

void ArmFault() {
    if (++s_fault_count % kFaultEvery != 0) return;
    epd_lcd_test_fail_updates = CIP_FAULT;
    ESP_LOGW(TAG, "test: this update fails %d time(s)", CIP_FAULT);
}

void DisarmFault() {
    epd_lcd_test_fail_updates = 0;
}
#else
void ArmFault() {}
void DisarmFault() {}
#endif

// The background's heavy PSRAM steps (the resize) stay out for a scope: one
// panel update (psram_gate.h).
class UpdateHold {
public:
    UpdateHold() {
        static const bool hooked = [] {
            page_image::g_rowChunkBegin = [] { PsramGate_HeavyBegin(); };
            page_image::g_rowChunkEnd = [] { PsramGate_HeavyEnd(); };
            return true;
        }();
        (void)hooked;
        PsramGate_HoldBegin();
    }
    ~UpdateHold() { PsramGate_HoldEnd(); }
    UpdateHold(const UpdateHold&) = delete;
    UpdateHold& operator=(const UpdateHold&) = delete;
};

// Rails off for a moment between tries: the background work that starved
// the update gets its time (and the rails are not left on, panel_power.h).
void PauseBeforeRetry() {
    PanelPower_Off();
    vTaskDelay(pdMS_TO_TICKS(200));
    PanelPower_OnFrom(PANEL_POWER_FOR_RETRY);
}

// Every pixel driven, with the full standard waveform (as ShowFullRefresh()).
// Twice at most: stopped midway, a GC16 leaves the screen inverted.
EpdDrawError DrawClean(EpdiyHighlevelState* hl) {
    epd_hl_waveform(hl, &MY_WAVEFORM);
    EpdDrawError err = EPD_DRAW_SUCCESS;
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (attempt > 0) {
            ESP_LOGW(TAG, "whole-screen GC16 failed err=0x%x: once more (background: %s)",
                     static_cast<unsigned>(err), s_stage.load());
            PauseBeforeRetry();
        }
        {
            UpdateHold hold;
            err = epd_hl_update_screen_full(hl, MODE_GC16, kTemperatureC);
        }
        if (err == EPD_DRAW_SUCCESS) break;
    }
    return err;
}

// One panel update with what follows when it fails. A failure (a line
// buffer underrun, docs/display-ja.md) leaves the panel half drawn
// and EPDiy's idea of the screen as it was before:
//   1. the same update again finishes the change;
//   2. if that fails too: rails off for a moment (the background work that
//      starved the update gets its time), then a whole-screen GC16, twice
//      at most;
//   3. if that fails: s_panel_unknown, and the next update is the GC16.
// `whole_screen`: ShowFrame() (ShowArea() was not drawn again before
// 2026-11-22: its half-drawn panel stayed when the page came back).
template <typename Update>
EpdDrawError DrawRecovering(EpdiyHighlevelState* hl, const char* what, bool whole_screen, Update&& update) {
    (void)whole_screen;
    ArmFault();
    EpdDrawError err = EPD_DRAW_SUCCESS;
    if (s_panel_unknown) {
        ESP_LOGW(TAG, "%s: the panel was left half drawn: whole-screen GC16 instead", what);
    } else {
        {
            UpdateHold hold;
            err = update();
        }
        if (err == EPD_DRAW_SUCCESS) {
            DisarmFault();
            return err;
        }
        ++g_update_failures;
#if defined(CIP_FAULT) && defined(CIP_FAULT_OLD)
        if (!whole_screen) {
            DisarmFault();
            ESP_LOGE(TAG, "%s failed err=0x%x (old handling: not drawn again)", what, static_cast<unsigned>(err));
            return err;
        }
#endif
        ESP_LOGW(TAG, "%s failed err=0x%x: drawing again (background: %s)", what, static_cast<unsigned>(err),
                 s_stage.load());
        {
            UpdateHold hold;
            err = update();
        }
        if (err == EPD_DRAW_SUCCESS) {
            DisarmFault();
            return err;
        }
#if defined(CIP_FAULT) && defined(CIP_FAULT_OLD)
        DisarmFault();
        ESP_LOGE(TAG, "%s failed again err=0x%x (old handling: left as it is)", what, static_cast<unsigned>(err));
        return err;
#endif
        ESP_LOGE(TAG, "%s failed again err=0x%x: whole-screen GC16 (background: %s)", what,
                 static_cast<unsigned>(err), s_stage.load());
        PauseBeforeRetry();
    }
    err = DrawClean(hl);
    s_panel_unknown = err != EPD_DRAW_SUCCESS;
    DisarmFault();
    if (s_panel_unknown) {
        ESP_LOGE(TAG, "whole-screen GC16 failed err=0x%x: the next update draws it", static_cast<unsigned>(err));
    } else {
        ESP_LOGW(TAG, "panel redrawn with a whole-screen GC16");
    }
    return err;
}

} // namespace

int g_update_failures = 0;

int LastPowerOnMs() {
    return s_last_power_on_ms;
}

void SetBackgroundStage(const char* stage) {
    s_stage.store(stage);
}

bool BackgroundIdle() {
    return std::strcmp(s_stage.load(), "idle") == 0;
}

bool ShowFrame(const uint8_t* frame, int* update_ms, Refresh refresh, WaveformSet waveforms) {
    if (!MetalioEpd_Ready()) return false;
    EpdiyHighlevelState* hl = MetalioEpd_Hl();
    if (frame != nullptr) std::memcpy(epd_hl_get_framebuffer(hl), frame, FrameBytes());

    const int64_t t0 = esp_timer_get_time();
    // Switch waveforms between updates only (the vendor does the same).
    epd_hl_waveform(hl, PickWaveform(refresh, waveforms));
    s_last_power_on_ms = PanelPower_On(); // may be on already (touch down): see panel_power.h
#ifdef CIP_GHOST
    GhostTest_LogTemperature(RefreshName(refresh));
#endif
    // A whole-screen GC16 is a clean (the periodic ghost clean, opening a
    // book, the bookshelf, a redraw): every pixel is driven, also those that
    // do not change. epd_hl_update_screen() skips unchanged pixels, so areas
    // that stayed white were never refreshed and slowly went dark
    //. GL16 page turns and DU keep skipping them.
    const EpdDrawError err = DrawRecovering(hl, "panel update", true, [&] {
        return refresh == Refresh::Gc16 ? epd_hl_update_screen_full(hl, ModeFor(refresh), kTemperatureC)
                                        : epd_hl_update_screen(hl, ModeFor(refresh), kTemperatureC);
    });
    PanelPower_Used();
    WarnLatePhases();
    // Other screens (test, USB) draw with the full set.
    epd_hl_waveform(hl, &MY_WAVEFORM);
    if (update_ms != nullptr) *update_ms = ElapsedMs(t0);
    return err == EPD_DRAW_SUCCESS;
}

bool ShowFullRefresh(int* update_ms) {
    int ms = 0;
    const bool ok = ShowFrame(nullptr, &ms, Refresh::Gc16, WaveformSet::Full);
    if (update_ms != nullptr) *update_ms = ms;
    if (ok) ESP_LOGI(TAG, "full refresh (every pixel, GC16 full waveform) %d ms (power on %d)", ms, s_last_power_on_ms);
    return ok;
}

bool ShowArea(int x, int y, int w, int h, Refresh refresh, WaveformSet waveforms, int* update_ms) {
    if (!MetalioEpd_Ready()) return false;
    EpdiyHighlevelState* hl = MetalioEpd_Hl();
    // Portrait (x, y, w, h) -> native landscape (see epd_logical.h).
    EpdRect area;
    area.x = y;
    area.y = EPD_LOGICAL_W - x - w;
    area.width = h;
    area.height = w;
    const int64_t t0 = esp_timer_get_time();
    epd_hl_waveform(hl, PickWaveform(refresh, waveforms));
    s_last_power_on_ms = PanelPower_On();
#ifdef CIP_GHOST
    GhostTest_LogTemperature("area");
#endif
    const EpdDrawError err = DrawRecovering(hl, "area update", false, [&] {
        return epd_hl_update_area(hl, ModeFor(refresh), kTemperatureC, area);
    });
    PanelPower_Used();
    WarnLatePhases();
    epd_hl_waveform(hl, &MY_WAVEFORM);
    if (update_ms != nullptr) *update_ms = ElapsedMs(t0);
    return err == EPD_DRAW_SUCCESS;
}

#ifdef CIP_GHOST
bool ShowFrameWaveform(const EpdWaveform* waveform, int* update_ms) {
    if (!MetalioEpd_Ready()) return false;
    EpdiyHighlevelState* hl = MetalioEpd_Hl();
    const int64_t t0 = esp_timer_get_time();
    epd_hl_waveform(hl, waveform);
    s_last_power_on_ms = PanelPower_On();
    GhostTest_LogTemperature("ghost GC16");
    const EpdDrawError err = DrawRecovering(hl, "ghost update", true, [&] {
        return epd_hl_update_screen_full(hl, MODE_GC16, kTemperatureC);
    });
    PanelPower_Used();
    WarnLatePhases();
    epd_hl_waveform(hl, &MY_WAVEFORM);
    if (update_ms != nullptr) *update_ms = ElapsedMs(t0);
    return err == EPD_DRAW_SUCCESS;
}
#endif

bool ShowImage(const uint8_t* data, size_t size, const ViewSettings& settings, ViewStats* stats) {
    ViewStats local;
    ViewStats& st = stats ? *stats : local;
    if (!MetalioEpd_Ready()) return false;
    if (!RenderImage(data, size, settings, epd_hl_get_framebuffer(MetalioEpd_Hl()), &st)) return false;
    return ShowFrame(nullptr, &st.update_ms);
}

} // namespace viewer
