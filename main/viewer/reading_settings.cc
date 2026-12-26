/**
 * @file reading_settings.cc
 * @brief Global values, per-book overrides and their file formats.
 */

#include "reading_settings.h"

#include <cstdio>
#include <cstring>

namespace reading_settings {

namespace {

// Override block version (ComInkOS uses 0x5A for its own field list; this
// project starts its own series). Change it whenever the field list changes
// meaning; unknown blocks are ignored. 0x81: before the 2026-11-23 cleanup
// (converted when read).
constexpr uint8_t kBlockMagic = 0x82;
constexpr uint8_t kBlockMagicV1 = 0x81;

// Global file: "CIPS", version, field count, values. Version 1: before the
// 2026-11-23 cleanup (converted when read).
constexpr char kFileMagic[4] = {'C', 'I', 'P', 'S'};
constexpr uint8_t kFileVersion = 2;

struct FieldInfo {
    const char* label;
    uint8_t count;
    uint8_t default_value; // the fixed value of a retired field
    bool image;
    bool retired;
    const char* values[7];
};

// The defaults (chosen on the device after some weeks of use):
// 余白カット あり, 縮小 PPA, シャープ なし, 自動レベル 濃さ1, 全体の濃さ 1,
// ディザ 誤差拡散, 画像の位置 中央, 残像の消去 毎ページ, 波形 強め, 見開き分割 なし.
// A saved file keeps its own values; version 1 files take theirs from
// V1Default() below.
const FieldInfo kFields[kFieldCount] = {
    {"コントラスト", 7, 0, true, true, {"なし", "1", "2", "3", "4", "5", "6"}},
    {"白の調整", 3, 0, true, true, {"なし", "弱", "強"}},
    {"ディザ", 3, 1, true, false, {"なし", "誤差拡散", "Atkinson"}},
    // "面積平均" is the one on both cores (same picture as on one, ~3x faster).
    {"縮小", 3, 1, true, false, {"面積平均", "PPA", "Lanczos"}},
    {"余白カット", 2, 1, true, false, {"なし", "あり"}},
    {"シャープ", 3, 0, true, false, {"なし", "弱", "強"}},
    {"ページ送り", 2, 1, false, true, {"GC16", "GL16"}},
    {"残像の消去", 5, 0, false, false, {"毎ページ", "5ページ", "10ページ", "20ページ", "しない"}},
    // Image field too: "8階調" also prepares the pages in 8 steps. "強め"
    //: the standard tables with longer saturation (16 steps).
    {"波形", 4, 3, true, false, {"標準", "短め", "8階調", "強め"}},
    {"JPEG展開", 2, 0, true, true, {"ソフト", "ハード"}},
    {"画像の位置", 3, 0, true, false, {"中央", "上", "下"}},
    {"自動レベル", 6, 2, true, false, {"なし", "濃さなし", "濃さ1", "濃さ2", "濃さ3", "濃さ4"}},
    {"全体の濃さ", 7, 1, true, false, {"なし", "1", "2", "3", "4", "5", "6"}},
    // Appended: older files and blocks lack it and take "なし" /
    // the common value. An image field: the pages are made again. "見開き分割":
    // "見開きの分割" does not fit the quality panel's tile.
    // 横表示 (docs/page-pipeline-ja.md): 3 = wide images
    // sideways, 4 = every image ("全て横表示"; "横表示（全ページ）" does not
    // fit the tile). Older values stay as they were.
    {"見開き分割", 5, 0, true, false, {"なし", "右から", "左から", "横表示", "全て横表示"}},
};

uint8_t s_global[kFieldCount];
uint8_t s_override[kFieldCount];
uint16_t s_override_mask = 0; // 0 (no own settings) or kAllFields
constexpr uint16_t kAllFields = static_cast<uint16_t>((1u << kFieldCount) - 1);
static_assert(kFieldCount <= 16, "the block's mask holds 16 fields");
bool s_global_ready = false;
bool s_loaded_older = false;

int Index(Field field) {
    return static_cast<int>(field);
}

bool Valid(Field field, uint8_t value) {
    const int i = Index(field);
    if (i < 0 || i >= kFieldCount) return false;
    return kFields[i].retired ? value == kFields[i].default_value : value < kFields[i].count;
}

void EnsureGlobal() {
    if (s_global_ready) return;
    for (int i = 0; i < kFieldCount; ++i) s_global[i] = kFields[i].default_value;
    s_global_ready = true;
}

// Values of the earlier format (file version 1, block 0x81) to this one;
// `present`: the fields `v` holds (bits by Field). Fields that take part in a
// conversion but are not present count as their earlier default (0).
// docs/settings-ja.md 3.6
void ConvertV1(uint8_t* v, uint16_t& present) {
    auto has = [&](Field f) { return ((present >> Index(f)) & 1) != 0; };
    auto value = [&](Field f) -> uint8_t { return has(f) ? v[Index(f)] : 0; };
    auto set = [&](Field f, uint8_t x) {
        v[Index(f)] = x;
        present = static_cast<uint16_t>(present | (1u << Index(f)));
    };
    // ページ送り GC16 was GC16 on every page.
    if (has(Field::PageRefresh) && v[Index(Field::PageRefresh)] == 0) set(Field::CleanEvery, 0);
    // 縮小 was 0 = area (one core), 1 = Lanczos, 2 = area on both cores, 3 = PPA.
    if (has(Field::ImageResize)) {
        static constexpr uint8_t kResize[] = {0, 2, 0, 1};
        const uint8_t r = v[Index(Field::ImageResize)];
        if (r < 4) v[Index(Field::ImageResize)] = kResize[r];
    }
    // コントラスト (used only without 自動レベル) as 自動レベル and
    // 全体の濃さ with about the same midtone (docs/settings-ja.md 3.6).
    const uint8_t contrast = value(Field::ImageContrast);
    if (value(Field::ImageTone) == 0 && contrast >= 1 && contrast <= 6) {
        static constexpr uint8_t kTone[] = {0, 1, 2, 3, 5, 5, 5};
        static constexpr uint8_t kDarken[] = {0, 0, 0, 0, 0, 2, 3};
        set(Field::ImageTone, kTone[contrast]);
        const uint8_t darken = value(Field::ImageDarken);
        set(Field::ImageDarken, darken > kDarken[contrast] ? darken : kDarken[contrast]);
    }
    // 白の調整 and JPEG展開 are dropped; the retired fields take their value.
    for (int i = 0; i < kFieldCount; ++i) {
        if (kFields[i].retired && has(static_cast<Field>(i))) v[i] = kFields[i].default_value;
    }
}

} // namespace

bool IsRetired(Field field) {
    const int i = Index(field);
    return i >= 0 && i < kFieldCount && kFields[i].retired;
}

bool LoadedOlderFormat() {
    return s_loaded_older;
}

int ValueCount(Field field) {
    const int i = Index(field);
    return i >= 0 && i < kFieldCount ? kFields[i].count : 1;
}

bool IsImageField(Field field) {
    const int i = Index(field);
    return i >= 0 && i < kFieldCount && kFields[i].image;
}

const char* FieldLabel(Field field) {
    const int i = Index(field);
    return i >= 0 && i < kFieldCount ? kFields[i].label : "?";
}

const char* ValueLabel(Field field, uint8_t value) {
    const int i = Index(field);
    return i >= 0 && i < kFieldCount && value < kFields[i].count ? kFields[i].values[value] : "?";
}

uint8_t GlobalValue(Field field) {
    EnsureGlobal();
    const int i = Index(field);
    return i >= 0 && i < kFieldCount ? s_global[i] : 0;
}

bool IsOverridden(Field field) {
    const int i = Index(field);
    return i >= 0 && i < kFieldCount && ((s_override_mask >> i) & 1);
}

bool DiffersFromGlobal(Field field) {
    return IsOverridden(field) && s_override[Index(field)] != GlobalValue(field);
}

uint8_t Get(Field field) {
    return IsOverridden(field) ? s_override[Index(field)] : GlobalValue(field);
}

void SetGlobal(Field field, uint8_t value) {
    EnsureGlobal();
    if (Valid(field, value)) s_global[Index(field)] = value;
}

void ResetGlobal() {
    s_global_ready = false;
    EnsureGlobal();
}

bool HasOverrides() {
    return s_override_mask != 0;
}

void SetOverride(Field field, uint8_t value) {
    if (!Valid(field, value)) return;
    if (s_override_mask != kAllFields) {
        // The book's first own value: it takes every other field from the
        // common values as they are now.
        for (int i = 0; i < kFieldCount; ++i) {
            if (((s_override_mask >> i) & 1) == 0) s_override[i] = GlobalValue(static_cast<Field>(i));
        }
        s_override_mask = kAllFields;
    }
    s_override[Index(field)] = value;
}

void ApplyToGlobal() {
    for (int i = 0; i < kFieldCount; ++i) SetGlobal(static_cast<Field>(i), Get(static_cast<Field>(i)));
}

void ClearOverrides() {
    s_override_mask = 0;
    std::memset(s_override, 0, sizeof(s_override));
}

size_t WriteBlock(uint8_t* out) {
    out[0] = kBlockMagic;
    out[1] = static_cast<uint8_t>(s_override_mask & 0xFF);
    out[2] = static_cast<uint8_t>(s_override_mask >> 8);
    for (int i = 0; i < kFieldCount; ++i) out[3 + i] = s_override[i];
    return kBlockSize;
}

void ReadBlock(const uint8_t* in, size_t len) {
    ClearOverrides();
    if (in == nullptr || len < 3 || (in[0] != kBlockMagic && in[0] != kBlockMagicV1)) return;
    uint16_t mask = static_cast<uint16_t>(in[1] | (in[2] << 8));
    // Fields are only appended: a block from before a field was added is
    // shorter and keeps the fields it has.
    const int fields = len - 3 < static_cast<size_t>(kFieldCount) ? static_cast<int>(len - 3) : kFieldCount;
    mask = static_cast<uint16_t>(mask & ((1u << fields) - 1));
    uint8_t v[kFieldCount] = {};
    std::memcpy(v, in + 3, fields);
    if (in[0] == kBlockMagicV1) ConvertV1(v, mask);
    // Fields the block lacks (or holds a bad value for) take the common
    // values; older blocks had only the changed fields.
    uint16_t read = 0;
    for (int i = 0; i < kFieldCount; ++i) {
        if (((mask >> i) & 1) && Valid(static_cast<Field>(i), v[i])) {
            s_override[i] = v[i];
            read = static_cast<uint16_t>(read | (1u << i));
        }
    }
    if (read == 0) return;
    for (int i = 0; i < kFieldCount; ++i) {
        if (((read >> i) & 1) == 0) s_override[i] = GlobalValue(static_cast<Field>(i));
    }
    s_override_mask = kAllFields;
}

// What a version 1 file meant by a field it does not hold: the defaults of
// its time (every field 0 but ページ送り GL16, 残像の消去 10 pages, 波形
// 短め), whatever today's are.
static uint8_t V1Default(Field field) {
    switch (field) {
        case Field::PageRefresh: return 1;
        case Field::CleanEvery: return 2;
        case Field::Waveform: return 1;
        default: return 0;
    }
}

bool LoadGlobal(const char* path) {
    ResetGlobal();
    s_loaded_older = false;
    // SaveGlobal() removes the file and then renames its ".tmp" into place
    // (FAT does not rename over a file). Cut between the two, only the
    // finished ".tmp" is left: read that one and move it into place.
    char tmp[160];
    std::snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE* f = std::fopen(path, "rb");
    const bool from_tmp = f == nullptr;
    if (from_tmp) f = std::fopen(tmp, "rb");
    if (f == nullptr) return false;
    uint8_t data[6 + 64] = {};
    const size_t n = std::fread(data, 1, sizeof(data), f);
    std::fclose(f);
    if (n < 6 || std::memcmp(data, kFileMagic, 4) != 0 || (data[4] != kFileVersion && data[4] != 1)) return false;
    // Fields are only ever appended within a version; read what both know.
    const int count = data[5] < kFieldCount ? data[5] : kFieldCount;
    if (n < static_cast<size_t>(6 + count)) return false;
    if (data[4] == 1) {
        // Fields the file lacks count as the earlier defaults (自動レベル なし,
        // 縮小 on one core: 0 both) before the conversion.
        uint8_t v[kFieldCount];
        for (int i = 0; i < kFieldCount; ++i) v[i] = i < count ? data[6 + i] : V1Default(static_cast<Field>(i));
        uint16_t all = kAllFields;
        ConvertV1(v, all);
        for (int i = 0; i < kFieldCount; ++i) SetGlobal(static_cast<Field>(i), v[i]);
        s_loaded_older = true;
    } else {
        for (int i = 0; i < count; ++i) SetGlobal(static_cast<Field>(i), data[6 + i]);
    }
    if (from_tmp) std::rename(tmp, path); // read all the same when this fails
    return true;
}

bool SaveGlobal(const char* path) {
    EnsureGlobal();
    uint8_t data[6 + kFieldCount];
    std::memcpy(data, kFileMagic, 4);
    data[4] = kFileVersion;
    data[5] = kFieldCount;
    std::memcpy(data + 6, s_global, kFieldCount);
    // Write a temporary file and rename it, so a power cut keeps the old one.
    char tmp[160];
    std::snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE* f = std::fopen(tmp, "wb");
    if (f == nullptr) return false;
    const bool written = std::fwrite(data, 1, sizeof(data), f) == sizeof(data);
    const bool closed = std::fclose(f) == 0;
    if (!written || !closed) {
        std::remove(tmp);
        return false;
    }
    std::remove(path);
    return std::rename(tmp, path) == 0;
}

} // namespace reading_settings
