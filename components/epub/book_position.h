/**
 * @file book_position.h
 * @brief Where a place is in the whole book, and which table-of-contents
 *        entry holds it (docs/epub-ja.md).
 *
 * The book's pages are not known until every chapter is laid out, so the
 * share read (status bar, slider) is by the spine items' sizes: the items
 * before, plus the share within the item (its page, or its character).
 *
 * The chapter number is the table of contents' order. A page belongs to the
 * last entry whose target lies on that page or before it: its spine item is
 * an earlier one, or it is this page's item and its character is at most the
 * page's first character or below the page's end. So the page a table of
 * contents entry jumps to (the page holding its target) counts as that
 * entry, also when the target is inside the page. An entry's target: its
 * spine item, and the character of its #fragment once the layout has passed
 * the fragment (unknown until then: it is past the pages laid out); a
 * fragment the whole item does not have is the item's start. Entries with
 * one target, or several targets on one page: the last of them. Pages
 * before the first entry's target (cover, title page): none. A book without
 * a table of contents counts its spine items.
 */
#pragma once

#include <climits>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "book.h"

namespace epub {

class BookMap {
public:
    /** @brief The spine items' sizes (bytes of their XHTML). */
    void SetSizes(const std::vector<uint32_t>& sizes);
    int SpineCount() const { return static_cast<int>(sizes_.size()); }

    /** @brief The share (0..1000) of the place `part` / `whole` of the way into spine item `spine`. */
    int Permille(int spine, int part, int whole) const;
    /** @brief The spine item at share `permille`, and how far into it (0..1000). */
    void FromPermille(int permille, int* spine, int* within_permille) const;

private:
    std::vector<uint32_t> sizes_;
    std::vector<uint64_t> before_;  // bytes of the items before each
    uint64_t total_ = 0;
};

constexpr int kTocUnknown = INT_MAX;  // a fragment the layout has not reached yet

struct TocPoint {
    int spine = -1;  // -1: not in the spine (never current)
    int chr = 0;     // the character its fragment is at (0: the item's start; kTocUnknown: not reached yet)
};

/** @brief The entries' targets before any layout: the item's start, or kTocUnknown with a fragment. */
std::vector<TocPoint> TocPoints(const std::vector<TocEntry>& toc);

/**
 * @brief The targets of the entries into spine item `spine` from its layout:
 *        `anchors` (id, character) found so far; `complete`: the item laid
 *        out to its end (a fragment not found then is the item's start).
 */
void UpdateTocPoints(std::vector<TocPoint>* points, const std::vector<TocEntry>& toc, int spine,
                     const std::vector<std::pair<std::string, int>>& anchors, bool complete);

/**
 * @brief The entry a page of item `spine` belongs to: its index, or -1
 *        before the first. `first_char`, `end_char`: the page's characters
 *        (Page::first_char, Page::EndChar()).
 */
int TocIndexForPage(const std::vector<TocPoint>& points, int spine, int first_char, int end_char);

}  // namespace epub
