/**
 * @file test_screen.h
 * @brief Bring-up test screen: 16 gray levels, frame, touch marks.
 *
 * Coordinates are portrait logical (684x1216). All functions must be called
 * from the single task that owns the panel.
 */

#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Draw the full test pattern with a flashing GC16 update. */
bool TestScreen_DrawFull(void);

/** @brief Draw a small black mark at a logical point with a DU partial update. */
bool TestScreen_DrawTouchMark(int x, int y);

#ifdef __cplusplus
}
#endif
