/**
 * @file status_bar.cc
 * @brief Reading status bar (see status_bar.h; docs/ui-ja.md).
 */

#include "status_bar.h"

#include "battery_icon.h"

#include <algorithm>
#include <cstdio>

namespace ui {

namespace {

// The band: a 32 px line of small text next to the page, and the progress
// bar (its thickness + 4) along the screen edge. Left: "N/total" (black)
// and the read share (gray); right: the battery (icon and level, black)
// and the clock left of it (black);
// the title (gray) in between.
constexpr int kW = 684;
constexpr int kH = 1216;
constexpr int kTextH = 32;   // one line of the small font, with air
constexpr int kPad = 16;
constexpr int kItemGap = 16; // between the items of the line
constexpr int kBarPx[] = {2, 4, 8};
constexpr int kBodyW = 28;   // battery icon
constexpr int kBodyH = 14;
constexpr int kBodyRadius = 3;
constexpr int kBodyInset = 3;

constexpr uint8_t kBlack = 0;
constexpr uint8_t kMuted = 4;  // read share, title
constexpr uint8_t kTrack = 12; // the unread part of the progress bar
constexpr uint8_t kWhite = 15;

constexpr ui_font::Size kSmall = ui_font::Size::Small;

int BarHeight(const StatusBarStyle& style) {
    return style.progress ? kBarPx[std::clamp(style.thickness, 0, 2)] + 4 : 0;
}

} // namespace

Rect StatusBarRect(const StatusBarStyle& style) {
    if (style.position == StatusBarStyle::Position::Hidden) return {0, 0, 0, 0};
    const int h = kTextH + BarHeight(style);
    return style.position == StatusBarStyle::Position::Top ? Rect{0, 0, kW, h} : Rect{0, kH - h, kW, h};
}

void DrawStatusBar(Canvas& canvas, const ReadingStatus& status, const StatusBarStyle& style) {
    const Rect band = StatusBarRect(style);
    if (band.h == 0) return;
    canvas.FillRect(band, kWhite);
    const bool top = style.position == StatusBarStyle::Position::Top;
    const int bar_h = BarHeight(style);
    // Text line next to the page; the progress bar along the screen edge.
    const Rect line{0, top ? band.y + bar_h : band.y, kW, kTextH};
    const bool share = status.permille >= 0 || status.page_count > 0;
    if (style.progress && share) {
        const int thick = kBarPx[std::clamp(style.thickness, 0, 2)];
        const Rect track{kPad, top ? band.y + 2 : band.y + band.h - 2 - thick, kW - 2 * kPad, thick};
        canvas.FillRect(track, kTrack);
        // Right-to-left books: the read part grows from the right.
        const int read = status.permille >= 0 ? std::clamp(status.permille * track.w / 1000, 1, track.w)
                                              : std::clamp((status.page + 1) * track.w / status.page_count, 1, track.w);
        const int x = status.right_to_left ? track.x + track.w - read : track.x;
        canvas.FillRect({x, track.y, read, track.h}, kBlack);
    }

    // Left: page and share; right: battery; the name in between.
    int left = kPad;
    char text[48];
    if (style.page_count && status.chapter > 0) {
        // "章 3/33　12/34"; the chapter count goes first when it is long (the user).
        char chapter[24];
        std::snprintf(chapter, sizeof(chapter), "章 %d/%d", status.chapter, status.chapter_count);
        if (ui_font::TextWidth(chapter, kSmall) > kW / 4) std::snprintf(chapter, sizeof(chapter), "章 %d", status.chapter);
        left = canvas.DrawText(left, line.y + (line.h - ui_font::LineHeight(kSmall)) / 2, chapter, kBlack, kSmall) +
               kItemGap;
    }
    if (style.page_count && status.page_count > 0) {
        if (status.page_count_known) {
            // "12/290", no spaces round the slash, as "章 3/33" (the user).
            std::snprintf(text, sizeof(text), "%d/%d", status.page + 1, status.page_count);
        } else {
            std::snprintf(text, sizeof(text), "%d", status.page + 1);
        }
        left = canvas.DrawText(left, line.y + (line.h - ui_font::LineHeight(kSmall)) / 2, text, kBlack, kSmall) +
               kItemGap;
    }
    if (style.percent && share) {
        const int percent = status.permille >= 0 ? status.permille / 10 : (status.page + 1) * 100 / status.page_count;
        std::snprintf(text, sizeof(text), "%d%%", percent);
        left = canvas.DrawText(left, line.y + (line.h - ui_font::LineHeight(kSmall)) / 2, text, kMuted, kSmall) +
               kItemGap;
    }
    int right = kW - kPad;
    if (style.battery) {
        const int nub = std::max(2, kBodyH / 5);
        const Rect body{right - nub - kBodyW, line.y + (line.h - kBodyH) / 2, kBodyW, kBodyH};
        DrawBatteryIcon(canvas, body, kBodyRadius, kBodyInset, status.battery, kBlack);
        if (status.battery >= 0) {
            std::snprintf(text, sizeof(text), "%s%d%%", status.charging ? "充電中 " : "", status.battery);
        } else {
            std::snprintf(text, sizeof(text), "--%%");
        }
        const int w = ui_font::TextWidth(text, kSmall);
        const int x = body.x - 6 - w;
        canvas.DrawText(x, line.y + (line.h - ui_font::LineHeight(kSmall)) / 2, text, kBlack, kSmall);
        right = x - kItemGap;
    }
    if (style.clock && status.hour >= 0 && status.minute >= 0) {
        // Black as the battery: the right side holds the device's state.
        std::snprintf(text, sizeof(text), "%02d:%02d", status.hour, status.minute);
        const int w = ui_font::TextWidth(text, kSmall);
        canvas.DrawText(right - w, line.y + (line.h - ui_font::LineHeight(kSmall)) / 2, text, kBlack, kSmall);
        right -= w + kItemGap;
    }
    if (style.title && !status.title.empty() && right - left > 64) {
        // One line (a name from the SD card), cut in the middle when it does
        // not fit, so the volume at its end stays (as on the bookshelf).
        const std::string title = FitTextMiddle(status.title, right - left, kSmall);
        canvas.DrawTextIn({left, line.y, right - left, line.h}, title.c_str(), kMuted, Align::Center, kSmall);
    }
}

} // namespace ui
