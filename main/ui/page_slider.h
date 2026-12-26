/**
 * @file page_slider.h
 * @brief Page slider for the reader (ComInkOS src/components/PageJumpPanel).
 *
 * Opened by a tap on the bottom strip of the page: a band along the bottom
 * edge with "N / total" and a slider. As in ComInkOS (and the Kindle app),
 * page 1 is at the right end, for right-to-left books. Unlike ComInkOS, this
 * panel can update part of the screen, so the number and the knob follow the
 * finger (DU, see app_main); the jump happens when the finger lifts, and the
 * slider stays up. A tap on the page outside it or a swipe down closes it.
 *
 * The bookshelf uses it too (docs/shelf-ja.md):
 * page 1 on the left, as its page dots, and the first name of the page
 * next to the number (SetFirstOnLeft(), SetCaption()).
 */

#pragma once

#include <cstdint>
#include <string>

#include "canvas.h"

namespace ui {

class PageSlider {
public:
    enum class Action : uint8_t {
        None,
        Moved,   // the target moved: redraw the slider (fast)
        Jump,    // go to Target() (the slider stays)
        Settled, // the finger left without a jump: redraw the slider cleanly
        Close,
        Button,  // the button at the band's end (SetButton()) was tapped
    };

    /** @brief Whether a tap at portrait y opens the slider (the bottom strip). */
    static bool IsOpenStrip(int y);

    void Open(int page, int page_count);
    /** @brief Page 1 at the left end (the bookshelf); the reader's is at the right. */
    void SetFirstOnLeft(bool on) { first_on_left_ = on; }
    /** @brief Text after the number for a page (small font, cut in the middle); nullptr = none. */
    void SetCaption(std::string (*caption)(int page)) { caption_ = caption; }
    /**
     * @brief The large text instead of "N / total" (EPUB: "45%"); nullptr =
     *        the number. The EPUB slider (stage E3) moves through 0..1000.
     */
    void SetLabel(std::string (*label)(int page)) { label_ = label; }
    /** @brief A button at the band's left end instead of the end label ("目次"); nullptr = none. */
    void SetButton(const char* text) { button_ = text; }
    /** @brief The button's box (empty without one). */
    Rect ButtonRect() const;
    void Close() { open_ = false; dragging_ = false; }
    bool IsOpen() const { return open_; }
    /** @brief A finger is on the slider (its stroke is not a page turn). */
    bool Dragging() const { return dragging_; }

    /** @brief The page on screen changed by other means (page turn). */
    void SetShown(int page) { shown_ = target_ = page; }
    int Target() const { return target_; }

    Action TouchDown(int x, int y);
    Action TouchHeld(int x, int y);
    /** @brief Finger up; `swipe_down` closes. */
    Action TouchUp(int x, int y, bool swipe_down);

    /** @brief The band the slider covers. */
    Rect PanelRect() const;

    void Draw(Canvas& canvas) const;

private:
    int PageAt(int x) const;
    int KnobX() const;

    bool open_ = false;
    bool dragging_ = false;
    bool moved_ = false; // the target moved during this touch
    int page_count_ = 0;
    int target_ = 0;
    int shown_ = 0;
    bool first_on_left_ = false;
    std::string (*caption_)(int page) = nullptr;
    std::string (*label_)(int page) = nullptr;
    const char* button_ = nullptr;
};

} // namespace ui
