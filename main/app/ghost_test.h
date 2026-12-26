/**
 * @file ghost_test.h
 * @brief Ghosting investigation screen (build with `idf.py --preview
 *        -DCIP_GHOST=1 reconfigure build`; nothing in normal builds).
 *
 * At boot the device shows a test screen instead of the bookshelf. One test:
 * a black and white checkerboard (whole-screen GC16, twice, standard
 * waveform), the rails off for the chosen interval, then bands of gray 0, 4,
 * 8, 12 and 15 across the cells (whole-screen GC16 with the chosen
 * waveform or sequence). A band that still shows the cells keeps some of
 * the previous image; one side darker whatever was there before is the
 * panel or the front light. The last screen stays with the rails off. Conditions: panel VCOM (-1000 to -2000 mV, not saved),
 * waveform (standard, trimmed, GC16 with longer erase / saturation runs,
 * drawn twice, black -> white -> target) and the interval (1, 5, 30 s).
 *
 * Every panel update of this build also logs the TPS65185 thermistor, the
 * VCOM the TPS65185 holds and the battery gauge's temperature
 * (GhostTest_LogTemperature(), called from viewer::ShowFrame() / ShowArea()).
 *
 * Controls: tap the left / right half of the VCOM, waveform or interval row
 * = previous / next value; tap below the rows or power click = run the test;
 * volume + / - or NEXT / PREV = next / previous waveform; HOME or BOOT = on
 * to the bookshelf (the normal firmware, VCOM back to the boot value).
 */

#pragma once

/**
 * @brief The test screen until it is left (CIP_GHOST builds; returns at
 *        once otherwise).
 * @return True when the power key was held to switch off
 */
bool GhostTest_Run();

/**
 * @brief Log the panel temperatures and the VCOM in use (CIP_GHOST builds;
 *        nothing otherwise). Call with the panel rails on: the TPS65185 does
 *        not answer while asleep.
 * @param what Which update, for the log
 */
void GhostTest_LogTemperature(const char* what);
