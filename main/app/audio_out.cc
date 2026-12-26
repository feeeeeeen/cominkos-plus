/**
 * @file audio_out.cc
 * @brief Sound output through the BH1098 (see audio_out.h). The channel
 *        set-up follows the vendor's BTAudioCodecDuplex::Start() (v2.0.80,
 *        reference/.../main/boards/common/audio/bt_audio_codec.cc, MIT).
 */

#include "audio_out.h"

#ifdef CIP_AUDIOTEST

#include "config.h"
#include "epd_board_metalio_eink4_plus.h"

#include <algorithm>
#include <atomic>
#include <cstdio>

#include <driver/i2s_std.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#define TAG "AudioOut"

namespace audio_out {

namespace {

i2s_chan_handle_t s_tx = nullptr;
i2s_chan_handle_t s_rx = nullptr;
bool s_tx_enabled = false;
bool s_rx_enabled = false;
std::atomic<uint32_t> s_sent{0};
std::atomic<uint32_t> s_received{0};
Shape s_shape;

// The first-sound probe (ArmFirstSound()): the time is written before the
// flag, read after it (no 64-bit atomics in the interrupt).
std::atomic<bool> s_probe_armed{false};
std::atomic<bool> s_probe_done{false};
volatile int64_t s_probe_us = 0;

// The I2S interrupt: a DMA buffer sent (its data is still there: the auto
// clear comes after the callback). Counts, and the probe.
bool IRAM_ATTR OnSent(i2s_chan_handle_t, i2s_event_data_t* ev, void*) {
    s_sent.fetch_add(1, std::memory_order_relaxed);
    if (s_probe_armed.load(std::memory_order_relaxed) && ev != nullptr && ev->dma_buf != nullptr) {
        const int32_t* words = static_cast<const int32_t*>(ev->dma_buf);
        const size_t count = ev->size / sizeof(int32_t);
        for (size_t i = 0; i < count; ++i) {
            if (words[i] == 0) continue;
            // Frames from this sample to the buffer's end, which just went out.
            const int64_t after = static_cast<int64_t>((count - i) / 2);
            s_probe_us = esp_timer_get_time() - after * 1000000 / kSampleRateHz;
            s_probe_armed.store(false, std::memory_order_relaxed);
            s_probe_done.store(true, std::memory_order_release);
            break;
        }
    }
    return false;
}

bool IRAM_ATTR OnReceived(i2s_chan_handle_t, i2s_event_data_t*, void*) {
    s_received.fetch_add(1, std::memory_order_relaxed);
    return false;
}

void Release() {
    for (i2s_chan_handle_t* handle : {&s_rx, &s_tx}) {
        if (*handle == nullptr) continue;
        bool& enabled = handle == &s_rx ? s_rx_enabled : s_tx_enabled;
        if (enabled) {
            const esp_err_t err = i2s_channel_disable(*handle);
            if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
                ESP_LOGW(TAG, "I2S disable failed: %s", esp_err_to_name(err));
            }
            enabled = false;
        }
        const esp_err_t err = i2s_del_channel(*handle);
        if (err != ESP_OK) ESP_LOGE(TAG, "I2S delete failed: %s", esp_err_to_name(err));
        *handle = nullptr;
    }
}

} // namespace

const char* ShapeName(const Shape& shape) {
    static char name[32];
    std::snprintf(name, sizeof(name), "%dx%d %s", shape.buffers, shape.frames, shape.rx ? "duplex" : "tx only");
    return name;
}

Shape CurrentShape() {
    return s_shape;
}

int QueueMs() {
    return s_shape.buffers * s_shape.frames * 1000 / kSampleRateHz;
}

void ArmFirstSound() {
    s_probe_done.store(false, std::memory_order_relaxed);
    s_probe_armed.store(true, std::memory_order_release);
}

bool FirstSoundUs(int64_t* us) {
    if (!s_probe_done.load(std::memory_order_acquire)) return false;
    if (us != nullptr) *us = s_probe_us;
    return true;
}

esp_err_t Open(const char** stage, const Shape& shape) {
    const char* dummy = nullptr;
    if (stage == nullptr) stage = &dummy;
    *stage = "ok";
    if (s_tx != nullptr) return ESP_OK;
    s_shape = shape;
    s_shape.frames = std::min(std::max(s_shape.frames, 8), kDmaFrames);
    s_shape.buffers = std::max(s_shape.buffers, 2);

    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_SLAVE);
    chan_cfg.dma_desc_num = static_cast<uint32_t>(s_shape.buffers);
    chan_cfg.dma_frame_num = static_cast<uint32_t>(s_shape.frames);
    chan_cfg.auto_clear_after_cb = true; // zeros once the data runs out
    chan_cfg.auto_clear_before_cb = false;
    chan_cfg.allow_pd = false;
    chan_cfg.intr_priority = 0;
    esp_err_t err = i2s_new_channel(&chan_cfg, &s_tx, s_shape.rx ? &s_rx : nullptr);
    if (err != ESP_OK) {
        *stage = "new_channel";
        s_tx = s_rx = nullptr;
        return err;
    }

    // As the vendor: slave, 32-bit stereo, no clock divider of our own
    // (the BH1098 is the master).
    i2s_std_config_t std_cfg = {};
    std_cfg.clk_cfg.sample_rate_hz = static_cast<uint32_t>(kSampleRateHz);
    std_cfg.clk_cfg.clk_src = I2S_CLK_SRC_DEFAULT;
#if SOC_I2S_HW_VERSION_2
    std_cfg.clk_cfg.ext_clk_freq_hz = 0;
#endif
    std_cfg.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    std_cfg.slot_cfg.data_bit_width = I2S_DATA_BIT_WIDTH_32BIT;
    std_cfg.slot_cfg.slot_bit_width = I2S_SLOT_BIT_WIDTH_AUTO;
    std_cfg.slot_cfg.slot_mode = I2S_SLOT_MODE_STEREO;
    std_cfg.slot_cfg.slot_mask = I2S_STD_SLOT_BOTH;
    std_cfg.slot_cfg.ws_width = I2S_DATA_BIT_WIDTH_32BIT;
    std_cfg.slot_cfg.ws_pol = false;
    std_cfg.slot_cfg.bit_shift = true;
#if SOC_I2S_HW_VERSION_2
    std_cfg.slot_cfg.left_align = true;
    std_cfg.slot_cfg.big_endian = false;
    std_cfg.slot_cfg.bit_order_lsb = false;
#endif
    std_cfg.gpio_cfg.mclk = I2S_GPIO_UNUSED;
    std_cfg.gpio_cfg.bclk = AUDIO_I2S_BCLK;
    std_cfg.gpio_cfg.ws = AUDIO_I2S_WS;
    std_cfg.gpio_cfg.dout = AUDIO_I2S_DOUT;
    std_cfg.gpio_cfg.din = AUDIO_I2S_DIN;

    i2s_event_callbacks_t tx_cbs = {};
    tx_cbs.on_sent = OnSent;
    i2s_event_callbacks_t rx_cbs = {};
    rx_cbs.on_recv = OnReceived;

    *stage = "tx_init";
    err = i2s_channel_init_std_mode(s_tx, &std_cfg);
    if (err == ESP_OK && s_rx != nullptr) {
        *stage = "rx_init";
        err = i2s_channel_init_std_mode(s_rx, &std_cfg);
    }
    if (err == ESP_OK) {
        *stage = "tx_callback";
        err = i2s_channel_register_event_callback(s_tx, &tx_cbs, nullptr);
    }
    if (err == ESP_OK && s_rx != nullptr) {
        *stage = "rx_callback";
        err = i2s_channel_register_event_callback(s_rx, &rx_cbs, nullptr);
    }
    s_sent.store(0);
    s_received.store(0);
    if (err == ESP_OK) {
        *stage = "tx_enable";
        err = i2s_channel_enable(s_tx);
        s_tx_enabled = err == ESP_OK;
    }
    if (err == ESP_OK && s_rx != nullptr) {
        *stage = "rx_enable";
        err = i2s_channel_enable(s_rx);
        s_rx_enabled = err == ESP_OK;
    }
    if (err != ESP_OK) {
        Release();
        return err;
    }
    *stage = "ok";
    return ESP_OK;
}

void Close() {
    SetAmp(false);
    Release();
}

bool IsOpen() {
    return s_tx != nullptr;
}

esp_err_t SetAmp(bool on) {
    return epd_board_metalio_eink4_plus_pa_set(on);
}

uint32_t SentBuffers() {
    return s_sent.load();
}

uint32_t ReceivedBuffers() {
    return s_received.load();
}

void MeasureClock(int window_ms, int* tx_hz, int* rx_hz) {
    const uint32_t tx0 = s_sent.load();
    const uint32_t rx0 = s_received.load();
    const int64_t t0 = esp_timer_get_time();
    vTaskDelay(pdMS_TO_TICKS(window_ms));
    const int64_t us = std::max<int64_t>(1, esp_timer_get_time() - t0);
    const uint64_t tx = s_sent.load() - tx0;
    const uint64_t rx = s_received.load() - rx0;
    const uint64_t frames = static_cast<uint64_t>(s_shape.frames);
    if (tx_hz != nullptr) *tx_hz = static_cast<int>(tx * frames * 1000000ull / static_cast<uint64_t>(us));
    if (rx_hz != nullptr) *rx_hz = static_cast<int>(rx * frames * 1000000ull / static_cast<uint64_t>(us));
}

size_t Write(const int16_t* mono, size_t frames, int timeout_ms, esp_err_t* err) {
    if (err != nullptr) *err = ESP_OK;
    if (s_tx == nullptr) {
        if (err != nullptr) *err = ESP_ERR_INVALID_STATE;
        return 0;
    }
    // One DMA buffer's worth at a time: the timeout then means "no buffer
    // freed in that time", i.e. no clock.
    int32_t stereo[kDmaFrames * 2];
    size_t done = 0;
    while (done < frames) {
        const size_t n = std::min<size_t>(kDmaFrames, frames - done);
        for (size_t i = 0; i < n; ++i) {
            const int32_t v = static_cast<int32_t>(mono[done + i]) * 65536; // the slot's upper 16 bits
            stereo[i * 2] = v;
            stereo[i * 2 + 1] = v;
        }
        size_t written = 0;
        const esp_err_t e = i2s_channel_write(s_tx, stereo, n * 2 * sizeof(int32_t), &written,
                                              static_cast<uint32_t>(timeout_ms));
        done += written / (2 * sizeof(int32_t));
        if (e != ESP_OK) {
            if (err != nullptr) *err = e;
            break;
        }
    }
    return done;
}

} // namespace audio_out

#endif // CIP_AUDIOTEST
