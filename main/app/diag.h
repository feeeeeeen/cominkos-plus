/**
 * @file diag.h
 * @brief Diagnostic records on the card (docs/storage-ja.md): D1, the
 *        panel power-ups counted by the time the rails were off before
 *        (and one line per failed one); D2, the log lines around an error
 *        or a warning (diag_log.h).
 *
 * Counting is in memory. The card is written only from the main loop when
 * it is quiet (Poll() with `quiet`: no finger, no key, the rails off, not
 * the USB disk, the page work idle), and before a sleep or a power off
 * (Flush()). Never while powering up, during an update, or as the USB disk.
 *
 * Files in READER_DATA_DIR/diag/ (UTF-8, LF):
 *   poweron_counts.txt  the counts, one section per firmware build (replaced)
 *   poweron_fail.txt    a line per failed power-up (appended; .1 = older)
 *   log_errors.txt      the log around errors and warnings (appended; .1 = older)
 *
 * The setting 診断の記録 (device.txt diagLog): off = nothing counted, no
 * log hook, nothing written (what was counted and not yet written is dropped).
 *
 * Main task only, except NotePowerOn() (the task that powers the panel up:
 * the main task) and FailuresSinceBoot() (any).
 */

#pragma once

#include "diag_core.h"

#include <cstdint>

namespace diag {

/** @brief At the start of app_main: the log hook in (D2), before the setting is read. */
void EarlyStart();

/** @brief The setting (on at the start; device_settings DiagLog). */
void SetEnabled(bool on);
bool Enabled();

/** @brief The driver's word on a power-up just done (epd_board_metalio_eink4_plus_poweron_report()). */
struct PowerOnNote {
    bool boot = false;             // the first since the start
    bool wake = false;             // the first after a light sleep (the TPS65185 was asleep)
    int64_t off_ms = -1;           // rails off before it (-1: none since the start)
    int64_t on_before_ms = -1;     // how long they were on the time before
    int64_t since_update_ms = -1;  // since the last update ended
    Source source = Source::Update;
    int ms = 0;                    // epd_poweron()'s time
    int tries = 1;
    const char* failed_at = nullptr;
    bool regs = false;
    uint8_t p0 = 0, revid = 0, enable = 0, int1 = 0, int2 = 0, pg = 0;
};

/** @brief A power-up done (panel_power.cc). Counted; a failed one also noted for the card. */
void NotePowerOn(const PowerOnNote& note);

/** @brief The screen now (for a failed power-up's line): a string that lives on. */
void SetScreen(const char* name);

/** @brief The last battery reading (for a failed power-up's line). */
void SetBattery(int mv, int ma);

/**
 * @brief Main loop, every turn. `quiet`: the card may be written now (see
 *        above). At most one file is written per call.
 */
void Poll(bool quiet);

/** @brief Before a sleep or a power off: everything pending to the card now. */
void Flush(const char* why);

/** @brief Power-ups since the start, and how many of them were tried again. */
void SinceBoot(uint32_t* count, uint32_t* failed);

} // namespace diag
