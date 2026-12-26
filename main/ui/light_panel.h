/**
 * @file light_panel.h
 * @brief Frontlight panel: a sheet hanging from the top of the screen.
 *
 * ComInkOS src/activities/util/FrontlightPanelActivity on the 684 x 1216
 * touch screen, with the vendor frontlight functions (on / off, brightness,
 * warmth; vendor screen_frontlight.cc): a battery band, then two slider rows,
 * each a caption with its value above [-] [capsule] [+] [button]. The
 * brightness row's button turns the light on / off (filled sun = on), the
 * warmth row's closes the panel with a clean (GC16) redraw underneath. A
 * grabber sits on the bottom edge, the edge the sheet is pulled down by.
 *
 * Touch: drag a capsule, tap or hold - / + (one percent, repeating while
 * held). Swipe up, a tap below the sheet, power or BOOT close it. Values go
 * to the light module at once (the light changes while dragging); the caller
 * redraws the controls (see app_main).
 */

#pragma once

#include <cstdint>

#include "canvas.h"

namespace ui {

class LightPanel {
public:
    enum class Action : uint8_t {
        None,
        Changed, // a value changed: redraw the controls (fast while the finger is down)
        Settled, // the finger left after changes: redraw the controls cleanly
        Refresh, // close with a clean redraw underneath
        Close,   // close
    };

    struct Options {
        int battery = -1; // percent, -1 = unknown
        bool charging = false;
    };

    void Open(const Options& options);
    void Close() { open_ = false; }
    bool IsOpen() const { return open_; }

    Action TouchDown(int x, int y, int64_t now_us);
    /** @brief Finger still down at (x, y): drags a slider, repeats - / +. */
    Action TouchHeld(int x, int y, int64_t now_us);
    /** @brief Finger up; `swipe_up` when the stroke was an upward swipe. */
    Action TouchUp(int x, int y, bool swipe_up);

    /** @brief The sheet (the area the panel covers). */
    Rect SheetRect() const;
    /** @brief The two slider rows (what changes while the values move). */
    Rect ControlsRect() const;

    void Draw(Canvas& canvas) const;
    /**
     * @brief Draw again only what moves with the values (*        docs/ui-ja.md): the captions' values, the
     *        capsules and, when the light went on or off, the sun. The rest
     *        of the sheet must be in the canvas from Draw(); the result is
     *        the same as Draw() inside ControlsRect().
     */
    void DrawControls(Canvas& canvas) const;

private:
    enum class Target : uint8_t { None, BrightSlider, WarmSlider, BrightMinus, BrightPlus, WarmMinus, WarmPlus,
                                  Toggle, Refresh, Outside };

    Target HitTest(int x, int y) const;
    bool Step(Target target);            // - / + by one; true when the value changed
    bool Drag(Target slider, int x);     // value from the finger's x; true when changed

    bool open_ = false;
    Options options_;
    Target pressed_ = Target::None;
    bool changed_ = false;        // values changed since the finger went down
    int64_t next_repeat_us_ = 0;  // - / + held: next step
    mutable bool drawn_on_ = false; // the sun as last drawn (DrawControls())
};

} // namespace ui
