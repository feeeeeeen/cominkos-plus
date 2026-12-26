/**
 * @file system_info.h
 * @brief System actions of the settings screen (docs/settings-ja.md):
 *        "読書キャッシュの削除" and "このデバイスについて".
 */

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace system_info {

/**
 * @brief Delete the reading cache: the stored pages (viewer/page_store) and
 *        the bookshelf thumbnails, and the sleep screen's cover. Reading positions and per-book settings
 *        stay. Call with no book open and the thumbnail worker paused.
 * @return Files deleted
 */
int ClearReadingCache();

/** @brief One line of "このデバイスについて": label and value. */
struct Item {
    std::string label;
    std::string value;
};

/** @brief Firmware, partition, battery, card, memory, panel VCOM. */
std::vector<Item> About();

/**
 * @brief Remember the device's own panel VCOM (set at boot) for About():
 *        the BH1098's record, else the board default.
 */
void SetPanelVcom(int mv, bool from_bh1098);

/** @brief The VCOM chosen in the settings, mV (negative); 0 = the device's own. */
void SetPanelVcomOverride(int mv);

/** @brief While the BH1098 record is read in the background (shown as 読み込み中). */
void SetPanelVcomPending(bool pending);

/** @brief The panel VCOM in use, mV (negative): the setting's, else the device's own. */
int PanelVcomMv();

/** @brief The device's own panel VCOM, mV (negative). */
int DevicePanelVcomMv();

} // namespace system_info
