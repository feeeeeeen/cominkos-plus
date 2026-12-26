#include "frame.h"

#include <algorithm>
#include <cstring>

namespace epub {

void Frame::Fill(uint8_t level) {
    level &= 0x0F;
    std::memset(frame_, level | (level << 4), static_cast<size_t>(nw_ / 2) * nh_);
}

void Frame::SetPixel(int x, int y, uint8_t level) {
    if (x < 0 || y < 0 || x >= Width() || y >= Height()) return;
    const int nx = y;
    const int ny = nh_ - 1 - x;
    uint8_t* byte = frame_ + ny * (nw_ / 2) + (nx >> 1);
    level &= 0x0F;
    *byte = (nx & 1) ? static_cast<uint8_t>((*byte & 0x0F) | (level << 4))
                     : static_cast<uint8_t>((*byte & 0xF0) | level);
}

uint8_t Frame::GetPixel(int x, int y) const {
    if (x < 0 || y < 0 || x >= Width() || y >= Height()) return 15;
    const int nx = y;
    const int ny = nh_ - 1 - x;
    const uint8_t byte = frame_[ny * (nw_ / 2) + (nx >> 1)];
    return (nx & 1) ? (byte >> 4) : (byte & 0x0F);
}

void Frame::BlendInk(int x, int y, int coverage) {
    if (coverage <= 0 || x < 0 || y < 0 || x >= Width() || y >= Height()) return;
    if (coverage > 255) coverage = 255;
    const int nx = y;
    const int ny = nh_ - 1 - x;
    uint8_t* byte = frame_ + ny * (nw_ / 2) + (nx >> 1);
    const int bg = (nx & 1) ? (*byte >> 4) : (*byte & 0x0F);
    const int level = (bg * (255 - coverage) + 127) / 255;
    *byte = (nx & 1) ? static_cast<uint8_t>((*byte & 0x0F) | (level << 4))
                     : static_cast<uint8_t>((*byte & 0xF0) | level);
}

void Frame::FillRect(int x, int y, int w, int h, uint8_t level) {
    const int x0 = std::max(0, x), y0 = std::max(0, y);
    const int x1 = std::min(Width(), x + w), y1 = std::min(Height(), y + h);
    for (int yy = y0; yy < y1; ++yy)
        for (int xx = x0; xx < x1; ++xx) SetPixel(xx, yy, level);
}

}  // namespace epub
