/**
 * @file reading_settings.h
 * @brief Image quality and refresh settings: the common values plus a
 *        book's own settings.
 *
 * Follows ComInkOS src/util/ReadingSettings (global value, per-book override
 * mask, a small versioned block stored with the book's progress), with the
 * fields of this panel: image processing from ComInkOS PageImage and
 * EPDiy refresh choices instead of the UC8179 / SSD1677 drive settings.
 *
 * A book with its own settings holds every field (user's
 * decision): the first change in a book copies the common values into it,
 * so a book that looks right keeps its look when the common values change
 * later. Blocks saved before this (only the changed fields) are completed
 * from the common values when read.
 *
 * The global values live on the SD card in
 * /.cominkos-plus/settings.bin (not NVS: no flash writes while the panel
 * refreshes). Single-task use (the main loop).
 */

#pragma once

#include <cstddef>
#include <cstdint>

namespace reading_settings {

// The numbers are the stored order: fields are only appended. Fields no
// longer offered (docs/settings-ja.md 3.3) keep
// their place and hold one fixed value ("retired"); files and blocks of the
// earlier format are converted when read.
enum class Field : uint8_t {
    ImageContrast, // retired (always 0 = none); was 1..6 black point lift
    ImageWhite,    // retired (always 0 = none); was 1 = light, 2 = strong
    ImageDither,   // 0 = none, 1 = Floyd-Steinberg, 2 = Atkinson
    ImageResize,   // 0 = area average on both cores, 1 = PPA (hardware, bilinear)
                   // then area average, 2 = Lanczos-3
    ImageTrim,     // 0 = off, 1 = cut white margins
    ImageSharpen,  // 0 = none, 1 = light, 2 = strong
    PageRefresh,   // retired (always 1 = GL16); GC16 on every page is CleanEvery = 0
    CleanEvery,    // GC16 clean-up: 0 = every page, 1 = 5, 2 = 10, 3 = 20, 4 = never
    Waveform,      // Vendor waveforms: 0 = full (48 phases), 1 = trimmed (36/37),
                   // 2 = 8-gray GL (30; GC16 uses the trimmed one; pages are
                   // prepared in 8 steps for it, so this is an image field too),
                   // 3 = strong (the full tables with 4 more saturation phases;
                   // pages in 16 steps as for 0)
    JpegDecode,    // retired (always 0): the decoder is device_settings JpegDecoder
    ImagePosition, // Page shorter than the screen: 0 = center, 1 = top, 2 = bottom (ComInkOS)
    ImageTone,     // 0 = none (the page's levels as they are); 1..5 = the page's own black and
                   // white, 1 = straight line, 2..5 = midtones darker
    ImageDarken,   // 0 = none, 1..6 = the whole page darker (a gamma after the curve)
    ImageSplit,    // 見開きの分割: 0 = none, 1 = a wide image's right half first,
                   // 2 = its left half first (docs/page-pipeline-ja.md); 横表示
                   //: 3 = a wide image sideways, 4 = every image sideways
                   // (docs/page-pipeline-ja.md)
    Count
};
constexpr int kFieldCount = static_cast<int>(Field::Count);

/** @brief The fields offered, in the order of the processing (panel and settings screen). */
inline constexpr Field kImageFields[] = {Field::ImageTrim,   Field::ImageResize, Field::ImageSharpen,
                                         Field::ImageTone,   Field::ImageDarken, Field::ImageDither,
                                         Field::ImagePosition};
inline constexpr Field kScreenFields[] = {Field::CleanEvery, Field::Waveform};
/** @brief Fields of how the book is paged, after those (the quality panel's last tile). */
inline constexpr Field kPageFields[] = {Field::ImageSplit};

/** @brief A field kept in the formats only, with one fixed value. */
bool IsRetired(Field field);

/** @brief Number of values `field` can take. */
int ValueCount(Field field);

/** @brief Whether `field` changes the prepared page images (cache rebuild). */
bool IsImageField(Field field);

/** @brief Japanese UI label of a field / of one of its values. */
const char* FieldLabel(Field field);
const char* ValueLabel(Field field, uint8_t value);

/** @brief Effective value: the open book's own value, else the global value. */
uint8_t Get(Field field);
uint8_t GlobalValue(Field field);
bool IsOverridden(Field field);
/** @brief The open book's own value differs from the common one. */
bool DiffersFromGlobal(Field field);

/** @brief Change a global value (call SaveGlobal() to keep it). Ignores bad values. */
void SetGlobal(Field field, uint8_t value);
/** @brief Restore every global value to its default. */
void ResetGlobal();

/** @brief The open book's own settings (all fields, or none). */
bool HasOverrides();
/** @brief Set one of the book's values; the first one copies the common
 *         values into the book (it then holds every field). */
void SetOverride(Field field, uint8_t value);
void ClearOverrides();
/** @brief Make the effective values (the book's own) the common values
 *         (call SaveGlobal() to keep them). The book keeps its own. */
void ApplyToGlobal();

/** @brief Override block stored with a book's progress (stage 5). */
constexpr size_t kBlockSize = 3 + kFieldCount; // magic, mask (2), values
size_t WriteBlock(uint8_t* out);
/** @brief Load the book's settings from a block; unknown or short blocks
 *         clear them; fields the block lacks take the common values. */
void ReadBlock(const uint8_t* in, size_t len);

/** @brief Global settings file on the SD card. */
bool LoadGlobal(const char* path);
bool SaveGlobal(const char* path);
/** @brief The last LoadGlobal() read the earlier format and converted it (save it again). */
bool LoadedOlderFormat();

} // namespace reading_settings
