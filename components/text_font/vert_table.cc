#include "vert_table.h"

#include <algorithm>
#include <vector>

namespace text_font {

namespace {

// Big-endian reads that fail (return false) outside the table.
class Reader {
public:
    Reader(const uint8_t* data, size_t size) : d_(data), n_(size) {}
    bool U16(size_t off, uint16_t* v) const {
        if (off + 2 > n_) return false;
        *v = static_cast<uint16_t>((d_[off] << 8) | d_[off + 1]);
        return true;
    }
    bool U32(size_t off, uint32_t* v) const {
        if (off + 4 > n_) return false;
        *v = (static_cast<uint32_t>(d_[off]) << 24) | (static_cast<uint32_t>(d_[off + 1]) << 16) |
             (static_cast<uint32_t>(d_[off + 2]) << 8) | d_[off + 3];
        return true;
    }
    bool Tag(size_t off, const char* tag) const {
        if (off + 4 > n_) return false;
        return d_[off] == tag[0] && d_[off + 1] == tag[1] && d_[off + 2] == tag[2] && d_[off + 3] == tag[3];
    }

private:
    const uint8_t* d_;
    size_t n_;
};

// The glyphs of a coverage table, in coverage index order.
bool ReadCoverage(const Reader& r, size_t off, std::vector<uint16_t>* glyphs) {
    uint16_t format = 0, count = 0;
    if (!r.U16(off, &format) || !r.U16(off + 2, &count)) return false;
    if (format == 1) {
        for (uint16_t i = 0; i < count; ++i) {
            uint16_t g;
            if (!r.U16(off + 4 + 2u * i, &g)) return false;
            glyphs->push_back(g);
        }
        return true;
    }
    if (format == 2) {
        for (uint16_t i = 0; i < count; ++i) {
            const size_t rec = off + 4 + 6u * i;
            uint16_t start, end, index;
            if (!r.U16(rec, &start) || !r.U16(rec + 2, &end) || !r.U16(rec + 4, &index)) return false;
            if (end < start) return false;
            // startCoverageIndex must follow on; ranges are in order.
            if (glyphs->size() != index) glyphs->resize(index, 0);
            for (uint32_t g = start; g <= end; ++g) glyphs->push_back(static_cast<uint16_t>(g));
        }
        return true;
    }
    return false;
}

bool ReadSingle(const Reader& r, size_t off, std::vector<std::pair<uint16_t, uint16_t>>* map) {
    uint16_t format = 0, cov_off = 0;
    if (!r.U16(off, &format) || !r.U16(off + 2, &cov_off)) return false;
    std::vector<uint16_t> cov;
    if (!ReadCoverage(r, off + cov_off, &cov)) return false;
    if (format == 1) {
        uint16_t delta = 0;
        if (!r.U16(off + 4, &delta)) return false;
        for (uint16_t g : cov) map->emplace_back(g, static_cast<uint16_t>(g + delta));  // modulo 65536
        return true;
    }
    if (format == 2) {
        uint16_t count = 0;
        if (!r.U16(off + 4, &count)) return false;
        for (size_t i = 0; i < cov.size() && i < count; ++i) {
            uint16_t sub;
            if (!r.U16(off + 6 + 2 * i, &sub)) return false;
            map->emplace_back(cov[i], sub);
        }
        return true;
    }
    return false;
}

}  // namespace

bool VertTable::Parse(const uint8_t* gsub, size_t size, VertTableInfo* info) {
    pairs_.clear();
    VertTableInfo local;
    VertTableInfo& in = info ? *info : local;
    in = VertTableInfo();
    if (!gsub || size < 10) return false;
    Reader r(gsub, size);
    in.has_gsub = true;
    uint16_t feature_list = 0, lookup_list = 0;
    if (!r.U16(6, &feature_list) || !r.U16(8, &lookup_list)) return false;

    uint16_t feature_count = 0;
    if (!r.U16(feature_list, &feature_count)) return false;
    // The lookups of every 'vert' / 'vrt2' feature record (one per script/language system).
    std::vector<uint16_t> vert_lookups, vrt2_lookups;
    for (uint16_t i = 0; i < feature_count; ++i) {
        const size_t rec = feature_list + 2u + 6u * i;
        const bool is_vert = r.Tag(rec, "vert");
        const bool is_vrt2 = r.Tag(rec, "vrt2");
        if (!is_vert && !is_vrt2) continue;
        uint16_t feat_off = 0, count = 0;
        if (!r.U16(rec + 4, &feat_off)) return false;
        const size_t feat = feature_list + feat_off;
        if (!r.U16(feat + 2, &count)) return false;
        for (uint16_t k = 0; k < count; ++k) {
            uint16_t idx;
            if (!r.U16(feat + 4 + 2u * k, &idx)) return false;
            (is_vrt2 ? vrt2_lookups : vert_lookups).push_back(idx);
        }
        (is_vrt2 ? in.has_vrt2 : in.has_vert) = true;
    }
    const std::vector<uint16_t>& use = !vrt2_lookups.empty() ? vrt2_lookups : vert_lookups;
    in.used_vrt2 = !vrt2_lookups.empty();
    std::vector<uint16_t> seen;
    uint16_t lookup_count = 0;
    if (!r.U16(lookup_list, &lookup_count)) return false;
    for (uint16_t idx : use) {
        bool dup = false;
        for (uint16_t s : seen) dup = dup || s == idx;
        if (dup || idx >= lookup_count) continue;
        seen.push_back(idx);
        ++in.lookups;
        uint16_t lk_off = 0;
        if (!r.U16(lookup_list + 2u + 2u * idx, &lk_off)) return false;
        const size_t lookup = lookup_list + lk_off;
        uint16_t type = 0, sub_count = 0;
        if (!r.U16(lookup, &type) || !r.U16(lookup + 4, &sub_count)) return false;
        for (uint16_t s = 0; s < sub_count; ++s) {
            uint16_t sub_off = 0;
            if (!r.U16(lookup + 6u + 2u * s, &sub_off)) return false;
            size_t sub = lookup + sub_off;
            uint16_t sub_type = type;
            if (type == 7) {  // extension: format 1, real type, 32-bit offset from this subtable
                uint16_t fmt = 0;
                uint32_t ext = 0;
                if (!r.U16(sub, &fmt) || !r.U16(sub + 2, &sub_type) || !r.U32(sub + 4, &ext) || fmt != 1) {
                    ++in.other_subtables;
                    continue;
                }
                sub += ext;
            }
            if (sub_type != 1) {
                ++in.other_subtables;
                continue;
            }
            if (ReadSingle(r, sub, &pairs_)) ++in.single_subtables;
            else ++in.other_subtables;
        }
    }
    // Sorted by glyph; the first lookup's pair for a glyph stays (as a map's
    // emplace kept it); a substitute that maps to itself is no substitute.
    std::stable_sort(pairs_.begin(), pairs_.end(),
                     [](const std::pair<uint16_t, uint16_t>& a, const std::pair<uint16_t, uint16_t>& b) {
                         return a.first < b.first;
                     });
    pairs_.erase(std::unique(pairs_.begin(), pairs_.end(),
                             [](const std::pair<uint16_t, uint16_t>& a, const std::pair<uint16_t, uint16_t>& b) {
                                 return a.first == b.first;
                             }),
                 pairs_.end());
    pairs_.erase(std::remove_if(pairs_.begin(), pairs_.end(),
                                [](const std::pair<uint16_t, uint16_t>& p) { return p.first == p.second; }),
                 pairs_.end());
    pairs_.shrink_to_fit();
    in.pairs = static_cast<int>(pairs_.size());
    return true;
}

uint32_t VertTable::Map(uint32_t glyph) const {
    if (glyph > 0xFFFF) return glyph;
    const auto it = std::lower_bound(pairs_.begin(), pairs_.end(), static_cast<uint16_t>(glyph),
                                     [](const std::pair<uint16_t, uint16_t>& p, uint16_t g) { return p.first < g; });
    return (it == pairs_.end() || it->first != glyph) ? glyph : it->second;
}

}  // namespace text_font
