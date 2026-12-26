/**
 * @file device_settings.h
 * @brief Device-wide settings taken over from ComInkOS (docs/settings-ja.md).
 *
 * Kept on the SD card as `key=value` lines (READER_DATA_DIR/device.txt), so
 * they can be edited over the USB disk until the settings screen exists.
 * Keys are ComInkOS's where the setting is the same. Unknown keys and
 * out-of-range values are ignored (the default stays). The image and refresh
 * settings with per-book overrides stay in reading_settings; the frontlight
 * state in light.bin.
 *
 * Main task only. No ESP-IDF calls (the host test builds it).
 */

#pragma once

#include <cstdint>
#include <string>

namespace device_settings {

enum class Setting : uint8_t {
    LightOnAtBoot,   // 0 off, 1 on: the saved light state at boot (off: dark at boot)
    PageStore,       // 0 off, 1 on: keep prepared pages on the card (viewer/page_store)
    PageStoreLimit,  // 1, 2, 4, 8 GB, no limit
    PowerShort,      // ButtonRole of the power key's click (its 3 s hold powers off)
    RoleBoot,        // ButtonRole of each key's short press
    RoleVolumeUp,
    RoleVolumeDown,
    RoleTouchHome,   // the touch keys under the screen
    RoleTouchPrev,
    RoleTouchNext,
    // Long presses and double taps (docs/settings-ja.md):
    // a ButtonRole each. A key whose long press is not None does its short
    // role at release (the volume keys otherwise at the press); a touch key
    // whose double tap is not None waits kDoubleTapUs for a second tap.
    LongBoot,        // default UsbDisk (the BOOT hold before)
    LongVolumeUp,
    LongVolumeDown,
    LongTouchHome,   // default Settings (the HOME hold before)
    LongTouchPrev,
    LongTouchNext,
    DoubleTouchHome, // default FullRefresh (the HOME double tap before)
    DoubleTouchPrev,
    DoubleTouchNext,
    // Page turns by touch while reading (2026-11-25: in place of
    // touchReaderControls / pageTurnGesture / previousPageGesture).
    TapTurn,         // TapTurn: none, left half = next page, right half = next page
    SwipeTurn,       // 0 none, 1 on: a swipe to the right = next page, to the left = previous
    Vibration,       // 0 none, 1 weak, 2 medium, 3 strong
    AutoPowerOff,    // minutes idle before powering off: never, 5, 10, 15, 30, 60 (also asleep)
    AutoSleep,       // minutes idle before sleeping: never, 1, 3, 5, 10, 15, 30
    SleepScreen,     // sleep / power-off screen: 0 dark, 1 light, 2 cover (power off: dark) (ComInkOS sleepScreen)
    // Reading status bar (ui/status_bar; ComInkOS's comic status bar items
    // without chapters):
    StatusBar,          // 0 hidden, 1 bottom, 2 top
    StatusPageCount,    // 0 off, 1 on: "12 / 290"
    StatusPercent,      // 0 off, 1 on: read share in percent
    StatusProgress,     // progress bar along the screen edge: 0 none, 1 thin, 2 medium, 3 thick
    StatusTitle,       // 0 off, 1 on: the book's name
    StatusBattery,      // 0 off, 1 on
    StatusClock,        // 0 off, 1 on: "21:05" (not shown while the clock is not set)
    // Baseline JPEG decoder (out of the quality panel; not on the
    // settings screen, a check in device.txt only): 0 software (JPEGDEC), 1
    // hardware. Other images, and pages the hardware cannot do, always use
    // the software decoders.
    JpegDecoder,
    // How the device sleeps (docs/power-ja.md,
    // stage 2; not on the settings screen, a check in device.txt only, as
    // JpegDecoder): 0 deep sleep (the device starts again at the wake, as
    // before), 1 light sleep (default: back in about a second).
    SleepMode,
    // Bookshelf thumbnails (docs/shelf-ja.md):
    // the page's 自動レベル and 全体の濃さ, common to every book.
    ThumbAutoTone,   // 0 none, 1 straight, 2..5 darkness 1..4 (default 2, shelf::kThumbAutoToneDefault)
    ThumbDarken,     // 0 none, 1..6
    // Panel VCOM (a regular setting; a wrong value degrades the picture): 0 = the
    // device's own (the BH1098's record, else -1200 mV), 1..6 = -1000 to
    // -2000 mV in 200 mV steps. The file holds mV (key panelVcomMv: 0 or
    // 1000..2000; other values are rounded into the range).
    PanelVcom,
    // The home screen, the books read lately (// docs/home-ja.md):
    RecentBooks,     // how many the history keeps: 0 = 10, 1 = 20 (default), 2 = 30 (two pages of 10 each step)
    StartScreen,     // the screen at a start without a book to reopen: 0 home (default; the bookshelf
                     // while the history is empty), 1 the bookshelf, 2 the EPUB bookshelf "書籍"
                     // (stage E4; the bookshelf while it has no EPUB)
    // Diagnostic records on the card (docs/storage-ja.md;
    // app/diag.h): 0 none, 1 on (default while in development).
    DiagLog,
    Count
};
constexpr int kCount = static_cast<int>(Setting::Count);

/** @brief What a key does (ComInkOS ButtonRole, for this device). */
// Screenshot comes after None, and the roles of the long
// presses and double taps after it: the file keeps the numbers.
// Every key setting (short, long, double) takes any of them.
enum class ButtonRole : uint8_t {
    Back, Previous, Next, Home, Redraw, LightUp, LightDown, None, Screenshot,
    Settings,    // open / close the settings screen
    UsbDisk,     // the USB disk on / off (also while it is on; held 2 s)
    FullRefresh, // the whole panel, every pixel driven (viewer::ShowFullRefresh())
    Sleep,
    Count
};

/** @brief Which half of the page a tap turns to the next page (the other half: the previous). */
enum class TapTurn : uint8_t { None, LeftNext, RightNext, Count };

uint8_t Get(Setting setting);
void Set(Setting setting, uint8_t value); // ignores out-of-range values
int ValueCount(Setting setting);

/** @brief Labels for the settings screen (Japanese). */
const char* Label(Setting setting);
const char* ValueLabel(Setting setting, uint8_t value);
/**
 * @brief The value shown on row `row` of the setting's choices: "なし" first
 *        (ButtonRole has it in the middle),
 *        the others in number order. Only the
 *        order shown changes: the file and Get() / Set() keep the numbers.
 */
uint8_t ChoiceValue(Setting setting, int row);
/** @brief The row on which `value` is shown (the inverse of ChoiceValue()). */
int ChoiceRow(Setting setting, uint8_t value);
/** @brief The key in the file. */
const char* Key(Setting setting);

/** @brief The bookshelf's folder below the card's root, e.g. "/comics". */
const std::string& ShelfFolder();
/** @brief Set it ("/" + name; must start with '/', no "..", no trailing '/'). False when refused. */
bool SetShelfFolder(const std::string& folder);
/** @brief The EPUB bookshelf's folder below the card's root (default "/books"; stage E4). */
const std::string& EpubShelfFolder();
bool SetEpubShelfFolder(const std::string& folder);

ButtonRole Role(Setting key_setting);
TapTurn Tap();
/** @brief The vibration strength for MetalioVibe_SetIntensity(): 0 none, 1..3. */
uint8_t VibrationIntensity();

/** @brief Page store limit in bytes (0 = no limit). */
int64_t PageStoreLimitBytes();
/** @brief Auto power-off time in minutes (0 = never). */
int AutoPowerOffMinutes();
/** @brief Auto sleep time in minutes (0 = never). */
int AutoSleepMinutes();
/** @brief How many books the history keeps (10, 20 or 30). */
int RecentBooksMax();
/** @brief Whether a start without a book to reopen shows the home screen (when the history has a book). */
bool StartAtHome();
/** @brief The setting "起動時の画面": 0 home, 1 本棚, 2 書籍 (screen_cycle::AtStart()). */
int StartScreenChoice();
/** @brief The chosen panel VCOM magnitude in mV, 1000..2000; 0 = the device's own. */
int PanelVcomOverrideMv();
/** @brief The PanelVcom choice nearest to a magnitude in mV (0 stays 0 = the device's own). */
uint8_t PanelVcomChoice(long mv);

/**
 * @brief Keep the settings screen reachable: when no key setting (short,
 *        long or double, the power key's click too) is Settings, HOME's long press becomes Settings
 *        again. Load() calls it; call it after a key setting changes.
 * @return True when it changed a setting
 */
bool EnsureSettingsReachable();

/** @brief Restore every default. */
void Reset();

/** @brief Read the file; missing file or lines keep the defaults. True when the file was read. */
bool Load(const char* path);
/** @brief Write the file (temporary file, then rename). */
bool Save(const char* path);

/** @brief The last Load() read an older file format and upgraded values (save it again). */
bool LoadedOlderFormat();

} // namespace device_settings
