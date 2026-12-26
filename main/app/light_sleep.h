/**
 * @file light_sleep.h
 * @brief One light sleep with the board parked and put back
 *        (docs/power-ja.md): the steps of the
 *        vendor's power_hw_light_sleep_once() (power_policy/power_hw.cc,
 *        MIT) on this firmware's board calls, with the vendor's S31
 *        workarounds (boards/common/power_policy/s31_sleep).
 *
 * Before: the caller has closed the book (the card goes away), stopped the
 * background work and drawn the sleep screen. Parked for the sleep: the
 * charger's watch task, panel power, vibration, amplifier, the card (pins
 * held low), TPS65185 (asleep), the display bus (low), the accelerometer
 * INT, the expander keys (only the power key drives the shared INT on
 * GPIO2), the frontlight (low) and P5. Wakes: the power key (EXT1, INT
 * low) and an optional timer.
 *
 * After: everything back (P5, the card mounted again, the USB serial
 * console, the display bus, the charger's task); the frontlight stays low
 * and the panel's TPS65185 wakes with its next power-up. The memory
 * (PSRAM included) and the framebuffer are kept; esp_timer and the system
 * time go on counting through the sleep.
 *
 * The main sleep (app_main.cc EnterSleep()) and the test build
 * (sleep_test.cc, -DCIP_SLEEPTEST=1) both use this.
 */

#pragma once

#include <cstdint>

#include <esp_err.h>

namespace light_sleep {

enum class Wake : uint8_t {
    None,   // not asleep (the sleep could not be entered)
    Button, // the power key (EXT1), or a cause other than the timer
    Timer,  // the timer ran out
};

struct Result {
    bool entered = false;   // the CPU slept (false: the board was put back at once)
    bool cancelled = false; // not entered: the power key was pressed on the way (a wish to wake)
    const char* why = "";   // not entered: the step that failed, or what cancelled it
    esp_err_t err = ESP_OK;
    Wake wake = Wake::None;
    unsigned causes = 0;     // esp_sleep_get_wakeup_causes()
    bool power_low = false;  // the power key was down at the wake (read before the keys were restored)
    int64_t slept_us = 0;    // asleep
    int64_t restore_us = 0;  // from the wake to the board put back
    // The card mounted again: tries (0 = the
    // card was not parked), and whether the last one mounted it.
    int sd_tries = 0;
    bool sd_ok = true;
};

/** @brief At the very start of app_main(): the previous boot's sleep trace to the log, the S31 bias. */
void EarlyInit();

/** @brief Log the previous boot's sleep trace again (10, 30, 60 s after the start; the USB serial may miss the first). */
void ReportReset();

/**
 * @brief Park the board, light sleep, put the board back.
 * @param max_us Timer wake after this long (0 = the power key only).
 * @param pulse_on_key_wake A vibration as soon as the power key woke the
 *        device (the setting's strength; none when vibration is off)
 * @return The result; `entered` false when the sleep could not be armed
 *         (the board is back as it was; the caller may deep sleep instead),
 *         or `cancelled` when the power key was pressed on the way (down,
 *         or a click not yet taken, when the steps begin or before the keys
 *         are masked; down at the power key pin after that): the caller
 *         goes on as after a wake. A pending power click is taken then.
 */
Result Sleep(uint64_t max_us, bool pulse_on_key_wake = false);

} // namespace light_sleep
