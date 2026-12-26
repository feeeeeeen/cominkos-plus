/**
 * @file toc_list.h
 * @brief The EPUB table of contents over the whole screen (stage E3,
 *        docs/epub-ja.md): the entries one a row,
 *        indented by depth, the current one marked; pages of rows.
 *        Layout, drawing and taps only (epub_view / app_main act on them).
 */
#pragma once

#include <string>
#include <vector>

#include "canvas.h"

namespace ui {

class TocList {
public:
    struct Entry {
        std::string title;
        int depth = 0;
    };
    enum class Hit { None, Back, Entry };

    /** @brief Entries and the current one (-1: none); the page shown is the current one's. */
    void Open(const std::vector<Entry>& entries, int current);
    void Close() { open_ = false; }
    bool IsOpen() const { return open_; }
    bool Turn(int delta);
    int Page() const { return page_; }
    int PageCount() const;
    /** @brief A tap: Back (the header's arrow), Entry (`*index`), or None. */
    Hit HitTest(int x, int y, int* index) const;
    void Draw(Canvas& canvas) const;

    static constexpr int kHeaderH = 64;
    static constexpr int kRowTop = 76;
    static constexpr int kRowH = 72;
    static constexpr int kFooterH = 44;
    static int RowsPerPage();
    /** @brief A row's box on the screen (`row` 0.. on the page). */
    static Rect RowRect(int row);

private:
    std::vector<Entry> entries_;
    int current_ = -1;
    int page_ = 0;
    bool open_ = false;
};

}  // namespace ui
