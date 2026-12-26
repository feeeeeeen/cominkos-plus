/**
 * @file bh1098.cc
 * @brief BH1098 bring-up and read-only VCOM record access.
 *
 * Command sequence and record format follow the vendor MetalioAudio and
 * PanelVcom modules (v2.0.80): power-cycle P14, wait for the rail to settle,
 * "AT+RX=2", "AT+MODE=1" (ack "SET MODE 1"), then "AT+RDATA=470".
 * Since v2.0.83 the vendor no longer power-cycles P14 at boot (the chip
 * runs from the rail as it is, the mode is set on a worker task):
 * Bh1098_Open() + Bh1098_StartQuery() do the same; Bh1098_Init() keeps the
 * reset for a chip that did not answer without it.
 */

#include "bh1098.h"

#include "config.h"
#include "epd_board_metalio_eink4_plus.h"
#include "simple_uart.hpp"

#include <atomic>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#define TAG "Bh1098"

namespace {

constexpr int kVcomSlot = 470;            // Data slot reserved by the vendor for VCOM
constexpr int kModeRetries = 3;           // Extra attempts after the first one
constexpr int kBootSettleMs = 700;        // Chip start-up time after the rail returns
constexpr int kAckTimeoutMs = 1000;       // "SET MODE 1" acknowledgement timeout
constexpr int kReadTimeoutMs = 1800;      // "AT+RDATA" reply timeout

std::mutex s_mutex;
char s_line[256];
size_t s_length = 0;
bool s_overflow = false;
// Pending exchange: a reply line starting with s_expect, or ERROR/FAIL.
char s_expect[48];
bool s_waiting = false;
bool s_received = false;
char s_reply[256];
bool s_ready = false;
#ifdef CIP_AUDIOTEST
bool s_log_lines = false; // every reply line to the log (Bh1098_TestLogLines())
#endif

void OnUartData(const std::vector<uint8_t>& data) {
    std::lock_guard<std::mutex> lock(s_mutex);
    for (uint8_t c : data) {
        if (c == '\r' || c == '\n') {
            s_line[s_length] = 0;
#ifdef CIP_AUDIOTEST
            if (s_log_lines && s_length > 0) {
                ESP_LOGI(TAG, "rx @%lld ms: '%s'%s", static_cast<long long>(esp_timer_get_time() / 1000), s_line,
                         s_overflow ? " (cut)" : "");
            }
#endif
            if (s_waiting && !s_overflow && s_length > 0 &&
                (strstr(s_line, s_expect) != nullptr || strstr(s_line, "ERROR") != nullptr ||
                 strstr(s_line, "FAIL") != nullptr)) {
                snprintf(s_reply, sizeof(s_reply), "%s", s_line);
                s_received = true;
                s_waiting = false;
            }
            s_length = 0;
            s_overflow = false;
        } else if (c >= 32 && c < 127) {
            if (s_length + 1 < sizeof(s_line)) {
                s_line[s_length++] = static_cast<char>(c);
            } else {
                s_overflow = true;
            }
        }
    }
}

// Send a command and wait for a reply line containing `expect`.
// Returns false on timeout or ERROR/FAIL; s_reply holds the line.
bool Exchange(const char* command, const char* expect, int timeout_ms) {
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        snprintf(s_expect, sizeof(s_expect), "%s", expect);
        s_received = false;
        s_waiting = true;
        s_reply[0] = 0;
    }
    if (!SimpleUart::getInstance().sendString(command)) {
        std::lock_guard<std::mutex> lock(s_mutex);
        s_waiting = false;
        return false;
    }
    const int64_t deadline = esp_timer_get_time() + int64_t(timeout_ms) * 1000;
    while (esp_timer_get_time() < deadline) {
        {
            std::lock_guard<std::mutex> lock(s_mutex);
            if (s_received) {
                return strstr(s_reply, expect) != nullptr;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    std::lock_guard<std::mutex> lock(s_mutex);
    s_waiting = false;
    return false;
}

bool ApplyMode() {
    // AT+RX=2 has no reply the vendor waits for; give the chip time, then
    // check that no ERROR/FAIL line came back before setting the mode.
    if (!SimpleUart::getInstance().sendString("AT+RX=2\r\n")) return false;
    vTaskDelay(pdMS_TO_TICKS(700));
    return Exchange("AT+MODE=1\r\n", "SET MODE 1", kAckTimeoutMs);
}

// Read-only version query, as the vendor Bluetooth page does
// ("AT+GVER=1" -> "AT+GVER=V...").
void LogFirmwareVersion() {
    if (Exchange("AT+GVER=1\r\n", "AT+GVER=", kAckTimeoutMs)) {
        ESP_LOGI(TAG, "firmware %s", s_reply);
    } else {
        ESP_LOGW(TAG, "firmware version unavailable reply='%s'", s_reply);
    }
}

// AT mode 1 with the vendor's retries (a second apart), then the version.
bool SetUpMode(int64_t start_us) {
    for (int attempt = 0; attempt <= kModeRetries; ++attempt) {
        if (ApplyMode()) {
            s_ready = true;
            ESP_LOGI(TAG, "mode 1 ready (attempt %d, %lld ms)", attempt + 1,
                     static_cast<long long>((esp_timer_get_time() - start_us) / 1000));
            LogFirmwareVersion();
            return true;
        }
        ESP_LOGW(TAG, "mode 1 not acknowledged (attempt %d/%d) reply='%s'", attempt + 1,
                 kModeRetries + 1, s_reply);
        if (attempt < kModeRetries) vTaskDelay(pdMS_TO_TICKS(1000));
    }
    ESP_LOGE(TAG, "chip not ready");
    return false;
}

// The background query (Bh1098_StartQuery()).
int64_t s_rail_on_us = 0;
std::atomic<bool> s_query_done{false};
bool s_query_taken = false;
int s_query_vcom_mv = 0;
char s_query_panel[80];

void QueryTask(void*) {
    const int64_t start = esp_timer_get_time();
    const int64_t settle_us = s_rail_on_us + int64_t(kBootSettleMs) * 1000 - start;
    if (settle_us > 0) vTaskDelay(pdMS_TO_TICKS((settle_us + 999) / 1000));
    s_query_panel[0] = 0;
    s_query_vcom_mv = SetUpMode(start) ? Bh1098_ReadPanelVcomMv(s_query_panel, sizeof(s_query_panel)) : 0;
    ESP_LOGI(TAG, "query done in %lld ms", static_cast<long long>((esp_timer_get_time() - start) / 1000));
    s_query_done.store(true);
    vTaskDelete(nullptr);
}

} // namespace

bool Bh1098_Open(void) {
    epd_board_metalio_eink4_plus_pa_set(false);
    auto& uart = SimpleUart::getInstance();
    if (!uart.isInitialized()) {
        if (!uart.begin(BT_AUDIO_TX_PIN, BT_AUDIO_RX_PIN, 115200, UART_NUM_1)) {
            ESP_LOGE(TAG, "UART init failed");
            return false;
        }
        uart.registerObserver(OnUartData);
    }
    return true;
}

bool Bh1098_Init(void) {
    if (!Bh1098_Open()) return false;
    const int64_t start = esp_timer_get_time();
    const esp_err_t reset_err = epd_board_metalio_eink4_plus_bt_power_reset();
    if (reset_err != ESP_OK) {
        ESP_LOGE(TAG, "P14 power reset failed: %s", esp_err_to_name(reset_err));
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(POWER_RAIL_SETTLE_MS + kBootSettleMs));
    return SetUpMode(start);
}

bool Bh1098_StartQuery(int64_t rail_on_us) {
    s_rail_on_us = rail_on_us;
    s_query_done.store(false);
    s_query_taken = false;
    // Low priority: UART waits only; the page tasks go first.
    if (xTaskCreate(QueryTask, "bh1098", 4096, nullptr, 1, nullptr) != pdPASS) {
        ESP_LOGE(TAG, "query task not started");
        return false;
    }
    return true;
}

bool Bh1098_TakeQueryResult(bool* ready, int* vcom_mv, char* panel_id, int panel_id_size) {
    if (s_query_taken || !s_query_done.load()) return false;
    s_query_taken = true;
    if (ready != nullptr) *ready = s_ready;
    if (vcom_mv != nullptr) *vcom_mv = s_query_vcom_mv;
    if (panel_id != nullptr && panel_id_size > 0) snprintf(panel_id, panel_id_size, "%s", s_query_panel);
    return true;
}

#ifdef CIP_AUDIOTEST

void Bh1098_TestLogLines(bool on) {
    std::lock_guard<std::mutex> lock(s_mutex);
    s_log_lines = on;
}

bool Bh1098_TestSend(const char* command) {
    return SimpleUart::getInstance().isInitialized() && SimpleUart::getInstance().sendString(command);
}

bool Bh1098_TestExchange(const char* command, const char* expect, int timeout_ms, char* reply, int reply_size) {
    const bool ok = SimpleUart::getInstance().isInitialized() && Exchange(command, expect, timeout_ms);
    if (reply != nullptr && reply_size > 0) {
        std::lock_guard<std::mutex> lock(s_mutex);
        snprintf(reply, reply_size, "%s", s_reply);
    }
    return ok;
}

#endif // CIP_AUDIOTEST

int Bh1098_ReadPanelVcomMv(char* panel_id, int panel_id_size) {
    if (panel_id != nullptr && panel_id_size > 0) panel_id[0] = 0;
    if (!s_ready) return 0;

    char command[32];
    char prefix[32];
    snprintf(command, sizeof(command), "AT+RDATA=%d\r\n", kVcomSlot);
    snprintf(prefix, sizeof(prefix), "AT+RDATA=%d,", kVcomSlot);
    if (!Exchange(command, "AT+RDATA=", kReadTimeoutMs)) {
        ESP_LOGW(TAG, "VCOM read failed reply='%s'", s_reply);
        return 0;
    }
    const char* reply = strstr(s_reply, prefix);
    if (reply == nullptr) {
        ESP_LOGW(TAG, "VCOM record missing reply='%s'", s_reply);
        return 0;
    }
    // Record: "V1|<negative mV>|<panel id>"
    const char* payload = reply + strlen(prefix);
    if (strncmp(payload, "V1|", 3) != 0) {
        ESP_LOGW(TAG, "VCOM record invalid '%s'", payload);
        return 0;
    }
    const char* separator = strchr(payload + 3, '|');
    int mv = 0;
    if (separator == nullptr) {
        ESP_LOGW(TAG, "VCOM record invalid '%s'", payload);
        return 0;
    }
    const auto parsed = std::from_chars(payload + 3, separator, mv);
    if (parsed.ec != std::errc() || parsed.ptr != separator || mv > -EPD_VCOM_MIN_MV ||
        mv < -EPD_VCOM_MAX_MV || mv % 10 != 0) {
        ESP_LOGW(TAG, "VCOM value out of range '%s'", payload);
        return 0;
    }
    if (panel_id != nullptr && panel_id_size > 0) {
        snprintf(panel_id, panel_id_size, "%s", separator + 1);
    }
    ESP_LOGI(TAG, "VCOM record %d mV panel=%s", mv, separator + 1);
    return mv;
}
