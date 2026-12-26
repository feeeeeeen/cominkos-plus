/**
 * @file page_render.h
 * @brief A page's pictures kept between renders while the image quality
 *        panel is open (docs/page-pipeline-ja.md 11.6),
 *        so a changed value is applied from the step it changes:
 *
 *   decode -> [split] -> trim -> shrink -> | levels -> sharpen -> quantize -> layout
 *   ^ Q2: the decoded picture              ^ Q1: each screen's shrunk picture
 *
 * Q1 (the "shaped" pictures) serve when only what comes after the shrink
 * changed (自動レベル, 全体の濃さ, ディザ, 画像の位置, シャープ, the 8-gray
 * pages); with 余白カット on, also only when the margins come out the same
 * (自動レベル and 全体の濃さ move what counts as white: checked on the kept
 * decoded picture, or by the same tone curve). Q2 (the decoded picture)
 * serves when the trim, the shrink or the split changed: the ZIP read and
 * the decode are skipped. A picture the hardware decoder left packed (4:4:4
 * for the PPA) is shaped from that packed output; its Y is kept only to
 * check the margins, never to shape from.
 *
 * Every frame made from a memo is the same as one made from the start (the
 * steps are the same functions on the same pixels; test/host/render_test).
 * Memory: the decoded picture only when it is at most kMaxDecodedBytes and
 * PSRAM keeps room for a working copy of it; otherwise only Q1.
 *
 * One task at a time (the page cache worker).
 */

#pragma once

#include <cstddef>
#include <cstdint>

#include "PageImage.h"
#include "page_view.h"

namespace viewer {

struct RenderMemo {
    static constexpr size_t kMaxDecodedBytes = 8u << 20;

    // Q2: the decoded picture (gray), what decoding depended on, its log.
    bool decoded_valid = false;
    bool decoded_packed = false; // the packed output's Y: for the margins only
    bool hw_jpeg = false;
    bool ppa = false;
    bool split_box = false;      // decoded for two screens side by side
    int decode_box_w = 0;        // the box it was decoded for (DecodeBoxFor())
    int decode_box_h = 0;
    page_image::GrayImage decoded;
    ViewStats decode_stats;      // decode info and times, for the log

    // Q1: each screen's picture after the trim and the shrink.
    struct Shaped {
        page_image::GrayImage image;
        page_image::TrimInfo area;   // the margins cut (trim on)
        ViewStats stats;             // up to the shrink, for the log
    };
    bool shaped_valid = false;
    uint64_t shape_key = 0;          // what shaping depended on (ShapeKey())
    uint8_t trim_lut[256] = {};      // the tone curve the margins were found with (trim on)
    int screens = 0;                 // 1, or 2 when the picture was split
    Shaped shaped[2];

    // How the last render through this memo was made: "full", "decoded" or
    // "shaped" (for the log); "prepared" after PrepareMemo().
    const char* last = "full";

    void Clear();
};

/**
 * @brief Keep a page's pictures without making its frame (2026-11-26: when
 *        the quality panel opens, the page on screen is made once more in
 *        the background, so the first change is quick too). The decode and
 *        the shaping as RenderImage() with these settings would do them;
 *        the levels, quantize and layout are left out.
 * @param two_screens The caller makes split pages' second screens (its
 *        RenderImage() gets a `second` frame)
 * @return False when nothing could be kept (memory, cancel, a broken image)
 */
bool PrepareMemo(const uint8_t* data, size_t size, const ViewSettings& settings, bool two_screens, RenderMemo& memo,
                 ViewStats* stats, const volatile bool* cancel);

/** @brief Result of RenderFromMemo(). */
enum class MemoRender : uint8_t {
    Miss,   // nothing kept fits these settings: extract and RenderImage() with the memo
    Done,   // made (frame, and second when split)
    Failed, // made from the memo but failed (memory, cancel): as RenderImage() failing
};

/**
 * @brief Make the page from what `memo` holds, from the latest step the
 *        settings allow. Arguments as RenderImage()'s.
 */
MemoRender RenderFromMemo(RenderMemo& memo, const ViewSettings& settings, uint8_t* frame, ViewStats* stats,
                          const volatile bool* cancel, uint8_t* second, bool* split);

} // namespace viewer
