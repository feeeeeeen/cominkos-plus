/**
 * @file screen_icons.cc
 * @brief See screen_icons.h.
 */

#include "screen_icons.h"

#include "icons.h"

namespace ui {

void DrawHomeIcon(Canvas& c, int x, int y, uint8_t level) {
    c.DrawMask(x, y, icons::kHomeW, icons::kHomeH, icons::kHome, level);
}

void DrawComicsIcon(Canvas& c, int x, int y, uint8_t level) {
    // 2 x 2 covers of 12 x 12, 4 px apart, outlined 2 px.
    for (int r = 0; r < 2; ++r) {
        for (int col = 0; col < 2; ++col) {
            c.StrokeRect({x + col * 16, y + r * 16, 12, 12}, 2, level);
        }
    }
}

void DrawBooksIcon(Canvas& c, int x, int y, uint8_t level) {
    // A page 22 x 28 with its top right corner folded, 4 lines of text.
    const int w = 22, h = 28, fold = 7;
    const int x0 = x + (kScreenIconSize - w) / 2;
    c.FillRect({x0, y, w - fold, 2}, level);                // top
    c.FillRect({x0, y, 2, h}, level);                       // left
    c.FillRect({x0, y + h - 2, w, 2}, level);               // bottom
    c.FillRect({x0 + w - 2, y + fold, 2, h - fold}, level); // right
    // The fold: a filled triangle in the cut corner.
    c.FillTriangle({x0 + w - fold, y}, {x0 + w, y + fold}, {x0 + w - fold, y + fold}, level);
    for (int i = 0; i < 4; ++i) c.FillRect({x0 + 5, y + 10 + i * 4, w - 10, 2}, level);
}

}  // namespace ui
