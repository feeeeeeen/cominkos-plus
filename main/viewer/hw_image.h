/**
 * @file hw_image.h
 * @brief ESP32-S31 image hardware for the page pipeline (quality panel
 *        choices, to compare with the software path on the device).
 *
 * - PPA (Pixel-Processing Accelerator), scale-rotate-mirror engine: shrinks
 *   a GRAY8 page by a factor in 1/16 steps with bilinear interpolation (ESP-
 *   IDF ppa.rst). PpaShrink() takes the page to the smallest such step that
 *   still covers the screen size; page_image::fitToBox() then does the last
 *   few percent with the area average.
 * - JPEG decoder (esp_driver_jpeg), baseline JPEG only: a gray JPEG comes
 *   out as GRAY8; a colour one (4:2:0 / 4:2:2 / 4:4:4) as packed YUV, whose
 *   Y is taken (gray output from colour JPEGs is not supported). JPEG's Y is
 *   full range, as the software decoders give.
 *
 * Both run on the page cache worker only; a mutex keeps them one at a time.
 */

#pragma once

#include <cstddef>
#include <cstdint>

#include "PageImage.h"
#include "jpeg_room.h"

namespace viewer {
namespace hw {

/**
 * @brief Shrink `image` with the PPA toward the box (see above).
 * @return False when the PPA failed (the image is unchanged; carry on in software)
 */
bool PpaShrink(page_image::GrayImage& image, int box_w, int box_h);

/**
 * @brief PpaShrink() of one area of `image` (what page_image::findMargins()
 *        keeps): the PPA reads only that block, so the trimmed page is not
 *        copied out first (page_image::crop(): about 2 MB PSRAM to PSRAM).
 * @param shrunk Receives whether the PPA made the smaller image. False
 *               with a true return: no shrink was needed and `image` is
 *               whole as before; crop it.
 * @return False when the PPA failed (the image is unchanged)
 */
bool PpaShrinkArea(page_image::GrayImage& image, const page_image::TrimInfo& area, int box_w, int box_h,
                   bool* shrunk);

/**
 * @brief Decode a baseline JPEG to gray with the hardware decoder at full size.
 * @param plan When given, the decode is skipped (false, *no_room true) if it
 *             and the steps after it would not fit in PSRAM (jpeg_room.h);
 *             nullptr decodes whenever it can (the bench)
 * @param no_room Optional; true when skipped for that
 * @return False when it is not a baseline JPEG, PSRAM is short or the
 *         hardware failed (`out` is empty; decode in software instead)
 */
bool DecodeJpeg(const uint8_t* data, size_t size, page_image::GrayImage& out, page_image::DecodeInfo* info,
                const JpegRoomPlan* plan = nullptr, bool* no_room = nullptr);

/**
 * @brief The hardware decoder's packed output of a 4:4:4 JPEG, kept as it
 *        is: three bytes a pixel, the Y the third, rows of `pic_w` pixels
 *        (the picture padded to whole MCUs).
 *
 * The PPA shrinks it to gray straight from here (PpaShrinkPacked()), so the
 * Y is not copied out into an image first: about 95 ms of a 1280x1800 page
 * (docs/page-pipeline-ja.md).
 */
struct PackedJpeg {
    uint8_t* data = nullptr;
    int w = 0;
    int h = 0;
    int pic_w = 0;
    int pic_h = 0;

    PackedJpeg() = default;
    PackedJpeg(const PackedJpeg&) = delete;
    PackedJpeg& operator=(const PackedJpeg&) = delete;
    ~PackedJpeg() { Release(); }
    void Release();
    /** @brief The Y of each pixel, for page_image::findMargins(). */
    page_image::GrayView View() const;
};

/**
 * @brief DecodeJpeg() of a baseline 4:4:4 JPEG, leaving the packed output.
 * @param plan, no_room As DecodeJpeg() (counted for the packed way)
 * @return False for anything else, when PSRAM is short (*no_room) or the
 *         hardware failed (`out` is empty; use DecodeJpeg() or the software
 *         decoders; after *no_room the software decoders)
 */
bool DecodeJpegPacked(const uint8_t* data, size_t size, PackedJpeg& out, page_image::DecodeInfo* info,
                      const JpegRoomPlan* plan = nullptr, bool* no_room = nullptr);

/**
 * @brief PpaShrinkArea() from the packed output: gray out, into `image`.
 *
 * The PPA takes the three bytes as a colour pixel, and its gray weights
 * are set to pick the Y byte: (255 * Y + chroma) >> 8, then 1 is added to
 * what is over 128. Against the Y itself that is at most 1 off, and white
 * stays white (measured on the device).
 *
 * @param shrunk Receives whether `image` was made. False with a true
 *               return: no shrink was needed; take the Y with PackedToGray().
 * @return False when the PPA failed (`image` is unchanged)
 */
bool PpaShrinkPacked(const PackedJpeg& packed, const page_image::TrimInfo& area, int box_w, int box_h,
                     page_image::GrayImage& image, bool* shrunk);

/** @brief The whole picture's Y as an image (what DecodeJpeg() gives). False on allocation failure. */
bool PackedToGray(const PackedJpeg& packed, page_image::GrayImage& image);

/** @brief Parts of the last DecodeJpeg() (for the log). */
struct HwJpegTimes {
    int decode_ms = 0;          // the hardware decoder, into its packed output
    int y_ms = 0;               // Y of each pixel out of that into the image
    const char* sampling = "";  // gray / 444 / 422 / 420
};
extern HwJpegTimes g_hw_jpeg_times;

#ifdef CIP_BENCH
/** @brief Bench only: true trims by copying the area out before the PPA (to compare the two). */
extern bool g_bench_trim_copy;
/** @brief Bench only: true takes the Y out of a 4:4:4 page before the PPA, as before C2. */
extern bool g_bench_no_packed;
/** @brief Bench only: which candidate Y layout to read (hw_image.cc); -1 = the one in use. */
extern int g_bench_layout;
#endif

} // namespace hw
} // namespace viewer
