/**
 * @file panel_power.cc
 * @brief Panel rails on for updates only; a short warm-up at touch down.
 */

#include "panel_power.h"

#include "diag.h"
#include "epd_board_metalio_eink4_plus.h"
#include "epdiy.h"

#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#define TAG "PanelPower"

namespace {

bool s_on = false;
bool s_warm = false;          // switched on ahead of an update (touch down), none yet
int64_t s_on_since_us = 0;
int64_t s_off_since_us = 0;
// For the diagnostic records (diag.h): how long the rails were on the
// time before, when an update last ended, the TPS65185 asleep since.
int64_t s_last_on_us = -1;
int64_t s_used_us = 0;
bool s_tps_slept = false;

// The driver's report of the power-up just done, counted (in memory only).
void NotePowerOn(PanelPowerSource source, int64_t up_us, int64_t done_us) {
    if (!diag::Enabled()) return;
    epd_board_metalio_eink4_plus_poweron_report_t report;
    epd_board_metalio_eink4_plus_poweron_report(&report);
    diag::PowerOnNote n;
    n.boot = s_off_since_us == 0;
    n.wake = s_tps_slept;
    n.off_ms = s_off_since_us != 0 ? (up_us - s_off_since_us) / 1000 : -1;
    n.on_before_ms = s_last_on_us >= 0 ? s_last_on_us / 1000 : -1;
    n.since_update_ms = s_used_us != 0 ? (up_us - s_used_us) / 1000 : -1;
    n.source = source == PANEL_POWER_FOR_TOUCH   ? diag::Source::Touch
               : source == PANEL_POWER_FOR_RETRY ? diag::Source::Retry
                                                 : diag::Source::Update;
    n.ms = static_cast<int>((done_us - up_us) / 1000);
    n.tries = report.tries > 0 ? report.tries : 1;
    n.failed_at = report.failed_at;
    n.regs = report.regs;
    n.p0 = report.p0;
    n.revid = report.revid;
    n.enable = report.enable;
    n.int1 = report.int1;
    n.int2 = report.int2;
    n.pg = report.pg;
    diag::NotePowerOn(n);
}

} // namespace

int PanelPower_OnFrom(PanelPowerSource source) {
    if (s_on) return 0;
    const int64_t t0 = esp_timer_get_time();
    // Let the TPS65185 finish its power-down sequence first: switched on
    // again ~30 ms after off, it missed the PWRUP edge (no power good) and
    // the driver's retry cost 0.5 s.
    const int64_t off_for_us = t0 - s_off_since_us;
    const int64_t min_off_us = static_cast<int64_t>(PANEL_POWER_MIN_OFF_MS) * 1000;
    if (s_off_since_us != 0 && off_for_us < min_off_us) {
        vTaskDelay(pdMS_TO_TICKS((min_off_us - off_for_us + 999) / 1000));
    }
    const int64_t up_us = esp_timer_get_time();
    epd_poweron();
    s_on = true;
    s_on_since_us = esp_timer_get_time();
    NotePowerOn(source, up_us, s_on_since_us);
    s_tps_slept = false;
    return static_cast<int>((s_on_since_us - t0) / 1000);
}

int PanelPower_On(void) {
    return PanelPower_OnFrom(PANEL_POWER_FOR_UPDATE);
}

void PanelPower_NoteTpsSleep(void) {
    s_tps_slept = true;
}

int PanelPower_Warm(void) {
    const int ms = PanelPower_OnFrom(PANEL_POWER_FOR_TOUCH);
    if (ms > 0) s_warm = true;
    return ms;
}

void PanelPower_Used(void) {
    // As the vendor does: off as soon as the waveform has ended. Rails left
    // on over a still image keep VCOM on the panel, and the ink slowly drifts
    // (the previous image seeps back into white areas).
    s_used_us = esp_timer_get_time();
    PanelPower_Off();
}

void PanelPower_Tick(void) {
    if (s_on && s_warm &&
        esp_timer_get_time() - s_on_since_us >= static_cast<int64_t>(PANEL_POWER_WARM_MS) * 1000) {
        PanelPower_Off(); // the touch did not lead to an update
    }
}

void PanelPower_Off(void) {
    s_warm = false;
    if (!s_on) return;
    epd_poweroff();
    s_on = false;
    s_off_since_us = esp_timer_get_time();
    s_last_on_us = s_off_since_us - s_on_since_us;
}

bool PanelPower_IsOn(void) {
    return s_on;
}
