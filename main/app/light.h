/**
 * @file light.h
 * @brief Frontlight state (on / off, brightness, warmth) over the vendor
 *        Frontlight driver, kept on the SD card.
 *
 * The vendor firmware keeps these in NVS ("frontlight": brightness, warmth,
 * cct); this project keeps its settings on the SD card instead:
 * READER_DATA_DIR/light.bin = "CIPL", version, on, brightness, warmth.
 * Changes are saved a while after the last one (Tick()), so a slider drag
 * writes the file once.
 */

#pragma once

namespace light {

constexpr int kMinBrightness = 1; // 0 is "off" (the lamp button), as in ComInkOS

/**
 * @brief Read the saved state (defaults: off, 40 %, warmth 50 %) and apply it.
 * @param restore_on False: start dark whatever was saved (device setting
 *        "起動時にライトを戻す"); brightness and warmth are kept
 */
void Load(bool restore_on = true);

bool IsOn();
/** @brief Brightness 1..100 (kept while off). */
int Brightness();
/** @brief Warmth 0 (cool) .. 100 (warm), the vendor's SetWarmth() scale. */
int Warmth();

void SetOn(bool on);
/** @brief Set the brightness (clamped); turns the light on. */
void SetBrightness(int percent);
/** @brief Set the warmth (clamped); does not turn the light on. */
void SetWarmth(int percent);

/**
 * @brief Save the state when it changed and has been left alone for a while.
 * @param can_write False while the card is the PC's (USB disk)
 */
void Tick(bool can_write);

/** @brief Save now if it changed (e.g. the panel closed). */
void SaveNow();

} // namespace light
