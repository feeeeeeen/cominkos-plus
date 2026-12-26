/**
 * @file audio_out.h
 * @brief Sound output through the BH1098 Bluetooth audio chip: S31 I2S as
 *        the slave (the BH1098 gives BCLK and WS), the NS4150 amplifier
 *        switched on only while sound is written. Audio test build only for
 *        now (-DCIP_AUDIOTEST=1; docs/development-ja.md); written so it
 *        could become the normal build's sound output.
 *
 * The I2S settings are the vendor's BTAudioCodecDuplex (v2.0.80,
 * reference/.../main/boards/common/audio/bt_audio_codec.cc, MIT): I2S_NUM_0,
 * slave, duplex (TX and RX on the same BCLK / WS), standard (Philips) format,
 * 32-bit stereo slots, 4 DMA buffers of 240 frames, 16 kHz. A mono sample
 * goes to both slots, as a 16-bit value in the slot's upper half (the
 * vendor's volume 100; its default 80 is 0.64 of that).
 *
 * The BH1098 must be in AT mode 1 (local audio) for the sound to reach the
 * amplifier; that is not done here (bh1098.h).
 *
 * The clock is counted: each DMA buffer the I2S finishes (sent or received)
 * is counted in its interrupt, so the frame rate the chip gives can be told
 * from the counts (0: no clock).
 */

#pragma once

#ifdef CIP_AUDIOTEST

#include <cstddef>
#include <cstdint>

#include <esp_err.h>

namespace audio_out {

constexpr int kSampleRateHz = 16000;  // AUDIO_OUTPUT_SAMPLE_RATE
constexpr int kDmaFrames = 240;       // frames per DMA buffer (AUDIO_CODEC_DMA_FRAME_NUM)
constexpr int kDmaBuffers = 4;        // per direction

/**
 * @brief The DMA buffers (docs/development-ja.md): the vendor's
 *        4 x 240 frames in both directions, or fewer, or sending only.
 *        Each buffer is frames x 8 bytes of internal RAM, per direction.
 */
struct Shape {
    int buffers = kDmaBuffers;
    int frames = kDmaFrames; // at most kDmaFrames
    bool rx = true;          // also the receiving direction (the vendor's duplex)
};

/** @brief "4x240 duplex", "2x240 tx only", ... */
const char* ShapeName(const Shape& shape);

/**
 * @brief Open I2S and enable it. Idempotent (an open channel is kept as it is).
 * @param stage The step that failed ("new_channel", "tx_init", ...), or "ok"
 * @return ESP_OK, or the failing step's error (nothing left open)
 */
esp_err_t Open(const char** stage, const Shape& shape = Shape());

/** @brief The shape of the open channel (or the last one). */
Shape CurrentShape();

/** @brief Milliseconds of sound the DMA buffers hold (written sound plays out within this). */
int QueueMs();

/**
 * @brief Watch the sent DMA buffers for the first non-zero sample (the
 *        interrupt looks at each sent buffer until it finds one).
 */
void ArmFirstSound();

/**
 * @brief When the first non-zero sample since ArmFirstSound() left the DMA
 *        (esp_timer_get_time(), estimated from the end of its buffer).
 * @return False while none has gone out yet
 */
bool FirstSoundUs(int64_t* us);

/** @brief Amplifier off, I2S disabled and deleted. Safe when not open. */
void Close();

bool IsOpen();

/** @brief The NS4150 enable (expander P0.4). */
esp_err_t SetAmp(bool on);

/** @brief DMA buffers finished since Open(): sent (TX) and received (RX). */
uint32_t SentBuffers();
uint32_t ReceivedBuffers();

/**
 * @brief Count the DMA buffers finished in `window_ms` (I2S open).
 * @param tx_hz, rx_hz Frame rates they make (0: no clock)
 */
void MeasureClock(int window_ms, int* tx_hz, int* rx_hz);

/**
 * @brief Write mono samples (each to both slots).
 * @param timeout_ms For each DMA buffer's worth (a slave without a clock never frees one)
 * @param err ESP_OK, or the write's error (ESP_ERR_TIMEOUT: no progress)
 * @return Frames written
 */
size_t Write(const int16_t* mono, size_t frames, int timeout_ms, esp_err_t* err);

} // namespace audio_out

#endif // CIP_AUDIOTEST
