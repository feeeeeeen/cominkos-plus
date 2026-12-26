/**
 * @file jpeg_room.cc
 * @brief CheckJpegRoom() and the PPA's shrink step (jpeg_room.h).
 */

#include "jpeg_room.h"

#include "epd_logical.h"
#include "page_view.h"

#include <algorithm>

#include "PageImage.h"

namespace viewer {
namespace hw {

namespace {

constexpr int kScaleSteps = 16; // PPA scale factors are k / 16
constexpr size_t kPpaAlign = 256; // hw_image.cc: the PPA's output buffer

size_t AlignUp(size_t n, size_t a) {
    return (n + a - 1) / a * a;
}

int AlignUpInt(int n, int a) {
    return (n + a - 1) / a * a;
}

// The PPA's output of the whole w x h picture toward the box, as hw_image.cc
// allocates it twice (its DMA buffer, then the image it is copied into); 0
// when the PPA does not shrink it. The trimmed area is smaller, so this is
// the most.
size_t PpaBytes(int w, int h, int box_w, int box_h, size_t* buffer = nullptr, size_t* image = nullptr) {
    PpaStep step;
    if (!PpaScale(w, h, box_w, box_h, &step)) return 0;
    const size_t n = static_cast<size_t>(step.out_w) * step.out_h;
    if (buffer != nullptr) *buffer = AlignUp(n, kPpaAlign);
    if (image != nullptr) *image = n;
    return AlignUp(n, kPpaAlign) + n;
}

} // namespace

const char* SamplingName(JpegSampling sampling) {
    switch (sampling) {
        case JpegSampling::Gray: return "gray";
        case JpegSampling::Yuv444: return "444";
        case JpegSampling::Yuv422: return "422";
        case JpegSampling::Yuv420: return "420";
    }
    return "?";
}

size_t JpegOutputBytes(int w, int h, JpegSampling sampling) {
    if (w <= 0 || h <= 0) return 0;
    int mcu_w = 8;
    int mcu_h = 8;
    int bytes_x2 = 2; // bytes per pixel x 2 (4:2:0 is 1.5)
    switch (sampling) {
        case JpegSampling::Gray: break;
        case JpegSampling::Yuv444: bytes_x2 = 6; break;
        case JpegSampling::Yuv422: bytes_x2 = 4; mcu_w = 16; break;
        case JpegSampling::Yuv420: bytes_x2 = 3; mcu_w = 16; mcu_h = 16; break;
    }
    return static_cast<size_t>(AlignUpInt(w, mcu_w)) * AlignUpInt(h, mcu_h) * bytes_x2 / 2;
}

bool PpaScale(int w, int h, int box_w, int box_h, PpaStep* step) {
    *step = PpaStep{};
    if (w <= 0 || h <= 0) return false;
    int dst_w = 0;
    int dst_h = 0;
    page_image::fitSize(w, h, box_w, box_h, &dst_w, &dst_h, false);
    if (dst_w >= w) return false; // no shrink
    // The smallest k / 16 that still covers the target; the driver sizes the
    // output as floor(k * side / 16).
    int k = (dst_w * kScaleSteps + w - 1) / w;
    while (k < kScaleSteps && (k * w / kScaleSteps < dst_w || k * h / kScaleSteps < dst_h)) ++k;
    if (k >= kScaleSteps) return false; // under 1/16 of a step: the area average does it
    step->k = k;
    step->out_w = k * w / kScaleSteps;
    step->out_h = k * h / kScaleSteps;
    return true;
}

JpegRoom CheckJpegRoom(int w, int h, JpegSampling sampling, bool packed, size_t input_copy, const JpegRoomPlan& plan,
                       size_t free_total, size_t free_largest) {
    JpegRoom room;
    room.margin = kJpegRoomMargin;
    room.output = JpegOutputBytes(w, h, sampling);
    if (room.output == 0) return room;

    // The box the page is fitted to (page_render.cc ShapePage()): sideways
    // for 横表示 by the picture's shape, as the render decides it.
    const bool landscape = ShowsLandscape(plan.split, w, h);
    const int box_w = landscape ? EPD_LOGICAL_H : EPD_LOGICAL_W;
    const int box_h = landscape ? EPD_LOGICAL_W : EPD_LOGICAL_H;
    const bool split = plan.split_box && IsSpread(w, h);
    const size_t y = static_cast<size_t>(w) * h;
    // A split's halves are shrunk to one screen each; the whole picture's
    // shrink to one screen is about as large as one half's.
    size_t ppa_buffer = 0;
    size_t ppa_image = 0;
    const size_t ppa = plan.ppa ? PpaBytes(split ? (w + 1) / 2 : w, h, box_w, box_h, &ppa_buffer, &ppa_image) : 0;
    const size_t half = (y + 1) / 2;

    size_t need = room.output + input_copy; // the decode
    if (packed) {
        // PpaShrinkPacked() reads the output; the Y is taken out instead
        // when it does not shrink or for the split's halves.
        need = std::max(need, room.output + ((split || ppa == 0) ? y : ppa));
        if (split || ppa == 0) {
            room.after[0] = y;
        } else {
            room.after[0] = ppa_buffer;
            room.after[1] = ppa_image;
        }
        if (split) need = std::max(need, y + half + ppa);
    } else {
        // TakeY() while the output is held, then the shrink from the Y.
        need = std::max(need, room.output + y);
        room.after[0] = y;
        size_t after = plan.ppa ? (ppa != 0 ? ppa : 0) : y;
        if (split) after = half + (plan.ppa ? ppa : half);
        need = std::max(need, y + after);
    }
    room.need = need;
    // The output in one block (with its cache-line alignment, within the margin).
    room.fits = free_total >= need + room.margin && free_largest >= room.output + room.margin / 4;
    return room;
}

} // namespace hw
} // namespace viewer
