/**
 * @file deep_sleep.cc
 * @brief Deep sleep with a power key wake (see deep_sleep.h).
 */

#include "deep_sleep.h"

#include "config.h"
#include "epd_board_metalio_eink4_plus.h"
#include "frontlight.h"
#include "metalio_accel.h"
#include "metalio_keys.h"
#include "metalio_sd.h"
#include "metalio_vibe.h"
#include "panel_power.h"
#include "power_off.h"

#include <cstring>

#include <driver/gpio.h>
#include <driver/rtc_io.h>
#include <esp_attr.h>
#include <esp_log.h>
#include <esp_sleep.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#define TAG "DeepSleep"

namespace deep_sleep {

namespace {

constexpr uint32_t kNoteMagic = 0x32495053; // "SPI2": the note with `home` ("CIPS" before)
constexpr int kKeyPower = 3;                 // MetalioKeys index
constexpr int64_t kReleaseWaitUs = 5 * 1000 * 1000;

// Kept through the deep sleep (RTC memory), not through a power cut.
struct RtcNote {
    uint32_t magic;
    int32_t power_off_minutes;
    int32_t cover; // 1: the cover sleep screen is on the panel
    int32_t home;  // 1: slept from the home screen, 2: from the EPUB bookshelf (stage E4)
    char book[256];
};
RTC_NOINIT_ATTR RtcNote s_note;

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

[[noreturn]] void GiveUp(const char* why) {
    // Without a wake source the device could only be woken by a reset:
    // power off instead (the panel shows the sleep screen).
    ESP_LOGE(TAG, "cannot sleep (%s): powering off", why);
    PowerOff_Execute();
    for (;;) vTaskDelay(portMAX_DELAY);
}

} // namespace

Note TakeWake() {
    Note note;
    const bool valid = s_note.magic == kNoteMagic;
    const uint32_t cause = esp_sleep_get_wakeup_causes(); // one bit per esp_sleep_wakeup_cause_t
    // The power key wins when both fired.
    if (valid && (cause & (1u << ESP_SLEEP_WAKEUP_TIMER))) note.wake = Wake::Timer;
    if (valid && (cause & (1u << ESP_SLEEP_WAKEUP_EXT1))) note.wake = Wake::Button;
    if (note.wake != Wake::None) {
        s_note.book[sizeof(s_note.book) - 1] = '\0';
        note.book = s_note.book;
        note.power_off_minutes = s_note.power_off_minutes;
        note.cover = s_note.cover == 1;
        note.home = s_note.home == 1;
        note.books = s_note.home == 2;
    }
    ESP_LOGI(TAG, "wake causes 0x%x, note %s -> %s%s%s", static_cast<int>(cause), valid ? "kept" : "none",
             note.wake == Wake::Button ? "power key" : note.wake == Wake::Timer ? "power-off timer" : "normal start",
             note.book.empty() ? "" : ", book ", note.book.c_str());    s_note.magic = 0;
    return note;
}

void Enter(const std::string& book, uint64_t power_off_after_us, int power_off_minutes, bool cover, bool home,
           bool books) {
    s_note.magic = kNoteMagic;
    s_note.power_off_minutes = power_off_minutes;
    s_note.cover = cover ? 1 : 0;
    s_note.home = home ? 1 : books ? 2 : 0;
    std::strncpy(s_note.book, book.c_str(), sizeof(s_note.book) - 1);
    s_note.book[sizeof(s_note.book) - 1] = '\0';
    if (book.size() >= sizeof(s_note.book)) s_note.book[0] = '\0'; // too long: the bookshelf instead

    // The power key that asked for the sleep must be let go first: its
    // release would drive the INT and wake the device at once.
    const int64_t until = esp_timer_get_time() + kReleaseWaitUs;
    while (MetalioKeys_IsDown(kKeyPower) && esp_timer_get_time() < until) vTaskDelay(pdMS_TO_TICKS(20));

    // Panel, vibration, amplifier and light off; the light pins held low.
    PanelPower_Off();
    MetalioVibe_Set(false);
    epd_board_metalio_eink4_plus_pa_set(false);
    Frontlight::GetInstance().ForceAllLow();
    gpio_hold_en(FL_COOL_PIN);
    gpio_hold_en(FL_WARM_PIN);

    // Card unmounted, its pins held low; TPS65185 asleep; display bus low.
    MetalioSd_HoldPinsLow();
    MetalioSd_LatchForSleep();
    if (epd_board_metalio_eink4_plus_tps_enter_sleep() != ESP_OK) ESP_LOGW(TAG, "TPS sleep failed");
    epd_board_metalio_eink4_plus_bus_hold_low();

    // Only the power key may drive the shared INT: the accelerometer lets
    // it go, the other expander keys become outputs.
    MetalioAccel_ReleaseIntLine();
    if (MetalioKeys_MaskForSleep() != ESP_OK) GiveUp("key mask");
    if (!epd_board_metalio_eink4_plus_ioexp_enable_power_wake_pin()) GiveUp("power key input");
    if (!WaitIntHigh()) GiveUp("INT stays low");
    if (epd_board_metalio_eink4_plus_sleep_cut_rails() != ESP_OK) ESP_LOGW(TAG, "P5 cut failed");

    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    if (!esp_sleep_is_valid_wakeup_gpio(IO_EXPANDER_INT_GPIO) ||
        esp_sleep_enable_ext1_wakeup_io(1ULL << IO_EXPANDER_INT_GPIO, ESP_EXT1_WAKEUP_ANY_LOW) != ESP_OK) {
        GiveUp("EXT1");
    }
    // Keep the INT's pull-up through the sleep (the RTC IO domain).
    rtc_gpio_pullup_en(IO_EXPANDER_INT_GPIO);
    rtc_gpio_pulldown_dis(IO_EXPANDER_INT_GPIO);
    if (power_off_after_us > 0 && esp_sleep_enable_timer_wakeup(power_off_after_us) != ESP_OK) {
        ESP_LOGW(TAG, "timer wake not armed: no auto power-off while asleep");
    }
    ESP_LOGI(TAG, "deep sleep (power-off timer %llu s, book %s)",
             static_cast<unsigned long long>(power_off_after_us / 1000000), s_note.book[0] ? s_note.book : "-");
    vTaskDelay(pdMS_TO_TICKS(20)); // let the log out
    esp_deep_sleep_start();
}

} // namespace deep_sleep
