/**
 * @file books_stroke.h
 * @brief What a finished stroke does on the EPUB bookshelf (書籍,
 *        docs/epub-ja.md 9.1). The screen is a list, one book a row, so its
 *        pages turn with vertical swipes: up = the next page, down = the
 *        page before (the list moves with the finger). Sideways swipes do
 *        nothing here (the comic bookshelf and the home screen keep theirs).
 *
 * With the page slider up: a swipe down from the top edge opens the
 * frontlight panel (the slider closes); a vertical swipe that starts off the
 * slider's band turns the page (the slider stays and follows); the rest goes
 * to the slider (a drag on it, a swipe down on it or a tap outside closes it).
 * No ESP-IDF (the host tests).
 */
#pragma once

#include "gesture.h"

namespace shelf {

enum class BooksStroke {
    None,    // nothing
    Light,   // the frontlight panel (the slider, when up, closed first)
    Tap,     // a tap at (start_x, start_y): a row, the header, the page dots
    Next,    // the next page
    Prev,    // the page before
    Slider,  // to the page slider (PageSlider::TouchUp())
};

inline BooksStroke ClassifyBooksStroke(const ui::Gesture& g, bool slider_open, bool slider_dragging,
                                       bool on_slider_band) {
    using K = ui::GestureKind;
    const bool vertical = g.kind == K::SwipeUp || g.kind == K::SwipeDown;
    const bool sideways = g.kind == K::SwipeLeft || g.kind == K::SwipeRight;
    if (slider_open) {
        if (slider_dragging) return BooksStroke::Slider;
        if (g.kind == K::SwipeDown && g.from_top_edge) return BooksStroke::Light;
        if (vertical && !on_slider_band) return g.kind == K::SwipeUp ? BooksStroke::Next : BooksStroke::Prev;
        if (sideways) return BooksStroke::None;
        return BooksStroke::Slider;
    }
    if (g.kind == K::SwipeDown && g.from_top_edge) return BooksStroke::Light;
    if (g.kind == K::Tap) return BooksStroke::Tap;
    if (g.kind == K::SwipeUp) return BooksStroke::Next;
    if (g.kind == K::SwipeDown) return BooksStroke::Prev;
    return BooksStroke::None;
}

}  // namespace shelf
