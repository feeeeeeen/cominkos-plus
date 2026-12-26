/**
 * @file epd_logical.h
 * @brief Portrait logical coordinates (684x1216) on the native landscape panel.
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#define EPD_LOGICAL_W 684  // Portrait logical width
#define EPD_LOGICAL_H 1216 // Portrait logical height

/** Portrait logical -> native landscape framebuffer (draw with EPD_ROT_LANDSCAPE). */
static inline void epd_logical_to_physical(int xL, int yL, int* xP, int* yP) {
    *xP = yL;
    *yP = EPD_LOGICAL_W - 1 - xL;
}

#ifdef __cplusplus
}
#endif
