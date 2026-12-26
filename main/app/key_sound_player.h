/**
 * @file key_sound_player.h
 * @brief The task that plays operation sounds (docs/development-ja.md):
 *        the main loop hands over a sound number (Play(), returns at once),
 *        the task writes the samples to I2S (audio_out.h). A new sound cuts
 *        the one playing with a short fade. The amplifier goes on just
 *        before a sound and off after AmpHoldMs of quiet.
 *
 * Audio test build only for now (CIP_AUDIOTEST); written so it can move to
 * the normal build. audio_out::Open() first; Stop() before closing I2S or
 * writing to it from elsewhere.
 *
 * Written samples first go to the DMA buffers, so a cut takes effect after
 * what is already queued (audio_out::QueueMs(): 60 ms for 4 x 240 frames,
 * 30 ms for 2 x 240).
 */

#pragma once

#ifdef CIP_AUDIOTEST

#include <cstdint>

#include "key_sound.h"

namespace key_sound_player {

struct Config {
    int priority = 3;      // as the page cache (docs/development-ja.md 5.2)
    int amp_lead_ms = 0;   // wait after the amplifier goes on, before the first samples
    int amp_hold_ms = 300; // quiet after the queued sound played out, then the amplifier off (< 0: never off)
    bool log_each = true;  // one log line per sound (off while measuring panel updates)
};

/** @brief Start the task (amplifier off). False when it could not be created. */
bool Start(const Config& config);

/** @brief Amplifier off, the task ended (waits for it, up to 1 s). Safe when not started. */
void Stop();

bool Running();

/** @brief The sounds to play from now on (the bank must stay valid). */
void SetBank(const key_sound::Bank* bank);

void SetAmpLeadMs(int ms);
/** @brief The quiet before the amplifier goes off; < 0: it stays on once on. */
void SetAmpHoldMs(int ms);
void SetLogEach(bool on);

/** @brief Play sound `id` (key_sound::SoundId()); any task, returns at once. */
void Play(int id);

/** @brief Times of the sounds played since the last ResetStats() (K2). */
struct Stats {
    int requests = 0;
    int played = 0;   // reached the DMA
    int cut = 0;      // stopped early by a newer request
    int heard = 0;    // the first non-zero sample seen leaving the DMA
    int64_t write_sum_us = 0; // request -> first samples written
    int64_t write_max_us = 0;
    int64_t heard_sum_us = 0; // request -> first non-zero sample out of the DMA
    int64_t heard_max_us = 0;
    int64_t amp_on_sum_us = 0; // the expander write (I2C)
    int64_t amp_on_max_us = 0;
    int amp_switches = 0;      // times the amplifier went on
    int write_errors = 0;
};

Stats GetStats();
void ResetStats();

} // namespace key_sound_player

#endif // CIP_AUDIOTEST
