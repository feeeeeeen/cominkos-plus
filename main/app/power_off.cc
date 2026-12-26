/**
 * @file power_off.cc
 * @brief Power-off sequence (reduced from the vendor PwrOffTask in power_hw.cc).
 */

#include "power_off.h"

#include "epd_board_metalio_eink4_plus.h"
#include "frontlight.h"
#include "metalio_sd.h"
#include "metalio_vibe.h"
#include "panel_power.h"

#include <atomic>

#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#define TAG "PowerOff"

static std::atomic<bool> s_requested{false};

void PowerOff_Request(void) {
    s_requested.store(true);
}

bool PowerOff_Requested(void) {
    return s_requested.load();
}

void PowerOff_Execute(void) {
    ESP_LOGI(TAG, "power off");
    PanelPower_Off();
    MetalioVibe_Set(false);
    epd_board_metalio_eink4_plus_pa_set(false);
    Frontlight::GetInstance().ForceAllLow();
    // Unmount so no FAT write is cut short by the power switch.
    MetalioSd_HoldPinsLow();
    vTaskDelay(pdMS_TO_TICKS(100));
    ESP_LOGI(TAG, "PWR_KEY pulse train");
    for (;;) {
        epd_board_metalio_eink4_plus_pwr_key_pulse_train();
        vTaskDelay(pdMS_TO_TICKS(200));
    }
}
