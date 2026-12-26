/**
 * @file bh1098.h
 * @brief BH1098 Bluetooth audio chip: bring-up and read-only access to the
 *        panel VCOM record stored in it.
 *
 * Replaces the vendor MetalioAudio / PanelVcom modules for the skeleton.
 * There is deliberately no write path: the VCOM record is per-panel
 * calibration data and is not part of the flash dump.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Open the UART, power-cycle the chip (shared P14 rail) and set AT mode 1.
 * @note Blocking (about 5 s with the v2.0.83 reset times). Only when the
 *       chip did not answer without a reset the start before (the vendor
 *       stopped resetting it at boot in v2.0.83); call before the first
 *       screen update, since the shared rail reset must not overlap a panel
 *       refresh.
 * @return true when the chip acknowledged mode 1
 */
bool Bh1098_Init(void);

/** @brief Open the UART (no reset; the vendor's boot since v2.0.83). PA kept off. */
bool Bh1098_Open(void);

/**
 * @brief Set AT mode 1, log the firmware version and read the VCOM record
 *        on a background task (no reset; retries as the vendor does).
 * @param rail_on_us esp_timer time the P14 rail came on (the chip gets
 *        700 ms from then before the first command)
 * @return false when the task could not start (nothing will come)
 */
bool Bh1098_StartQuery(int64_t rail_on_us);

/**
 * @brief The background query's result, once (true the first call after it ended).
 * @param ready Whether the chip acknowledged mode 1
 * @param vcom_mv The record's millivolts, or 0 (none, unreadable, no mode)
 */
bool Bh1098_TakeQueryResult(bool* ready, int* vcom_mv, char* panel_id, int panel_id_size);

/**
 * @brief Read the panel VCOM record (data slot 470, "V1|<mv>|<panel id>").
 * @param panel_id Optional buffer for the panel label id, may be NULL
 * @param panel_id_size Size of panel_id
 * @return Negative millivolts (e.g. -1450), or 0 when no valid record exists
 */
int Bh1098_ReadPanelVcomMv(char* panel_id, int panel_id_size);

#ifdef CIP_AUDIOTEST
// Audio test build only (main/app/audio_test.cc): raw AT access with every
// reply line logged. Bh1098_Open() first.

/** @brief Log every line the chip sends (with its time) while on. */
void Bh1098_TestLogLines(bool on);

/** @brief Send a command, no reply awaited. */
bool Bh1098_TestSend(const char* command);

/**
 * @brief Send a command and wait for a line containing `expect` (or ERROR / FAIL).
 * @param reply The line that ended the wait (empty on a timeout), may be NULL
 * @return true when the line contains `expect`
 */
bool Bh1098_TestExchange(const char* command, const char* expect, int timeout_ms, char* reply, int reply_size);
#endif

#ifdef __cplusplus
}
#endif
