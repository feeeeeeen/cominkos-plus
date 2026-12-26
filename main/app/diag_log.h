/**
 * @file diag_log.h
 * @brief docs/storage-ja.md: the last log lines kept in memory
 *        (esp_log_set_vprintf(); the UART output stays as it was), and the
 *        lines around an error or a warning handed to the main task, which
 *        writes them to the card (diag.cc).
 *
 * The hook runs in whichever task (or ISR) logs, also during a panel
 * update: it formats the line on that task's stack (kLineBytes), takes a
 * spinlock only to copy it into the ring (one line, about a microsecond),
 * never writes the card and never waits.
 *
 * Detachable: diag.cc calls only Start() / Stop() / TakeRecord(); a build
 * with -DCIP_DIAG_LOG=0 leaves D2 out (D1 alone).
 */

#pragma once

#include <cstdint>
#include <string>

namespace diag_log {

/** @brief The hook in (the ring made once, in PSRAM). False when there is no memory. */
bool Start();

/** @brief The hook out; an open record dropped. The ring stays (a logging task may be in the hook). */
void Stop();

/** @brief Whether the hook is in. */
bool Running();

/**
 * @brief Main task: a finished record's lines (one per line, the line that
 *        started it marked with ">> "), ready to be written. `force`: an
 *        open record now (before a sleep or a power off).
 * @param header_time, uptime_ms, fw For the record's first line
 * @return False when there is none
 */
bool TakeRecord(bool force, const std::string& header_time, int64_t uptime_ms, const std::string& fw,
                std::string* out);

} // namespace diag_log
