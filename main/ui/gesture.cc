/**
 * @file gesture.cc
 * @brief Tap / swipe classification.
 */

#include "gesture.h"

#include <cstdlib>

namespace ui {

Gesture ClassifyStroke(int start_x, int start_y, int end_x, int end_y, int height) {
    Gesture g;
    g.start_x = start_x;
    g.start_y = start_y;
    g.end_x = end_x;
    g.end_y = end_y;
    g.from_bottom_edge = start_y >= height - kEdge;
    g.from_top_edge = start_y < kEdge;
    const int dx = end_x - start_x;
    const int dy = end_y - start_y;
    if (std::abs(dx) < kSwipeMin && std::abs(dy) < kSwipeMin) {
        g.kind = GestureKind::Tap;
    } else if (std::abs(dy) >= std::abs(dx)) {
        g.kind = dy < 0 ? GestureKind::SwipeUp : GestureKind::SwipeDown;
    } else {
        g.kind = dx < 0 ? GestureKind::SwipeLeft : GestureKind::SwipeRight;
    }
    return g;
}

const char* GestureName(GestureKind kind) {
    switch (kind) {
        case GestureKind::Tap: return "tap";
        case GestureKind::SwipeUp: return "swipe up";
        case GestureKind::SwipeDown: return "swipe down";
        case GestureKind::SwipeLeft: return "swipe left";
        case GestureKind::SwipeRight: return "swipe right";
        case GestureKind::None: break;
    }
    return "none";
}

} // namespace ui
