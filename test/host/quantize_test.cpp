// quantize_test.exe: page_image::quantize() with Floyd-Steinberg against the
// plain loop it replaced: every pixel must be the same.
#include "PageImage.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

// The loop before the rewrite, kept as the reference.
void ReferenceFloydSteinberg(page_image::GrayImage& image, const page_image::ToneSettings& settings) {
    uint8_t lut[256];
    page_image::buildToneLut(settings, lut);
    const int width = image.width();
    const int height = image.height();
    const int levelCount = settings.levels >= 2 ? settings.levels : 4;
    const int maxLevel = levelCount - 1;
    uint8_t levelTable[256];
    int16_t errorTable[256];
    for (int v = 0; v < 256; v++) {
        levelTable[v] = static_cast<uint8_t>((v * maxLevel + 127) / 255);
        errorTable[v] = static_cast<int16_t>(v - (levelTable[v] * 255 + maxLevel / 2) / maxLevel);
    }
    const size_t rowLen = static_cast<size_t>(width) + 2;
    std::vector<int16_t> errors(rowLen * 2, 0);
    int16_t* current = errors.data();
    int16_t* next = errors.data() + rowLen;
    for (int y = 0; y < height; y++) {
        uint8_t* row = image.row(y);
        for (int x = 0; x < width; x++) {
            int value = lut[row[x]] + current[x + 1] / 16;
            value = std::max(0, std::min(255, value));
            const int error = errorTable[value];
            row[x] = levelTable[value];
            current[x + 2] += static_cast<int16_t>(error * 7);
            next[x] += static_cast<int16_t>(error * 3);
            next[x + 1] += static_cast<int16_t>(error * 5);
            next[x + 2] += static_cast<int16_t>(error);
        }
        std::swap(current, next);
        std::memset(next, 0, rowLen * sizeof(int16_t));
    }
}

uint32_t s_seed = 2026;
uint32_t Next() {
    s_seed = s_seed * 1664525u + 1013904223u;
    return s_seed >> 8;
}

// Kinds of content: noise, smooth ramps, flat areas with hard edges (pages),
// and the extremes.
void Fill(page_image::GrayImage& image, int kind) {
    const int w = image.width();
    const int h = image.height();
    for (int y = 0; y < h; y++) {
        uint8_t* row = image.row(y);
        for (int x = 0; x < w; x++) {
            switch (kind) {
                case 0: row[x] = static_cast<uint8_t>(Next()); break;
                case 1: row[x] = static_cast<uint8_t>((x * 255) / std::max(1, w - 1)); break;
                case 2: row[x] = static_cast<uint8_t>(((x / 7 + y / 5) & 1) ? 255 : (Next() & 1 ? 0 : 40)); break;
                case 3: row[x] = static_cast<uint8_t>((y * 255) / std::max(1, h - 1) ^ (Next() & 3)); break;
                case 4: row[x] = (x + y) & 1 ? 255 : 0; break;
                default: row[x] = static_cast<uint8_t>(128 + (static_cast<int>(Next() % 9) - 4)); break;
            }
        }
    }
}

// findMargins() on a picture packed as the hardware JPEG decoder's 4:4:4
// output (three bytes a pixel, rows padded) against trimMargins() on the
// plain picture: the same area, and the area taken out of the packed data is
// the trimmed picture.
// How far findMargins() (one pass over the picture) is from the three-pass
// version it replaced: the cases whose area differs, and the largest
// difference of an edge in pixels (their grids differ: a few pixels).
int g_margin_moved = 0;
int g_margin_moved_most = 0;

int MarginCases(int* cases_out) {
    const int sizes[][2] = {{1280, 1780}, {684, 1216}, {333, 777}, {150, 90}, {1501, 2100}, {20, 20}};
    int cases = 0;
    int bad = 0;
    for (const auto& size : sizes) {
        for (int kind = 0; kind < 6; kind++) {
            for (int contrast = 0; contrast < 2; contrast++) {
                const int w = size[0];
                const int h = size[1];
                page_image::GrayImage plain;
                if (!plain.allocate(w, h)) return -1;
                // A page: white with noise near white, a block of ink at a
                // random place and sometimes a page number in a corner.
                std::memset(plain.pixels(), 255, static_cast<size_t>(w) * h);
                const int bx = static_cast<int>(Next() % (w / 3 + 1));
                const int by = static_cast<int>(Next() % (h / 3 + 1));
                const int bw = w / 3 + static_cast<int>(Next() % (w / 3 + 1));
                const int bh = h / 3 + static_cast<int>(Next() % (h / 3 + 1));
                if (kind != 5) {
                    for (int y = by; y < by + bh && y < h; y++) {
                        for (int x = bx; x < bx + bw && x < w; x++) {
                            plain.row(y)[x] = static_cast<uint8_t>(kind == 1 ? Next() : (kind == 2 ? 120 : 0));
                        }
                    }
                }
                if (kind == 3) {
                    for (int y = h - 8; y < h - 2; y++) {
                        for (int x = 4; x < 12 && x < w; x++) plain.row(y)[x] = 0;
                    }
                }
                if (kind == 4) {
                    for (int i = 0; i < w * h / 50; i++) plain.pixels()[Next() % (static_cast<uint32_t>(w) * h)] = 250;
                }
                page_image::ToneSettings tone;
                tone.contrast = static_cast<uint8_t>(contrast * 4);
                uint8_t lut[256];
                page_image::buildToneLut(tone, lut);

                // Packed: Y is the third byte of each pixel, rows 16 pixels longer.
                const size_t row_bytes = static_cast<size_t>(w + 16) * 3;
                std::vector<uint8_t> packed(row_bytes * h);
                for (auto& byte : packed) byte = static_cast<uint8_t>(Next());
                for (int y = 0; y < h; y++) {
                    for (int x = 0; x < w; x++) packed[y * row_bytes + static_cast<size_t>(x) * 3 + 2] = plain.row(y)[x];
                }
                page_image::GrayView view;
                view.base = packed.data() + 2;
                view.rowBytes = row_bytes;
                view.pixelBytes = 3;
                view.width = w;
                view.height = h;
                page_image::TrimInfo found;
                page_image::TrimInfo trimmed;
                if (!page_image::findMargins(view, lut, &found, nullptr)) return -1;
                page_image::TrimInfo before;
                if (!page_image::findMarginsThreePass(view, lut, &before, nullptr)) return -1;
                {
                    const int edges[4] = {std::abs(found.x - before.x), std::abs(found.y - before.y),
                                          std::abs(found.x + found.width - before.x - before.width),
                                          std::abs(found.y + found.height - before.y - before.height)};
                    int most = 0;
                    for (const int e : edges) most = e > most ? e : most;
                    if (most != 0 || found.trimmed != before.trimmed) {
                        g_margin_moved++;
                        std::printf("margins moved %dx%d kind %d contrast %d: %d,%d %dx%d (three passes: %d,%d %dx%d)\n",
                                    w, h, kind, tone.contrast, found.x, found.y, found.width, found.height, before.x,
                                    before.y, before.width, before.height);
                    }
                    if (most > g_margin_moved_most) g_margin_moved_most = most;
                }
                if (!page_image::trimMargins(plain, lut, &trimmed, nullptr)) return -1;
                cases++;
                bool same = found.trimmed == trimmed.trimmed && found.x == trimmed.x && found.y == trimmed.y &&
                            found.width == trimmed.width && found.height == trimmed.height &&
                            plain.width() == found.width && plain.height() == found.height;
                for (int y = 0; same && y < found.height; y++) {
                    for (int x = 0; x < found.width; x++) {
                        if (plain.row(y)[x] != packed[(found.y + y) * row_bytes + static_cast<size_t>(found.x + x) * 3 + 2]) {
                            same = false;
                            break;
                        }
                    }
                }
                if (!same) {
                    bad++;
                    std::printf("MARGINS DIFFERENT %dx%d kind %d contrast %d: found %d,%d %dx%d trimmed %d,%d %dx%d\n", w,
                                h, kind, tone.contrast, found.x, found.y, found.width, found.height, trimmed.x, trimmed.y,
                                trimmed.width, trimmed.height);
                }
            }
        }
    }
    *cases_out = cases;
    return bad;
}

} // namespace

// The page's own black and white (measureLevels) and the curve built on
// them (ToneSettings::autoTone). Returns the number of failed checks.
int AutoToneCases(int* cases) {
    int bad = 0;
    auto check = [&](bool ok, const char* what) {
        (*cases)++;
        if (!ok) {
            bad++;
            std::printf("FAILED auto tone: %s\n", what);
        }
    };
    // A page like a digital comic: black 27 on a fifth of it, white 255 on
    // half, a ramp between them on the rest.
    page_image::GrayImage page;
    if (!page.allocate(400, 300)) return -1;
    for (int y = 0; y < 300; y++) {
        for (int x = 0; x < 400; x++) {
            page.row(y)[x] = x < 80 ? 27 : x < 280 ? 255 : static_cast<uint8_t>(30 + (x - 280) * 220 / 120);
        }
    }
    uint8_t black = 99, white = 99;
    page_image::measureLevels(page, &black, &white);
    check(black == 29 && white == 251, "black 27 / white 255 page gives 29 / 251");
    // No dark and no light peak: nothing is cut.
    for (int y = 0; y < 300; y++) {
        for (int x = 0; x < 400; x++) page.row(y)[x] = static_cast<uint8_t>(64 + (x * 31 + y * 17) % 128);
    }
    page_image::measureLevels(page, &black, &white);
    check(black == 65 - 2 && white == 255, "a page without peaks: darkest 1% (63 at most) / 255");
    // Line art: white with 3% of ink spread over 20..49 (no single peak).
    for (int y = 0; y < 300; y++) {
        for (int x = 0; x < 400; x++) page.row(y)[x] = x < 12 ? static_cast<uint8_t>(20 + (x * 5 + y) % 30) : 255;
    }
    page_image::measureLevels(page, &black, &white);
    check(black >= 28 && black <= 31 && white == 251, "line art: the darkest 1% of the page");

    for (int strength = 1; strength <= 5; strength++) {
        page_image::ToneSettings tone;
        tone.levels = 16;
        tone.autoTone = static_cast<uint8_t>(strength);
        tone.blackValue = 26;
        tone.whiteValue = 250;
        uint8_t lut[256];
        uint8_t levels[256];
        page_image::buildToneLut(tone, lut);
        page_image::buildLevelLut(tone, levels);
        bool rising = true;
        for (int v = 1; v < 256; v++) rising = rising && lut[v] >= lut[v - 1];
        check(rising, "the curve never falls");
        check(lut[26] == 0 && lut[250] == 255 && lut[0] == 0 && lut[255] == 255, "black and white map to the ends");
        // The page's black (27 here) and its noise stay black; the tones of
        // dark screentone (51, 71, 94) keep steps of their own.
        check(levels[27] == 0 && levels[30] == 0, "ink stays level 0");
        check(levels[51] >= 2 && levels[71] > levels[51] && levels[94] >= levels[71], "dark tones keep their steps");
        if (strength == 1) check(levels[128] == 7 && levels[180] == 10, "autoTone 1 is a straight line");
        if (strength == 2) check(levels[128] == 6 && levels[180] == 9, "the chosen curve: 128 -> 6, 180 -> 9");
        if (strength == 5) check(levels[128] <= 4 && levels[180] <= 7, "the darkest curve: 128 -> 4 or less");
    }
    // Without autoTone the old curve is untouched by blackValue / whiteValue.
    page_image::ToneSettings plain;
    plain.contrast = 3;
    uint8_t a[256];
    uint8_t c[256];
    page_image::buildToneLut(plain, a);
    plain.blackValue = 26;
    plain.whiteValue = 250;
    page_image::buildToneLut(plain, c);
    check(std::memcmp(a, c, 256) == 0, "contrast curve unchanged");
    // Darken: the ends stay, everything between is darker and never rises
    // above the step before; with and without autoTone.
    for (int autoTone = 0; autoTone <= 5; autoTone += 5) {
        page_image::ToneSettings base;
        base.autoTone = static_cast<uint8_t>(autoTone);
        base.blackValue = 26;
        base.whiteValue = 250;
        uint8_t before[256];
        page_image::buildToneLut(base, before);
        bool ok = true;
        for (int d = 1; d <= 6; d++) {
            page_image::ToneSettings t = base;
            t.darken = static_cast<uint8_t>(d);
            uint8_t now[256];
            page_image::buildToneLut(t, now);
            ok = ok && now[0] == 0 && now[255] == 255 && now[128] < before[128];
            for (int v = 1; v < 256; v++) ok = ok && now[v] >= now[v - 1] && now[v] <= before[v];
            std::memcpy(before, now, 256);
        }
        check(ok, "darken: ends stay, each step darker, never falling");
    }
    return bad;
}

int main() {
    const int sizes[][2] = {{684, 951}, {1, 1}, {2, 3}, {17, 5}, {333, 777}, {684, 1216}, {1216, 684}, {3, 400}};
    const int levels[] = {2, 4, 8, 16};
    int cases = 0;
    int bad = 0;
    for (const auto& size : sizes) {
        for (const int level : levels) {
            for (int kind = 0; kind < 6; kind++) {
                for (int contrast = 0; contrast < 3; contrast++) {
                    page_image::ToneSettings tone;
                    tone.levels = level;
                    tone.dither = page_image::ToneSettings::Dither::FloydSteinberg;
                    tone.contrast = static_cast<uint8_t>(contrast * 3); // 0, 3, 6
                    page_image::GrayImage a;
                    page_image::GrayImage b;
                    if (!a.allocate(size[0], size[1]) || !b.allocate(size[0], size[1])) return 2;
                    Fill(a, kind);
                    std::memcpy(b.pixels(), a.pixels(), static_cast<size_t>(size[0]) * size[1]);
                    ReferenceFloydSteinberg(a, tone);
                    if (!page_image::quantize(b, tone, nullptr)) return 2;
                    cases++;
                    const size_t n = static_cast<size_t>(size[0]) * size[1];
                    size_t differing = 0;
                    for (size_t i = 0; i < n; i++) differing += a.pixels()[i] != b.pixels()[i];
                    if (differing != 0) {
                        bad++;
                        std::printf("DIFFERENT %dx%d levels %d kind %d contrast %d: %zu px\n", size[0], size[1], level,
                                    kind, tone.contrast, differing);
                    }
                }
            }
        }
    }
    std::printf("dither %s: %d cases, %d different\n", bad == 0 ? "ok" : "FAILED", cases, bad);
    int margin_cases = 0;
    const int margin_bad = MarginCases(&margin_cases);
    if (margin_bad < 0) return 2;
    std::printf("margins %s: %d cases, %d different\n", margin_bad == 0 ? "ok" : "FAILED", margin_cases,
                margin_bad);
    std::printf("margins against the three-pass version: %d of %d cases moved, at most %d px\n", g_margin_moved,
                margin_cases, g_margin_moved_most);
    int tone_cases = 0;
    const int tone_bad = AutoToneCases(&tone_cases);
    if (tone_bad < 0) return 2;
    std::printf("auto tone %s: %d checks, %d failed\n", tone_bad == 0 ? "ok" : "FAILED", tone_cases, tone_bad);
    std::printf("%s\n", bad == 0 && margin_bad == 0 && tone_bad == 0 ? "ALL OK" : "FAILED");
    return bad == 0 && margin_bad == 0 && tone_bad == 0 ? 0 : 1;
}
