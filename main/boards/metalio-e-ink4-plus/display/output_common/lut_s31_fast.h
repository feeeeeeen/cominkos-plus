/**
 * @file lut_s31_fast.h
 * @brief ComInkOS Plus: the ESP32-S31 line conversion of the panel update
 *        (difference line -> source driver bytes) without reading what it
 *        need not read.
 *
 * A panel update converts every line of the difference frame once per
 * waveform phase: four pixels (one byte each, to << 4 | from) through the
 * phase's lookup table into one byte of two bits a pixel. The frame is in
 * PSRAM, and reading it is most of the work: a line takes about 28 us, 22 of
 * them for the 1216 bytes (docs/display-ja.md 5.2). That took
 * over four fifths of both cores during an update: the page cache worker
 * crawled, and the line feeders had little margin before a line buffer
 * underrun.
 *
 * So, once per update, each group of 16 pixels gets two marks
 * (epd_lut_idle_bits()): all pixels unchanged (to == from), and all pixels
 * white on white. In a phase whose table drives no unchanged pixel (the page
 * turn modes), the groups with the first mark are four zero bytes without a
 * read; in a phase that only leaves white on white alone, the groups with
 * the second mark are (epd_lut_idle_kind() says which). Everything else goes
 * through the table as before: the output bytes are the same.
 */

#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Pixels a mark covers. */
#define EPD_LUT_IDLE_GROUP 16

/** @brief Bytes of marks for a line of `epd_width` pixels. */
#define EPD_LUT_IDLE_BYTES(epd_width) (((epd_width) / EPD_LUT_IDLE_GROUP + 7) / 8)

/** @brief What a phase's table lets the conversion skip. */
enum {
    EPD_LUT_IDLE_NONE = 0,      // nothing: unchanged pixels are driven too
    EPD_LUT_IDLE_UNCHANGED = 1, // groups of unchanged pixels
    EPD_LUT_IDLE_WHITE = 2,     // groups of white-on-white pixels
};

/**
 * @brief Mark the groups of a difference line: bit g of `unchanged` when
 *        pixels 16 g .. 16 g + 15 all have to == from, bit g of `white` when
 *        they are all 0xFF. Pixels past the last whole group get no mark.
 * @param ld The line, `epd_width` bytes, 4-byte aligned
 * @param unchanged, white EPD_LUT_IDLE_BYTES(epd_width) bytes each, written whole
 * @param finer Optional: [0] += the line's unchanged groups of 8 pixels,
 *        [1] += its unchanged groups of 4 (what smaller marks would cover:
 *        for the log)
 * @return Groups marked unchanged in the low 16 bits, white in the high 16
 */
uint32_t epd_lut_idle_bits(const uint32_t* ld, uint32_t epd_width, uint8_t* unchanged, uint8_t* white,
                           uint32_t* finer);

/**
 * @brief Which marks a phase may use, from its table.
 * @param conversion_lut The S31 1 KB table: four 256-entry tables, the
 *        pixel's two bits shifted by 0, 2, 4 and 6 (build_2ppB_lut_1k()).
 * @return EPD_LUT_IDLE_*
 */
int epd_lut_idle_kind(const uint8_t* conversion_lut);

/**
 * @brief Convert `epd_width` pixels (a multiple of 4) at `ld` into
 *        epd_width / 4 bytes at `epd_input`; groups marked in `idle` are
 *        zero bytes and are not read.
 * @param idle The line's marks of the kind epd_lut_idle_kind() gave for this
 *        table, or NULL (everything goes through the table)
 */
void epd_lut_1ppB_1k_s31(const uint32_t* ld, uint8_t* epd_input, const uint8_t* conversion_lut, uint32_t epd_width,
                         const uint8_t* idle);

/** @brief The plain conversion (what the vendor's loop does): for tests and the bench. */
void epd_lut_1ppB_1k_s31_reference(const uint32_t* ld, uint8_t* epd_input, const uint8_t* conversion_lut,
                                   uint32_t epd_width);

#ifdef __cplusplus
}
#endif
