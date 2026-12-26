// lut_test.exe: the ESP32-S31 line conversion with its marks
// (output_common/lut_s31_fast.c) against the plain loop: the same bytes for
// every kind of table and line.
#include "lut_s31_fast.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

uint32_t s_seed = 20261122;
uint32_t Next() {
    s_seed = s_seed * 1664525u + 1013904223u;
    return s_seed >> 8;
}

// The 1 KB table: two bits a transition, in four tables shifted by 0, 2, 4, 6.
// kind 0: no unchanged pixel driven; 1: only white on white left alone;
// 2: unchanged pixels driven too; 3: black on black driven, the rest of the
// unchanged ones not (GL16's last phases).
void MakeLut(int kind, uint8_t* lut) {
    for (int v = 0; v < 256; v++) lut[v] = static_cast<uint8_t>(Next() & 3);
    for (int g = 0; g < 16; g++) {
        const int v = g * 0x11;
        if (kind == 0) lut[v] = 0;
        if (kind == 1) lut[v] = static_cast<uint8_t>(g == 15 ? 0 : 1 + (Next() % 3));
        if (kind == 2) lut[v] = static_cast<uint8_t>(1 + (Next() % 3));
        if (kind == 3) lut[v] = static_cast<uint8_t>(g == 0 ? 1 : 0);
    }
    for (int t = 1; t < 4; t++) {
        for (int v = 0; v < 256; v++) lut[t * 256 + v] = static_cast<uint8_t>(lut[v] << (2 * t));
    }
}

// A difference line: one byte a pixel, to << 4 | from.
void MakeLine(int kind, uint8_t* line, int pixels) {
    for (int x = 0; x < pixels; x++) {
        switch (kind) {
            case 0: line[x] = 0xFF; break;                                        // white stays white
            case 1: line[x] = static_cast<uint8_t>((Next() % 16) * 0x11); break;  // unchanged grays
            case 2: line[x] = static_cast<uint8_t>(Next()); break;                // noise
            case 3: line[x] = static_cast<uint8_t>((x / 37) % 3 == 0 ? Next() : 0xFF); break; // runs
            case 4: line[x] = static_cast<uint8_t>(x % 16 == 7 ? 0xF0 : 0xFF); break; // one changed pixel in 16
            default: line[x] = static_cast<uint8_t>((x / 5) % 2 ? 0x00 : (Next() % 16) * 0x11); break;
        }
    }
}

} // namespace

int main() {
    const int widths[] = {1216, 16, 4, 8, 20, 36, 1200, 684};
    int cases = 0;
    int bad = 0;
    int with_marks = 0;
    for (int lut_kind = 0; lut_kind < 4; lut_kind++) {
        for (int round = 0; round < 8; round++) {
            alignas(16) uint8_t lut[1024];
            MakeLut(lut_kind, lut);
            for (const int width : widths) {
                for (int line_kind = 0; line_kind < 6; line_kind++) {
                    std::vector<uint32_t> line(width / 4 + 4);
                    MakeLine(line_kind, reinterpret_cast<uint8_t*>(line.data()), width);
                    // Guard bytes after the output: nothing past width / 4 may be written.
                    std::vector<uint8_t> want(width / 4 + 8, 0xA5);
                    std::vector<uint8_t> got(width / 4 + 8, 0xA5);
                    epd_lut_1ppB_1k_s31_reference(line.data(), want.data(), lut, static_cast<uint32_t>(width));
                    // The marks as an update makes them, and the ones this table may use.
                    std::vector<uint8_t> unchanged(EPD_LUT_IDLE_BYTES(width) + 1, 0xEE);
                    std::vector<uint8_t> white(EPD_LUT_IDLE_BYTES(width) + 1, 0xEE);
                    epd_lut_idle_bits(line.data(), static_cast<uint32_t>(width), unchanged.data(), white.data(), nullptr);
                    const int kind = epd_lut_idle_kind(lut);
                    const uint8_t* idle = kind == EPD_LUT_IDLE_UNCHANGED ? unchanged.data()
                                          : kind == EPD_LUT_IDLE_WHITE   ? white.data()
                                                                         : nullptr;
                    epd_lut_1ppB_1k_s31(line.data(), got.data(), lut, static_cast<uint32_t>(width), idle);
                    // Without marks it is the plain conversion.
                    std::vector<uint8_t> plain(width / 4 + 8, 0xA5);
                    epd_lut_1ppB_1k_s31(line.data(), plain.data(), lut, static_cast<uint32_t>(width), nullptr);
                    cases++;
                    const bool guard_ok = unchanged.back() == 0xEE && white.back() == 0xEE;
                    if (want != got || want != plain || !guard_ok) {
                        bad++;
                        std::printf("DIFFERENT table %d (kind %d) width %d line %d\n", lut_kind, kind, width, line_kind);
                    }
                    if (idle != nullptr) with_marks++;
                }
            }
        }
    }
    std::printf("%s: %d cases (%d with marks), %d different\n", bad == 0 ? "ALL OK" : "FAILED", cases, with_marks, bad);
    return bad == 0 ? 0 : 1;
}
