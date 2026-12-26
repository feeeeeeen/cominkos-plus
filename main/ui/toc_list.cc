/**
 * @file toc_list.cc
 * @brief Layout and drawing of the EPUB table of contents (toc_list.h).
 */

#include "toc_list.h"

#include "ui_font.h"

#include <algorithm>
#include <cstdio>

namespace ui {

namespace {

constexpr int kScreenW = 684;
constexpr int kScreenH = 1216;
constexpr int kSide = 24;
constexpr int kIndent = 28;   // per depth
constexpr int kMaxDepth = 4;  // deeper entries indent no further
constexpr int kMark = 14;     // the current entry's dot
constexpr uint8_t kInk = 0;
constexpr uint8_t kRuleLevel = 10;
constexpr uint8_t kMuted = 6;
constexpr ui_font::Size kSmall = ui_font::Size::Small;

}  // namespace

int TocList::RowsPerPage() {
    return (kScreenH - kRowTop - kFooterH) / kRowH;
}

Rect TocList::RowRect(int row) {
    return {0, kRowTop + row * kRowH, kScreenW, kRowH};
}

void TocList::Open(const std::vector<Entry>& entries, int current) {
    entries_ = entries;
    current_ = current;
    page_ = current >= 0 ? current / RowsPerPage() : 0;
    open_ = true;
}

int TocList::PageCount() const {
    return std::max(1, static_cast<int>((entries_.size() + RowsPerPage() - 1) / RowsPerPage()));
}

bool TocList::Turn(int delta) {
    const int page = std::clamp(page_ + delta, 0, PageCount() - 1);
    if (page == page_) return false;
    page_ = page;
    return true;
}

TocList::Hit TocList::HitTest(int x, int y, int* index) const {
    if (y < kHeaderH) return x < 240 ? Hit::Back : Hit::None;
    if (y < kRowTop) return Hit::None;
    const int row = (y - kRowTop) / kRowH;
    const int i = page_ * RowsPerPage() + row;
    if (row >= RowsPerPage() || i >= static_cast<int>(entries_.size())) return Hit::None;
    *index = i;
    return Hit::Entry;
}

void TocList::Draw(Canvas& canvas) const {
    canvas.Fill(15);
    canvas.DrawTextIn({16, 0, 300, kHeaderH}, "← 目次", kInk, Align::Left, ui_font::Size::Large,
                      ui_font::Weight::Bold);
    char pages[24];
    std::snprintf(pages, sizeof(pages), "%d/%d", page_ + 1, PageCount());
    canvas.DrawTextIn({kScreenW - 180, 0, 164, kHeaderH}, pages, kInk, Align::Right, kSmall);
    canvas.FillRect({0, kHeaderH - 2, kScreenW, 2}, kInk);
    if (entries_.empty()) {
        canvas.DrawTextIn({kSide, kRowTop, kScreenW - 2 * kSide, kRowH}, "目次がありません", kMuted, Align::Left, kSmall);
        return;
    }
    const int first = page_ * RowsPerPage();
    for (int row = 0; row < RowsPerPage() && first + row < static_cast<int>(entries_.size()); ++row) {
        const Entry& e = entries_[first + row];
        const Rect r = RowRect(row);
        const int x = kSide + kMark + 12 + std::min(e.depth, kMaxDepth) * kIndent;
        if (first + row == current_) {
            canvas.FillCircle(kSide, r.y + (r.h - 8 - kMark) / 2, kMark, kInk);
        }
        const int w = kScreenW - kSide - x;
        canvas.DrawTextIn({x, r.y, w, r.h - 8}, FitTextMiddle(e.title, w, kSmall).c_str(), kInk, Align::Left, kSmall);
        canvas.FillRect({kSide, r.y + r.h - 4, kScreenW - 2 * kSide, 1}, kRuleLevel);
    }
    if (PageCount() > 1) {
        canvas.DrawTextIn({0, kScreenH - kFooterH, kScreenW, kFooterH - 4}, "左右のスワイプで次のページ", kMuted,
                          Align::Center, kSmall);
    }
}

}  // namespace ui
