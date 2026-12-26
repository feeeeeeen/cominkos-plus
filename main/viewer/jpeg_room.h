/**
 * @file jpeg_room.h
 * @brief Whether a page's hardware JPEG decode fits in PSRAM (*        docs/page-pipeline-ja.md).
 *
 * The hardware decoder writes the whole picture at full size (a 4:4:4 one
 * three bytes a pixel: 8.7 MB for 1429 x 2024), where the software decoders
 * decode at a scale near the screen. Before the hardware decode, the bytes
 * it and the steps right after it hold at once are counted from the JPEG's
 * header and compared with what PSRAM has free; when they do not fit, the
 * page goes to the software decoders instead.
 *
 * No ESP-IDF calls: the host tests build it (test/host/jpeg_room_test).
 */

#pragma once

#include <cstddef>
#include <cstdint>

namespace viewer {
namespace hw {

/** @brief The chroma sampling in a baseline JPEG's header. */
enum class JpegSampling : uint8_t { Gray, Yuv444, Yuv422, Yuv420 };

/** @brief "gray" / "444" / "422" / "420" (the page log's names). */
const char* SamplingName(JpegSampling sampling);

/**
 * @brief Bytes of the hardware decoder's output of a w x h picture: the
 *        packed format padded to whole MCUs (hw_image.cc DecodeRaw()),
 *        before the cache-line rounding.
 */
size_t JpegOutputBytes(int w, int h, JpegSampling sampling);

/** @brief One PPA shrink: the factor k / 16 and the output size. */
struct PpaStep {
    int k = 0;
    int out_w = 0;
    int out_h = 0;
};

/**
 * @brief The PPA's shrink of a w x h block toward the box (hw_image.cc):
 *        the smallest k / 16 whose output still covers the fitted size.
 * @return False when the PPA does not shrink it (no shrink needed, or
 *         less than one 1/16 step: the area average does it)
 */
bool PpaScale(int w, int h, int box_w, int box_h, PpaStep* step);

/** @brief What follows the decode (page_render.cc). */
struct JpegRoomPlan {
    bool ppa = false;       // the PPA shrinks the page (ViewSettings::ppa)
    uint8_t split = 0;      // ViewSettings::split (見開き分割 / 横表示)
    bool split_box = false; // a wide image is split in two screens (split 1 / 2 and a second frame)
};

/** @brief What CheckJpegRoom() counted. */
struct JpegRoom {
    bool fits = false;
    size_t output = 0;   // the decoder's output (the largest block it needs)
    size_t need = 0;     // the most PSRAM held at once, from the decode to the shrink
    size_t margin = 0;   // what is kept free on top of `need`
    // The blocks taken next while the output is still held, in their order
    // (0: none): the PPA's DMA buffer and the image it is copied into, or
    // the Y. Each is one piece of PSRAM, which free_total cannot promise:
    // the caller tries them (hw_image.cc ProbeRoom()).
    size_t after[2] = {0, 0};
};

/**
 * @brief Margin over `need`: for what other tasks may take meanwhile (the
 *        main task's screens, the page store) and the heap's own headers
 *        and alignment. The pages that fail need megabytes more than there
 *        is, so it need not be large; a larger one would only send pages
 *        that fit to the slower software decode.
 */
constexpr size_t kJpegRoomMargin = 256 * 1024;

/**
 * @brief Whether the hardware decode of a w x h JPEG, and the steps after
 *        it until its output is freed, fit in PSRAM.
 *
 * Counted (bytes held at once; the PPA's output twice, its DMA buffer and
 * the image it is copied into):
 * - the decode: output + input_copy;
 * - 4:4:4 left packed for the PPA (`packed`): output + 2 x PPA output, or
 *   output + Y (w x h) when the PPA does not shrink it or the picture is
 *   split (the Y is taken out first);
 * - the gray way: output + Y, then Y + 2 x PPA output (without the PPA:
 *   Y + Y, the trim's copy), and for a split Y + half + 2 x PPA output.
 *
 * @param packed     4:4:4 left in the decoder's packed form (DecodeJpegPacked())
 * @param input_copy Bytes of the bitstream's copy for the DMA (0 when none)
 * @param free_total heap_caps_get_free_size(MALLOC_CAP_SPIRAM)
 * @param free_largest heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM)
 */
JpegRoom CheckJpegRoom(int w, int h, JpegSampling sampling, bool packed, size_t input_copy, const JpegRoomPlan& plan,
                       size_t free_total, size_t free_largest);

} // namespace hw
} // namespace viewer
