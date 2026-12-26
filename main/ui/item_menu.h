/**
 * @file item_menu.h
 * @brief A small menu over a screen (docs/shelf-ja.md): a title
 *        line and a list of items, a rounded pop-up in the middle as the
 *        settings screen's. The bookshelf's long press on a book opens it.
 *
 * The caller builds the items, and only those that work now (an item that would do nothing is not shown, and a menu
 * with no item is not opened). Open() refuses an empty list.
 */

#pragma once

#include <string>
#include <vector>

#include "canvas.h"

namespace ui {

class ItemMenu {
public:
    struct Item {
        int id = 0;
        const char* label = ""; // a string literal (the large font has its characters)
    };

    /** @brief A tap inside the box but not on an item. */
    static constexpr int kNothing = -1;
    /** @brief A tap outside: the menu closed. */
    static constexpr int kClosed = -2;

    /**
     * @brief Open with `title` (one line in the small font: from the SD card,
     *        cut in the middle when long) and `items`.
     * @return False (and stays closed) when there is no item
     */
    bool Open(const std::string& title, const std::vector<Item>& items);
    void Close() { open_ = false; }
    bool IsOpen() const { return open_; }

    /** @brief The pop-up's area (portrait), for drawing it and updating the panel. */
    Rect BoxRect() const;

    /**
     * @brief A tap at portrait (x, y).
     * @return The item's id (the menu closes), kNothing, or kClosed (outside)
     */
    int HandleTap(int x, int y);

    void Draw(Canvas& canvas) const;

private:
    friend struct ItemMenuTest; // test/host/shelf_sample.cpp

    bool open_ = false;
    std::string title_;
    std::vector<Item> items_;
};

} // namespace ui
