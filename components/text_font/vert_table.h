/**
 * @file vert_table.h
 * @brief The OpenType 'vert' (or 'vrt2') single substitutions of a font,
 *        read from its GSUB table: glyph id -> vertical glyph id.
 *
 * FreeType does not apply GSUB, and HarfBuzz is not used (its size). This
 * reads only what vertical text needs: the lookups of the feature (all
 * scripts and languages together), lookup type 1 (single substitution,
 * formats 1 and 2) and type 7 (extension) wrapping type 1. Other lookup
 * types are counted and left out. 'vrt2' is preferred when the font has it
 * (it is meant to be complete on its own); otherwise 'vert'.
 *
 * Every offset is checked against the table's length.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace text_font {

struct VertTableInfo {
    bool has_gsub = false;
    bool has_vert = false;
    bool has_vrt2 = false;
    bool used_vrt2 = false;
    int lookups = 0;           // lookups of the feature used
    int single_subtables = 0;  // type 1 subtables read (through type 7 too)
    int other_subtables = 0;   // other types, left out
    int pairs = 0;             // substitutions in the table
};

class VertTable {
public:
    /** @brief Read the GSUB table (the bytes of the 'GSUB' table, not the font file). */
    bool Parse(const uint8_t* gsub, size_t size, VertTableInfo* info = nullptr);
    /** @return the substitute, or `glyph` when there is none */
    uint32_t Map(uint32_t glyph) const;
    size_t Size() const { return pairs_.size(); }
    void Clear() { pairs_.clear(); }
    /** @brief (glyph, substitute), sorted by glyph. */
    const std::vector<std::pair<uint16_t, uint16_t>>& Pairs() const { return pairs_; }

private:
    // One block for all the pairs (a hash map's node per pair took 8-byte
    // blocks: internal RAM on the device, about 15 KB for three faces).
    std::vector<std::pair<uint16_t, uint16_t>> pairs_;
};

}  // namespace text_font
