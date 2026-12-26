/**
 * @file spread_turn.h
 * @brief Page turns with 見開きの分割 (docs/page-pipeline-ja.md): the
 *        page numbers stay one per image; a split image has two screens,
 *        its halves 0 and 1.
 *
 * No ESP-IDF calls (the host test builds it).
 */

#pragma once

#include <algorithm>

namespace viewer {

/** @brief A screen of the book: the page (image) and its half (1 = the second of a split image). */
struct TurnTarget {
    int page = 0;
    int half = 0;
};

/**
 * @brief Where a turn by `delta` goes from (page, half).
 * @param split Whether `page`'s image is split
 * @return The same screen at either end of the book. A turn back onto
 *         another page gives its half 0: the reader shows the last half
 *         of that image when it turns out to be split.
 */
inline TurnTarget NextScreen(int page, int half, bool split, int delta, int page_count) {
    if (delta == 1 && split && half == 0) return {page, 1};  // the first half -> the second
    if (delta == -1 && half == 1) return {page, 0};          // the second half -> the first
    const int next = std::clamp(page + delta, 0, std::max(page_count - 1, 0));
    if (next == page) return {page, half};                    // the end of the book
    return {next, 0};
}

} // namespace viewer
