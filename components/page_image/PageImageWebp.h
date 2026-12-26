#pragma once

#include "PageImage.h"

namespace page_image {

// WebP into 8-bit gray, for decode() (PageImageWebp.cpp). Same contract as
// the JPEG and PNG decoders there: `out` is allocated at the 1/2^n size that
// covers the box, `info` is filled, a set `cancel` stops it.
bool decodeWebp(const uint8_t* data, size_t size, int boxWidth, int boxHeight, GrayImage& out, DecodeInfo& info,
                const volatile bool* cancel, int maxScale);

}  // namespace page_image
