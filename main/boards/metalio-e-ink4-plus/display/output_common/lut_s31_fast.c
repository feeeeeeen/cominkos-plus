/**
 * @file lut_s31_fast.c
 * @brief The ESP32-S31 line conversion of the panel update (lut_s31_fast.h).
 *
 * Derived from the vendor's C port of EPDiy's lookup (epdiy_riscv_ve_stub.c,
 * calc_epd_input_1ppB_1k_S3_VE_aligned(); EPDiy is LGPL-3.0).
 */

#include "lut_s31_fast.h"

#include <string.h>

#ifdef ESP_PLATFORM
#include <esp_attr.h>
#else
#define IRAM_ATTR
#endif
#if defined(__GNUC__)
#define EPD_O3 __attribute__((optimize("O3")))
#else
#define EPD_O3 // the PC test (MSVC)
#endif

// The first pixel of a word (its low byte) is bits 7:6 of the output byte.
#define LUT4(in)                                                                           \
    ((uint8_t)(lut[0x300 + ((in) & 0xFFu)] | lut[0x200 + (((in) >> 8) & 0xFFu)]            \
               | lut[0x100 + (((in) >> 16) & 0xFFu)] | lut[(in) >> 24]))

// Low nibbles of the four pixels: (in ^ (in >> 4)) & K_LOW is zero when
// every pixel has to == from.
#define K_LOW 0x0F0F0F0Fu

EPD_O3 void IRAM_ATTR epd_lut_1ppB_1k_s31_reference(
    const uint32_t* ld, uint8_t* epd_input, const uint8_t* conversion_lut, uint32_t epd_width
) {
    const uint8_t* lut = conversion_lut;
    const uint32_t n = epd_width >> 2;
    for (uint32_t j = 0; j < n; j++) {
        epd_input[j] = LUT4(ld[j]);
    }
}

EPD_O3 uint32_t epd_lut_idle_bits(const uint32_t* ld, uint32_t epd_width, uint8_t* unchanged, uint8_t* white,
                                  uint32_t* finer) {
    const uint32_t groups = epd_width / EPD_LUT_IDLE_GROUP;
    memset(unchanged, 0, EPD_LUT_IDLE_BYTES(epd_width));
    memset(white, 0, EPD_LUT_IDLE_BYTES(epd_width));
    uint32_t unchanged_count = 0;
    uint32_t white_count = 0;
    uint32_t eights = 0;
    uint32_t fours = 0;
    for (uint32_t g = 0; g < groups; g++) {
        const uint32_t in0 = ld[4 * g];
        const uint32_t in1 = ld[4 * g + 1];
        const uint32_t in2 = ld[4 * g + 2];
        const uint32_t in3 = ld[4 * g + 3];
        const uint32_t c0 = (in0 ^ (in0 >> 4)) & K_LOW;
        const uint32_t c1 = (in1 ^ (in1 >> 4)) & K_LOW;
        const uint32_t c2 = (in2 ^ (in2 >> 4)) & K_LOW;
        const uint32_t c3 = (in3 ^ (in3 >> 4)) & K_LOW;
        fours += (c0 == 0) + (c1 == 0) + (c2 == 0) + (c3 == 0);
        eights += ((c0 | c1) == 0) + ((c2 | c3) == 0);
        const uint32_t changed = c0 | c1 | c2 | c3;
        if (changed == 0) {
            unchanged[g >> 3] |= (uint8_t)(1u << (g & 7));
            unchanged_count++;
            if ((in0 & in1 & in2 & in3) == 0xFFFFFFFFu) {
                white[g >> 3] |= (uint8_t)(1u << (g & 7));
                white_count++;
            }
        }
    }
    if (finer != NULL) {
        finer[0] += eights;
        finer[1] += fours;
    }
    return (unchanged_count & 0xFFFFu) | (white_count << 16);
}

int IRAM_ATTR epd_lut_idle_kind(const uint8_t* conversion_lut) {
    // What the phase does to unchanged pixels (to == from: 0x00, 0x11 ..
    // 0xFF). The four tables hold the same two bits, shifted: one is enough.
    uint8_t driven = 0;
    for (uint32_t gray = 0; gray < 16; gray++) driven |= conversion_lut[gray * 0x11u];
    if (driven == 0) return EPD_LUT_IDLE_UNCHANGED;
    if (conversion_lut[0xFF] == 0) return EPD_LUT_IDLE_WHITE;
    return EPD_LUT_IDLE_NONE;
}

EPD_O3 void IRAM_ATTR epd_lut_1ppB_1k_s31(
    const uint32_t* ld, uint8_t* epd_input, const uint8_t* conversion_lut, uint32_t epd_width, const uint8_t* idle
) {
    const uint8_t* lut = conversion_lut;
    const uint32_t n = epd_width >> 2;
    uint32_t j = 0;
    if (idle != NULL) {
        const uint32_t zero = 0;
        const uint32_t groups = epd_width / EPD_LUT_IDLE_GROUP;
        for (uint32_t g = 0; g < groups; g++, j += 4) {
            if (idle[g >> 3] & (1u << (g & 7))) {
                memcpy(&epd_input[j], &zero, 4); // not read: every pixel's entry is 0
                continue;
            }
            const uint32_t in0 = ld[j];
            const uint32_t in1 = ld[j + 1];
            const uint32_t in2 = ld[j + 2];
            const uint32_t in3 = ld[j + 3];
            epd_input[j] = LUT4(in0);
            epd_input[j + 1] = LUT4(in1);
            epd_input[j + 2] = LUT4(in2);
            epd_input[j + 3] = LUT4(in3);
        }
    } else {
        for (; j + 4 <= n; j += 4) {
            const uint32_t in0 = ld[j];
            const uint32_t in1 = ld[j + 1];
            const uint32_t in2 = ld[j + 2];
            const uint32_t in3 = ld[j + 3];
            epd_input[j] = LUT4(in0);
            epd_input[j + 1] = LUT4(in1);
            epd_input[j + 2] = LUT4(in2);
            epd_input[j + 3] = LUT4(in3);
        }
    }
    for (; j < n; j++) {
        epd_input[j] = LUT4(ld[j]);
    }
}
