/**
 * @file panel_power.h
 * @brief Panel power (TPS65185 rails) shared by every screen update.
 *
 * As in the vendor firmware, the rails are on only while a waveform runs:
 * PanelPower_Used() switches them off when an update ends. Rails left on
 * over a still image keep VCOM on the panel and the ink slowly drifts (the
 * previous image seeped back into white areas when they were kept on for
 * 2 s after each update).
 *
 * Powering up takes over 100 ms (the vendor sequence wakes the TPS65185
 * from sleep, waits 50 + 50 ms and then for power good), so a touch warms
 * them up while the finger is down (PanelPower_Warm()); if no update starts
 * within PANEL_POWER_WARM_MS they go off again.
 *
 * Main task only (the page cache worker never touches the panel).
 */

#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief How long a touch's warm-up waits for an update, ms. */
#define PANEL_POWER_WARM_MS 300

/**
 * @brief Shortest time the rails stay off before the next power-up, ms (the
 *        TPS65185 power-down sequence; the driver's own retry waits 100 ms).
 */
#define PANEL_POWER_MIN_OFF_MS 100

/**
 * @brief Switch the rails on now (no-op when already on).
 * @return Milliseconds spent powering up (0 when already on)
 */
int PanelPower_On(void);

/** @brief Where a power-up comes from, for the diagnostic records (diag.h). */
typedef enum {
    PANEL_POWER_FOR_UPDATE = 0, // an update (PanelPower_On())
    PANEL_POWER_FOR_TOUCH = 1,  // a touch's warm-up (PanelPower_Warm())
    PANEL_POWER_FOR_RETRY = 2,  // again after a failed update (page_view.cc)
} PanelPowerSource;

/** @brief PanelPower_On() with where it comes from. */
int PanelPower_OnFrom(PanelPowerSource source);

/**
 * @brief The TPS65185 was put to sleep (a light sleep): the next power-up
 *        is counted as one after a sleep (diag.h).
 */
void PanelPower_NoteTpsSleep(void);

/**
 * @brief Switch the rails on ahead of a likely update (touch down); off again
 *        after PANEL_POWER_WARM_MS without one.
 * @return Milliseconds spent powering up (0 when already on)
 */
int PanelPower_Warm(void);

/** @brief An update just finished: switch the rails off. */
void PanelPower_Used(void);

/** @brief Switch off a warm-up that no update followed. Call from the main loop. */
void PanelPower_Tick(void);

/** @brief Switch the rails off now (before power off, USB disk, sleep). */
void PanelPower_Off(void);

/** @brief Whether the rails are on. */
bool PanelPower_IsOn(void);

#ifdef __cplusplus
}
#endif
