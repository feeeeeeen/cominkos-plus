/**
 * @file font_catalog.h
 * @brief The book fonts on the card (/fonts/), grouped by family.
 *
 * The card holds every weight of a family side by side, named
 * "<family>-<Weight>.ttf" (Noto: Thin, ExtraLight, Light, Regular, Medium,
 * SemiBold, Bold, ExtraBold, Black) or "<family>_<Th|Rg|Bd|Eb>.ttf"
 * (LINE Seed JP). Other names are a family of their own (regular weight).
 * Variable fonts ("...-VariableFont_wght.ttf") are left out (their default
 * weight is the thinnest; docs/epub-ja.md).
 *
 * The text setting 太さ picks Light / Regular / Medium (細め / 標準 / 太め)
 * of a family; bold text uses its Bold.
 */
#pragma once

#include <string>
#include <vector>

namespace text_font {

enum class Weight : int { Thin, ExtraLight, Light, Regular, Medium, SemiBold, Bold, ExtraBold, Black, Count };
constexpr int kWeightCount = static_cast<int>(Weight::Count);

struct FontFamily {
    std::string name;   // from the file names ("NotoSansJP", "LINESeedJP_A_TTF")
    std::string label;  // shown ("Noto Sans JP", "LINE Seed JP")
    std::string files[kWeightCount];  // file names in the folder ("" when absent)

    bool Has(Weight w) const { return !files[static_cast<int>(w)].empty(); }
    const std::string& File(Weight w) const { return files[static_cast<int>(w)]; }
};

/** @brief Families from the file names of a folder (any order; sorted by label in the result). */
std::vector<FontFamily> GroupFonts(const std::vector<std::string>& file_names);

/** @brief The family named `name`, or nullptr. */
const FontFamily* FindFamily(const std::vector<FontFamily>& families, const std::string& name);

/**
 * @brief The files for the text setting 太さ (0 細め, 1 標準, 2 太め): the
 *        regular file (that weight, else Regular, else any) and the bold
 *        file (Bold, else SemiBold or ExtraBold; "" without one).
 */
void PickFiles(const FontFamily& family, int weight_setting, std::string* regular, std::string* bold);

/** @brief Whether the family has the file the 太さ value asks for (the panel offers only those). */
bool HasWeightSetting(const FontFamily& family, int weight_setting);

}  // namespace text_font
