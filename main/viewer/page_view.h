/**
 * @file page_view.h
 * @brief Draw one page image on the 16-level panel.
 *
 * Pipeline (ComInkOS PageImage): decode to 8-bit gray -> fit to the
 * 684x1216 portrait screen (area average) -> tone curve -> 16 levels
 * (optional dithering) -> 4 bpp EPDiy framebuffer -> panel update.
 *
 * RenderImage() does everything up to the framebuffer and touches no
 * panel state, so the page cache can run it on a worker task; ShowFrame()
 * puts a finished frame on the panel.
 */

#pragma once

#include <cstddef>
#include <cstdint>

#include "PageImage.h"

namespace viewer {

struct ViewSettings {
    page_image::ToneSettings tone;    // contrast / white / dither / autoTone; levels forced to 16;
                                      // blackValue / whiteValue are measured per page
    page_image::Resample resample = page_image::Resample::Area;
    bool upscale = true;              // enlarge pages smaller than the screen
    bool trim = false;                // cut white margins before fitting
    page_image::Sharpen sharpen = page_image::Sharpen::None; // after fitting
    bool gray8 = false;               // 8 even steps for the vendor 8-gray GL waveform
    bool ppa = false;                 // shrink with the PPA first (hw_image.h), then `resample`
    bool hw_jpeg = false;             // baseline JPEG with the hardware decoder
    page_image::VerticalAlign position = page_image::VerticalAlign::Center; // page shorter than the screen
    // 見開きの分割 (docs/page-pipeline-ja.md): a wide image
    // (width > height) becomes two screens, cut in the middle. 0 = none,
    // 1 = the right half first (right-to-left books), 2 = the left half first.
    // 横表示 (docs/page-pipeline-ja.md): 3 = a wide image
    // fills the screen turned sideways (SplitsSpreads(), ShowsLandscape()),
    // 4 = every image does.
    uint8_t split = 0;

    bool operator==(const ViewSettings& o) const {
        return tone.contrast == o.tone.contrast && tone.white == o.tone.white &&
               tone.autoTone == o.tone.autoTone && tone.darken == o.tone.darken &&
               tone.dither == o.tone.dither && resample == o.resample && upscale == o.upscale &&
               trim == o.trim && sharpen == o.sharpen && gray8 == o.gray8 && ppa == o.ppa &&
               hw_jpeg == o.hw_jpeg && position == o.position && split == o.split;
    }
    bool operator!=(const ViewSettings& o) const { return !(*this == o); }
};

/** @brief Timing of one page, for the log. */
struct ViewStats {
    page_image::DecodeInfo decode;
    int decoded_w = 0;
    int decoded_h = 0;
    int shown_w = 0;
    int shown_h = 0;
    int decode_ms = 0;
    int trim_ms = 0;
    int resize_ms = 0;
    int sharpen_ms = 0;
    int levels_ms = 0;        // measuring the page's black and white (autoTone)
    int black = 0;            // what was measured (0 / 255 without autoTone)
    int white = 255;
    int quantize_ms = 0;
    bool hw_decoded = false;  // the hardware JPEG decoder made this page
    int hw_decode_ms = 0;     // of decode_ms: the hardware decoder
    int hw_y_ms = 0;          // of decode_ms: Y out of its packed output
    const char* hw_sampling = ""; // gray / 444 / 422 / 420
    // Why a baseline JPEG chosen for the hardware decoder went to the
    // software ones (docs/page-pipeline-ja.md): "" (it did not),
    // "room" (too little PSRAM for it, F1), "retry" (made again in software
    // after running out of memory past the hardware decode, F2).
    const char* hw_fallback = "";
    bool ppa_used = false;    // the PPA shrank it
    int ppa_ms = 0;           // of resize_ms
    int blit_ms = 0;
    int update_ms = 0;
    bool landscape = false;   // made sideways (横表示)
};

/** @brief How the page's JPEG was decoded, for the log: 444 / 420 / ... / sw / sw (no room) / sw (retry). */
inline const char* JpegPathName(const ViewStats& s) {
    if (s.hw_decoded) return s.hw_sampling;
    if (s.hw_fallback[0] == 'r' && s.hw_fallback[1] == 'o') return "sw (no room)";
    if (s.hw_fallback[0] == 'r') return "sw (retry)";
    return "sw";
}

/** @brief Bytes of one full native frame (epd_width() / 2 * epd_height()). */
size_t FrameBytes();

/**
 * @brief Decode an image and draw it, centered on white, into `frame`
 *        (FrameBytes() bytes, native 4 bpp layout).
 * @param cancel Optional; setting it stops the work (returns false)
 * @param second With settings.split: a wide image's second half goes here
 *               (the first into `frame`), from the one decode; nullptr = the
 *               whole image as without split
 * @param split Optional; true when the image was split (`second` holds a screen)
 * @param memo Optional (page_render.h): keep this page's decoded and shaped
 *             pictures, for RenderFromMemo() after a quality change
 * @return False when decoding fails, memory runs out or it was cancelled
 */
struct RenderMemo;
bool RenderImage(const uint8_t* data, size_t size, const ViewSettings& settings, uint8_t* frame,
                 ViewStats* stats = nullptr, const volatile bool* cancel = nullptr, uint8_t* second = nullptr,
                 bool* split = nullptr, RenderMemo* memo = nullptr);

/** @brief Whether an image of this size is split (settings.split on, width > height). */
inline bool IsSpread(int width, int height) {
    return width > height;
}

/** @brief ViewSettings::split values of 横表示 (docs/page-pipeline-ja.md). */
constexpr uint8_t kSplitLandscape = 3;    // wide images sideways
constexpr uint8_t kSplitLandscapeAll = 4; // every image sideways

/** @brief Whether `split` cuts wide images in two (1 or 2; not 0 nor 横表示). */
inline bool SplitsSpreads(uint8_t split) {
    return split == 1 || split == 2;
}

/** @brief Whether `split` is one of the 横表示 values. */
inline bool LandscapeMode(uint8_t split) {
    return split == kSplitLandscape || split == kSplitLandscapeAll;
}

/** @brief Whether an image of this (decoded) size is shown sideways under `split`. */
inline bool ShowsLandscape(uint8_t split, int width, int height) {
    return split == kSplitLandscapeAll || (split == kSplitLandscape && IsSpread(width, height));
}

/** @brief How a frame is put on the panel. */
enum class Refresh : uint8_t {
    Gc16, // Flashing full update: clears ghosting
    Gl16, // Non-flashing update of the changed pixels
    Du,   // Fast black-and-white update (sliders while dragged); full waveform set
};

/** @brief Vendor waveform sets (reading_settings Field::Waveform). */
enum class WaveformSet : uint8_t {
    Full,    // MY_WAVEFORM: GC16 / GL16 48 phases
    Trimmed, // my_waveform_fast(): GC16 36, GL16 37 phases
    Gray8,   // GL16 with my_waveform_gray8() (30 phases, 8 grays); GC16 trimmed
    Strong,  // my_waveform_strong(): MY_WAVEFORM's GC16 / GL16 with 4 more saturation
             // phases (52); standard when it could not be made
};

/**
 * @brief Panel updates (ShowFrame() / ShowArea()) whose first try failed
 *        since boot. Each is drawn again; if that fails too, the whole
 *        screen is redrawn with a GC16, at once or with the next update.
 */
extern int g_update_failures;

/**
 * @brief Name what prepares a page in the background from here on (a string
 *        literal; "idle" when nothing). Logged when a panel update fails:
 *        heavy PSRAM traffic starves the update's line feeders.
 */
void SetBackgroundStage(const char* stage);

/** @brief Nothing prepares a page in the background now (the stage is "idle"). */
bool BackgroundIdle();

/**
 * @brief Put a frame on the panel. GC16 drives every pixel (a clean); GL16
 *        and DU only the pixels that change.
 * @param frame FrameBytes() bytes to copy into the EPDiy framebuffer, or
 *              nullptr when the framebuffer already holds the page
 * @param update_ms Optional; receives the panel update time
 */
bool ShowFrame(const uint8_t* frame, int* update_ms = nullptr, Refresh refresh = Refresh::Gc16,
               WaveformSet waveforms = WaveformSet::Full);

/**
 * @brief Redraw what the framebuffer holds over the whole panel, every pixel
 *        driven: ShowFrame() with GC16 and the full standard waveform (HOME
 *        double tap).
 * @param update_ms Optional; receives the panel update time
 */
bool ShowFullRefresh(int* update_ms = nullptr);

/**
 * @brief Update only a portrait rectangle of the panel from the framebuffer
 *        (e.g. a panel drawn over the page).
 */
bool ShowArea(int x, int y, int w, int h, Refresh refresh, WaveformSet waveforms = WaveformSet::Full,
              int* update_ms = nullptr);

/** @brief Milliseconds the last ShowFrame() / ShowArea() spent powering the panel up (0: already on). */
int LastPowerOnMs();

/** @brief Short names for the log. */
const char* RefreshName(Refresh refresh);
const char* WaveformSetName(WaveformSet waveforms);

/** @brief RenderImage() into the EPDiy framebuffer, then ShowFrame(). */
bool ShowImage(const uint8_t* data, size_t size, const ViewSettings& settings, ViewStats* stats = nullptr);

} // namespace viewer

#ifdef CIP_GHOST
#include "epd_internals.h"

namespace viewer {

/**
 * @brief Ghosting investigation build (main/app/ghost_test.h): what the
 *        framebuffer holds, every pixel driven with GC16 from `waveform`,
 *        with the failure handling of ShowFrame().
 * @param update_ms Optional; receives the panel update time
 */
bool ShowFrameWaveform(const EpdWaveform* waveform, int* update_ms = nullptr);

} // namespace viewer
#endif
