/**
 * @file popup_pages.h
 * @brief A list in a pop-up cut into pages.
 *
 * While the items fit (`fit` rows), one page holds them all, as before. With
 * more, each page holds `fit - 1` items and the last row turns the page
 * ("前へ", "n/m", "次へ"). The settings' folder pop-up uses it; a longer
 * choices list (the button roles) could too. No ESP-IDF (the host tests).
 */

#pragma once

#include <algorithm>

namespace ui {

struct ListPages {
    int count = 0;      // items in all
    int per_page = 0;   // items a page
    bool paged = false; // more than fit: the turning row is shown

    static ListPages Split(int count, int fit) {
        ListPages p;
        p.count = std::max(0, count);
        fit = std::max(2, fit);
        p.paged = p.count > fit;
        p.per_page = p.paged ? fit - 1 : std::max(1, p.count);
        return p;
    }
    /** @brief Rows of the pop-up's list (the same on every page). */
    int Rows() const { return paged ? per_page + 1 : count; }
    int PageCount() const { return count == 0 ? 1 : (count + per_page - 1) / per_page; }
    int Clamp(int page) const { return std::clamp(page, 0, PageCount() - 1); }
    int First(int page) const { return Clamp(page) * per_page; }
    /** @brief Items on `page` (the last one may hold fewer). */
    int Size(int page) const { return std::min(per_page, count - First(page)); }
    /** @brief The page holding item `index` (0 when out of range). */
    int PageOf(int index) const { return index < 0 || index >= count ? 0 : index / per_page; }
};

} // namespace ui
