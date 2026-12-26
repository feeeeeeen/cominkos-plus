#include "font_catalog.h"

#include <algorithm>
#include <cctype>
#include <cstring>

namespace text_font {

namespace {

struct Suffix {
    const char* text;
    Weight weight;
};

// Longest first where one ends another ("ExtraBold" before "Bold").
constexpr Suffix kDashed[] = {
    {"-ExtraLight", Weight::ExtraLight}, {"-ExtraBold", Weight::ExtraBold}, {"-SemiBold", Weight::SemiBold},
    {"-Regular", Weight::Regular},       {"-Medium", Weight::Medium},       {"-Light", Weight::Light},
    {"-Black", Weight::Black},           {"-Thin", Weight::Thin},           {"-Bold", Weight::Bold},
};
constexpr Suffix kShort[] = {
    {"_Th", Weight::Thin}, {"_Rg", Weight::Regular}, {"_Bd", Weight::Bold}, {"_Eb", Weight::ExtraBold},
};

struct Known {
    const char* name;
    const char* label;
};
constexpr Known kLabels[] = {
    {"NotoSansJP", "Noto Sans JP"},
    {"NotoSerifJP", "Noto Serif JP"},
    {"LINESeedJP_A_TTF", "LINE Seed JP"},
    {"BIZUDGothic", "BIZ UDゴシック"},
    {"BIZUDMincho", "BIZ UD明朝"},
};

bool EndsWithNoCase(const std::string& s, const char* tail) {
    const size_t n = std::strlen(tail);
    if (s.size() < n) return false;
    for (size_t i = 0; i < n; ++i) {
        if (std::tolower(static_cast<unsigned char>(s[s.size() - n + i])) !=
            std::tolower(static_cast<unsigned char>(tail[i]))) {
            return false;
        }
    }
    return true;
}

bool EndsWith(const std::string& s, const char* tail) {
    const size_t n = std::strlen(tail);
    return s.size() >= n && s.compare(s.size() - n, n, tail) == 0;
}

}  // namespace

std::vector<FontFamily> GroupFonts(const std::vector<std::string>& file_names) {
    std::vector<FontFamily> out;
    for (const std::string& file : file_names) {
        if (file.empty() || file[0] == '.') continue;
        if (!EndsWithNoCase(file, ".ttf") && !EndsWithNoCase(file, ".otf")) continue;
        std::string stem = file.substr(0, file.size() - 4);
        if (stem.find("VariableFont") != std::string::npos) continue;
        Weight weight = Weight::Regular;
        bool found = false;
        for (const Suffix& s : kDashed) {
            if (EndsWith(stem, s.text)) {
                stem.resize(stem.size() - std::strlen(s.text));
                weight = s.weight;
                found = true;
                break;
            }
        }
        if (!found) {
            for (const Suffix& s : kShort) {
                if (EndsWith(stem, s.text)) {
                    stem.resize(stem.size() - std::strlen(s.text));
                    weight = s.weight;
                    break;
                }
            }
        }
        if (stem.empty()) continue;
        auto it = std::find_if(out.begin(), out.end(), [&](const FontFamily& f) { return f.name == stem; });
        if (it == out.end()) {
            FontFamily f;
            f.name = stem;
            f.label = stem;
            for (const Known& k : kLabels) {
                if (stem == k.name) f.label = k.label;
            }
            out.push_back(f);
            it = out.end() - 1;
        }
        std::string& slot = it->files[static_cast<int>(weight)];
        if (slot.empty() || file < slot) slot = file;  // the same weight twice: the first name
    }
    std::sort(out.begin(), out.end(), [](const FontFamily& a, const FontFamily& b) { return a.label < b.label; });
    return out;
}

const FontFamily* FindFamily(const std::vector<FontFamily>& families, const std::string& name) {
    for (const FontFamily& f : families) {
        if (f.name == name) return &f;
    }
    return nullptr;
}

namespace {

Weight WeightOfSetting(int weight_setting) {
    return weight_setting <= 0 ? Weight::Light : weight_setting >= 2 ? Weight::Medium : Weight::Regular;
}

}  // namespace

bool HasWeightSetting(const FontFamily& family, int weight_setting) {
    return family.Has(WeightOfSetting(weight_setting));
}

void PickFiles(const FontFamily& family, int weight_setting, std::string* regular, std::string* bold) {
    const Weight want = WeightOfSetting(weight_setting);
    regular->clear();
    if (family.Has(want)) {
        *regular = family.File(want);
    } else if (family.Has(Weight::Regular)) {
        *regular = family.File(Weight::Regular);
    } else {
        // The weight nearest to Regular.
        static const Weight kOrder[] = {Weight::Medium, Weight::Light, Weight::SemiBold, Weight::ExtraLight,
                                        Weight::Bold,   Weight::Thin,  Weight::ExtraBold, Weight::Black};
        for (Weight w : kOrder) {
            if (family.Has(w)) {
                *regular = family.File(w);
                break;
            }
        }
    }
    bold->clear();
    static const Weight kBold[] = {Weight::Bold, Weight::SemiBold, Weight::ExtraBold, Weight::Black};
    for (Weight w : kBold) {
        if (family.Has(w) && family.File(w) != *regular) {
            *bold = family.File(w);
            break;
        }
    }
}

}  // namespace text_font
