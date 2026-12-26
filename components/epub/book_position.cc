#include "book_position.h"

#include <algorithm>

namespace epub {

void BookMap::SetSizes(const std::vector<uint32_t>& sizes) {
    sizes_ = sizes;
    before_.assign(sizes_.size(), 0);
    total_ = 0;
    for (size_t i = 0; i < sizes_.size(); ++i) {
        before_[i] = total_;
        total_ += std::max<uint32_t>(sizes_[i], 1);  // an empty item still takes a place
    }
}

int BookMap::Permille(int spine, int part, int whole) const {
    if (sizes_.empty() || total_ == 0) return 0;
    spine = std::clamp(spine, 0, SpineCount() - 1);
    const uint64_t size = std::max<uint32_t>(sizes_[spine], 1);
    uint64_t within = 0;
    if (whole > 0) within = size * static_cast<uint64_t>(std::clamp(part, 0, whole)) / static_cast<uint64_t>(whole);
    return static_cast<int>(std::min<uint64_t>(1000, (before_[spine] + within) * 1000 / total_));
}

void BookMap::FromPermille(int permille, int* spine, int* within_permille) const {
    *spine = 0;
    *within_permille = 0;
    if (sizes_.empty() || total_ == 0) return;
    const uint64_t at = total_ * static_cast<uint64_t>(std::clamp(permille, 0, 1000)) / 1000;
    int s = SpineCount() - 1;
    for (int i = 0; i < SpineCount(); ++i) {
        if (at < before_[i] + std::max<uint32_t>(sizes_[i], 1)) {
            s = i;
            break;
        }
    }
    *spine = s;
    const uint64_t size = std::max<uint32_t>(sizes_[s], 1);
    const uint64_t into = at > before_[s] ? at - before_[s] : 0;
    *within_permille = static_cast<int>(std::min<uint64_t>(1000, into * 1000 / size));
}

std::vector<TocPoint> TocPoints(const std::vector<TocEntry>& toc) {
    std::vector<TocPoint> points;
    points.reserve(toc.size() + 8);  // past 16 bytes (internal RAM otherwise)
    for (const TocEntry& e : toc) points.push_back({e.spine_index, e.fragment.empty() ? 0 : kTocUnknown});
    return points;
}

void UpdateTocPoints(std::vector<TocPoint>* points, const std::vector<TocEntry>& toc, int spine,
                     const std::vector<std::pair<std::string, int>>& anchors, bool complete) {
    for (size_t i = 0; i < toc.size() && i < points->size(); ++i) {
        if (toc[i].spine_index != spine || toc[i].fragment.empty()) continue;
        int chr = complete ? 0 : kTocUnknown;
        for (const auto& an : anchors) {
            if (an.first == toc[i].fragment) {
                chr = an.second;
                break;
            }
        }
        (*points)[i].chr = chr;
    }
}

int TocIndexForPage(const std::vector<TocPoint>& points, int spine, int first_char, int end_char) {
    int found = -1;
    for (size_t i = 0; i < points.size(); ++i) {
        const TocPoint& p = points[i];
        if (p.spine < 0 || p.spine > spine) continue;
        if (p.spine < spine || p.chr <= first_char || p.chr < end_char) found = static_cast<int>(i);
    }
    return found;
}

}  // namespace epub
