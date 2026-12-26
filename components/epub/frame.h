/**
 * @file frame.h
 * @brief A 684 x 1216 portrait view of the panel's 4 bpp frame.
 *
 * Same layout as ui::Canvas (main/ui/canvas.h): the native frame is
 * landscape (1216 x 684), two pixels a byte, even native x in the low
 * nibble; portrait (x, y) is native (y, native_h - 1 - x). Levels are 0
 * (black) .. 15 (white). Kept apart from ui::Canvas so the EPUB component
 * does not need the UI font.
 */
#pragma once

#include <cstdint>

namespace epub {

class Frame {
public:
    Frame(uint8_t* native, int native_w, int native_h) : frame_(native), nw_(native_w), nh_(native_h) {}

    int Width() const { return nh_; }
    int Height() const { return nw_; }

    void Fill(uint8_t level);
    void SetPixel(int x, int y, uint8_t level);
    uint8_t GetPixel(int x, int y) const;
    /** @brief Darken (x, y) toward black by `coverage` (0..255): ink over what is there. */
    void BlendInk(int x, int y, int coverage);
    void FillRect(int x, int y, int w, int h, uint8_t level);

    uint8_t* Native() { return frame_; }

private:
    uint8_t* frame_;
    int nw_;
    int nh_;
};

}  // namespace epub
