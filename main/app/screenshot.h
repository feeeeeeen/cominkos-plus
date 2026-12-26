/**
 * @file screenshot.h
 * @brief Save what the panel was last asked to show (the EPDiy framebuffer)
 *        to the SD card, for comparing the device's pages with the PC's.
 *
 * READER_DATA_DIR/screenshots/shot_NNNN.pgm: binary PGM (P5), portrait
 * 684 x 1216, one byte per pixel, level * 17 (0 = black, 255 = white), so
 * the 16 levels read back exactly. It is the picture sent to the panel, not
 * a photo of it: ghosting and the waveforms are not in it.
 */

#pragma once

namespace screenshot {

/**
 * @brief Write the framebuffer as the next free shot_NNNN.pgm. Call from the
 *        main task while no panel update runs.
 * @param note Optional text written next to it as shot_NNNN.txt (how the
 *             page was made); nullptr or empty: no text file
 * @return False when the card cannot be written
 */
bool Save(const char* note = nullptr);

} // namespace screenshot
