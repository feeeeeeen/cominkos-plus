/**
 * @file gesture.h
 * @brief Classify a touch stroke (down -> up) as a tap or a swipe.
 *
 * Portrait logical coordinates. Edge swipes start within kEdge pixels of a
 * screen edge (the bottom-edge swipe up opens the image quality panel, as
 * in ComInkOS).
 */

#pragma once

namespace ui {

enum class GestureKind {
    None,
    Tap,
    SwipeUp,
    SwipeDown,
    SwipeLeft,
    SwipeRight,
};

struct Gesture {
    GestureKind kind = GestureKind::None;
    int start_x = 0;
    int start_y = 0;
    int end_x = 0;
    int end_y = 0;
    bool from_bottom_edge = false;
    bool from_top_edge = false;
};

constexpr int kSwipeMin = 80;   // Movement that turns a tap into a swipe, px
constexpr int kEdge = 120;      // Edge zone for edge swipes, px

/** @brief Classify a finished stroke on a screen `height` pixels tall. */
Gesture ClassifyStroke(int start_x, int start_y, int end_x, int end_y, int height);

const char* GestureName(GestureKind kind);

} // namespace ui
