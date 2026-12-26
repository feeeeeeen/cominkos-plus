/**
 * @file power_off.h
 * @brief Power-off request shared by the app and board drivers.
 */

#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Ask the main loop to power the device off.
 * @note Safe to call from any task (e.g. the charger battery protection).
 */
void PowerOff_Request(void);

/** @brief Whether a power-off has been requested. */
bool PowerOff_Requested(void);

/**
 * @brief Power the device off: frontlight off, SD unmounted, then the
 *        power-key pulse train to the power switch chip. Does not return.
 * @note Call from the task that owns the panel, outside any refresh.
 */
void PowerOff_Execute(void);

#ifdef __cplusplus
}
#endif
