/**
 * @file light_sleep.cc
 * @brief One light sleep with the board parked and put back (see
 *        light_sleep.h). Moved here from the stage 1 test (sleep_test.cc,
 *        500 sleeps on the device without a failure).
 */

#include "light_sleep.h"

#include "config.h"
#include "cx25601n.h"
#include "epd_board_metalio_eink4_plus.h"
#include "frontlight.h"
#include "metalio_accel.h"
#include "metalio_keys.h"
#include "metalio_sd.h"
#include "metalio_touch.h"
#include "metalio_vibe.h"
#include "panel_power.h"
#include "s31_sleep.h"

#include <cstdio>

#include <driver/gpio.h>
#include <esp_log.h>
#include <esp_rom_sys.h>
#include <esp_sleep.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG_ENABLED
#include <driver/usb_serial_jtag.h>
#include <hal/usb_serial_jtag_ll.h>
#endif

#define TAG "LightSleep"

namespace light_sleep {

namespace {

constexpr int kKeyPower = 3;                        // MetalioKeys index
constexpr int kUsbWaitMs = 600;                     // the USB serial back after the wake, for the log
constexpr int kMaskTries = 3;                       // the keys made ready for the sleep (100 ms apart)
constexpr int kSdTries = 3;                         // the card mounted again after the sleep
constexpr int kSdRetryWaitMs = 200;                 // between them, the card's lines held low

// What the board steps changed (vendor power_hw.cc's kLs*), to put back.
enum : unsigned {
    kLsSd = 1u << 0,
    kLsTps = 1u << 1,
    kLsBus = 1u << 2,
    kLsRails = 1u << 3,
};

// The USB serial's clock and pads again after the card (vendor
// ReviveUsjAfterSdRestore()), then a short wait for the host.
void ReviveUsbSerial() {
#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG_ENABLED
    usb_serial_jtag_ll_enable_bus_clock(true);
    usb_serial_jtag_ll_phy_set_defaults();
    usb_serial_jtag_ll_phy_enable_pad(true);
    for (int waited = 0; waited < kUsbWaitMs && !usb_serial_jtag_is_connected(); waited += 20) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
#endif
}

// The shared INT (GPIO2) must be high before EXT1 is armed, or the device
// wakes at once.
bool WaitIntHigh() {
    gpio_set_direction(IO_EXPANDER_INT_GPIO, GPIO_MODE_INPUT);
    gpio_pullup_en(IO_EXPANDER_INT_GPIO);
    gpio_pulldown_dis(IO_EXPANDER_INT_GPIO);
    for (int i = 0; i < 30; ++i) {
        if (gpio_get_level(IO_EXPANDER_INT_GPIO) != 0) return true;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return false;
}

// The power key at the wake, before the keys are restored (vendor ReadPowerPinLow()).
bool ReadPowerPinLow() {
    uint8_t port = 0xFF;
    if (!epd_board_metalio_eink4_plus_ioexp_read_port(EPD_IO_POWER >> 3, &port)) return false;
    return (port & (1u << (EPD_IO_POWER & 7))) == 0;
}

// What Restore() spent on each part, for the log
// (docs/power-ja.md 3.2: what a panel update could overlap).
struct RestoreTimes {
    int rails_ms = 0; // P5 and the panel's rails
    int sd_ms = 0;    // the card mounted again
    int usb_ms = 0;   // the USB serial again (and its wait for the host)
    int bus_ms = 0;   // the panel's bus, the charger task
    int sd_tries = 0; // mounts tried (0: the card was not parked)
    bool sd_ok = true;
};
RestoreTimes s_restore_times;

int MsSince(int64_t* t) {
    const int64_t now = esp_timer_get_time();
    const int ms = static_cast<int>((now - *t) / 1000);
    *t = now;
    return ms;
}

// Put back what `applied` says was changed (vendor SleepAbort() and the
// wake side of power_hw_light_sleep_once(), all at once).
void Restore(unsigned applied) {
    RestoreTimes times;
    int64_t t = esp_timer_get_time();
    if ((applied & kLsRails) != 0) {
        if (epd_board_metalio_eink4_plus_sleep_restore_rails() != ESP_OK) ESP_LOGE(TAG, "rail restore failed");
        Frontlight::GetInstance().ForceAllLow();
    }
    times.rails_ms = MsSince(&t);
    s31_sleep::Checkpoint(s31_sleep::Phase::BeforeSdRestore, applied);
    if ((applied & kLsSd) != 0) {
        // A failed mount is tried again: the card's lines held low as for
        // the sleep (the driver's own steps), a pause, then the mount. All
        // failing: on without the card, as before (said in the log).
        times.sd_ok = false;
        while (times.sd_tries < kSdTries && !times.sd_ok) {
            if (times.sd_tries > 0) {
                ESP_LOGW(TAG, "SD mount failed after the sleep (try %d of %d): again in %d ms", times.sd_tries,
                         kSdTries, kSdRetryWaitMs);
                MetalioSd_HoldPinsLow();
                vTaskDelay(pdMS_TO_TICKS(kSdRetryWaitMs));
            }
            ++times.sd_tries;
            times.sd_ok = MetalioSd_Init();
        }
        if (!times.sd_ok) {
            ESP_LOGE(TAG, "SD mount failed after the sleep, %d tries: going on without the card", times.sd_tries);
        } else if (times.sd_tries > 1) {
            ESP_LOGW(TAG, "SD mounted after the sleep at try %d", times.sd_tries);
        }
        times.sd_ms = MsSince(&t);
        ReviveUsbSerial();
        times.usb_ms = MsSince(&t);
    }
    s31_sleep::Checkpoint(s31_sleep::Phase::BeforeBusRestore, applied);
    if ((applied & kLsBus) != 0) epd_board_metalio_eink4_plus_bus_restore();
    cx25601n_vreg_resume_after_sleep();
    times.bus_ms = MsSince(&t);
    s31_sleep::Checkpoint(s31_sleep::Phase::Restored, applied);
    metalio_touch_set_feed_paused(false); // a touch seen meanwhile is delivered now
    s_restore_times = times;
}

// The keys made ready for the sleep (only the power key drives the INT).
// A failed I2C step (the shared bus busy) is tried again.
esp_err_t MaskKeys() {
    esp_err_t err = ESP_FAIL;
    for (int i = 0; i < kMaskTries; ++i) {
        err = MetalioKeys_MaskForSleep();
        if (err == ESP_OK) return ESP_OK;
        ESP_LOGW(TAG, "key mask failed (%s), try %d/%d", esp_err_to_name(err), i + 1, kMaskTries);
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    return err;
}

} // namespace

void EarlyInit() {
    s31_sleep::CaptureReset(); // the previous boot's sleep trace (RTC memory) to the log
    s31_sleep::Init();
}

void ReportReset() {
    s31_sleep::ReportReset();
}

Result Sleep(uint64_t max_us, bool pulse_on_key_wake) {
    Result result;
    // The power key pressed while the sleep is under way (its screen up):
    // the user wants the device awake, not asleep and not deep asleep. A
    // power click that asked for the sleep was taken before (by the caller);
    // one here, or the key down, is a new press.
    const auto key_pressed = []() { return MetalioKeys_IsDown(kKeyPower) || MetalioKeys_HasPowerClick(); };
    if (key_pressed()) {
        ESP_LOGI(TAG, "light sleep cancelled: the power key before the steps");
        MetalioKeys_TakePowerClick();
        result.cancelled = true;
        result.why = "power key before the steps";
        return result;
    }

    const int64_t t_start = esp_timer_get_time();
    unsigned applied = 0;
    s31_sleep::BeginCycle();
    s31_sleep::Checkpoint(s31_sleep::Phase::Admission, applied);
    cx25601n_vreg_suspend_for_sleep(); // between its I2C steps (cx25601n.cc)
    // No touch reads on the shared bus from here (vendor: paused before its
    // light sleep); P5, which the touch chip may hang on, is cut below.
    metalio_touch_set_feed_paused(true);
    PanelPower_Off();
    MetalioVibe_Set(false);
    epd_board_metalio_eink4_plus_pa_set(false);

    auto abort = [&](esp_err_t err, const char* why, bool keys_masked, bool cancelled = false) {
        if (cancelled) {
            ESP_LOGI(TAG, "light sleep cancelled: %s", why);
        } else {
            ESP_LOGW(TAG, "light sleep not entered: %s", why);
        }
        if (keys_masked) MetalioKeys_ResumeAfterSleep();
        Restore(applied);
        if (cancelled) MetalioKeys_TakePowerClick();
        result.err = err;
        result.cancelled = cancelled;
        result.why = why;
        result.restore_us = esp_timer_get_time() - t_start;
        const RestoreTimes& rt = s_restore_times;
        result.sd_tries = rt.sd_tries;
        result.sd_ok = rt.sd_ok;
        ESP_LOGI(TAG, "board back in %lld ms from the start of the steps | P5 %d, SD %d, USB serial %d, bus %d ms",
                 static_cast<long long>(result.restore_us / 1000), rt.rails_ms, rt.sd_ms, rt.usb_ms, rt.bus_ms);
        return result;
    };
    // After the keys are masked their task no longer samples: the pin itself.
    auto cancelled_at_pin = [&](const char* why) {
        return ReadPowerPinLow() ? abort(ESP_OK, "power key down", true, true)
                                 : abort(ESP_ERR_INVALID_STATE, why, true);
    };

    if (!MetalioSd_HoldPinsLow()) return abort(ESP_ERR_INVALID_STATE, "card", false);
    MetalioSd_LatchForSleep();
    applied |= kLsSd;
    if (epd_board_metalio_eink4_plus_tps_enter_sleep() != ESP_OK) return abort(ESP_FAIL, "TPS65185", false);
    applied |= kLsTps;
    PanelPower_NoteTpsSleep(); // the next power-up is one after a sleep (diag.h)
    epd_board_metalio_eink4_plus_bus_hold_low();
    applied |= kLsBus;
    MetalioAccel_ReleaseIntLine();
    s31_sleep::Checkpoint(s31_sleep::Phase::HardwareParked, applied);

    if (key_pressed()) return abort(ESP_OK, "power key while parking", false, true);
    if (MaskKeys() != ESP_OK) return abort(ESP_FAIL, "key mask", true);
    if (MetalioKeys_HasPowerClick()) return abort(ESP_OK, "power click while masking", true, true);
    if (!epd_board_metalio_eink4_plus_ioexp_enable_power_wake_pin()) return cancelled_at_pin("power key input");
    if (!WaitIntHigh()) return cancelled_at_pin("INT stays low");
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    if (!esp_sleep_is_valid_wakeup_gpio(IO_EXPANDER_INT_GPIO) ||
        esp_sleep_enable_ext1_wakeup_io(1ULL << IO_EXPANDER_INT_GPIO, ESP_EXT1_WAKEUP_ANY_LOW) != ESP_OK) {
        return abort(ESP_ERR_INVALID_STATE, "EXT1", true);
    }
    if (max_us > 0 && esp_sleep_enable_timer_wakeup(max_us) != ESP_OK) {
        esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_EXT1);
        return abort(ESP_ERR_INVALID_STATE, "timer", true);
    }
    s31_sleep::Checkpoint(s31_sleep::Phase::WakeArmed, applied);
    applied |= kLsRails; // the restore is owed from the first try (vendor)
    Frontlight::GetInstance().ForceAllLow();
    if (epd_board_metalio_eink4_plus_sleep_cut_rails() != ESP_OK) {
        esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_EXT1);
        esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER);
        return abort(ESP_FAIL, "P5 cut", true);
    }
    epd_board_metalio_eink4_plus_bus_latch_for_sleep();

    ESP_LOGI(TAG, "light sleep (timer %llu s)", static_cast<unsigned long long>(max_us / 1000000));
    std::fflush(stdout);
    s31_sleep::Checkpoint(s31_sleep::Phase::BeforeSleep, applied);
    const int64_t t_sleep = esp_timer_get_time();
    result.entered = true;
    result.err = s31_sleep::LightSleep(applied);
    const int64_t t_wake = esp_timer_get_time();
    result.causes = esp_sleep_get_wakeup_causes();
    result.power_low = ReadPowerPinLow();
    // The timer only when the power key had no part in it.
    const bool timer = (result.causes & (1u << ESP_SLEEP_WAKEUP_TIMER)) != 0;
    const bool key = (result.causes & (1u << ESP_SLEEP_WAKEUP_EXT1)) != 0;
    result.wake = timer && !key && !result.power_low ? Wake::Timer : Wake::Button;
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_EXT1);
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER);
    const esp_err_t keys_err = MetalioKeys_ResumeAfterSleep();
    if (keys_err == ESP_OK) s31_sleep::Checkpoint(s31_sleep::Phase::KeysRestored, applied);
    if (result.err == ESP_OK) result.err = keys_err;
    // The press felt at once (the screen changes only a second later). The
    // motor is on the expander, back with the keys.
    if (pulse_on_key_wake && result.wake == Wake::Button) MetalioVibe_Pulse();
    const int keys_ms = static_cast<int>((esp_timer_get_time() - t_wake) / 1000);
    Restore(applied);
    result.slept_us = t_wake - t_sleep;
    result.restore_us = esp_timer_get_time() - t_wake;
    const RestoreTimes& rt = s_restore_times;
    result.sd_tries = rt.sd_tries;
    result.sd_ok = rt.sd_ok;
    ESP_LOGI(TAG,
             "woke (%s, causes 0x%x, power key %s) after %lld s; board back in %lld ms (%s) | keys %d, P5 %d, SD %d, "
             "USB serial %d, bus %d ms",
             result.wake == Wake::Timer ? "timer" : "power key", result.causes, result.power_low ? "down" : "up",
             static_cast<long long>(result.slept_us / 1000000), static_cast<long long>(result.restore_us / 1000),
             esp_err_to_name(result.err), keys_ms, rt.rails_ms, rt.sd_ms, rt.usb_ms, rt.bus_ms);
    return result;
}

} // namespace light_sleep
