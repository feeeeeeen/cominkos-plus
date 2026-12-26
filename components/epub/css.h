/*
 * A small CSS reader for EPUB style sheets: what the layout uses (text-align,
 * text-indent, margins and paddings, font-weight, font-size, display:none,
 * writing-mode, text-combine-upright, text-emphasis, vertical-align, width and
 * height).
 *
 * Modelled on crosspoint-jp's CssParser (lib/Epub/Epub/css/, e38baec; MIT,
 * LICENSE-crosspoint-jp) and rewritten: lengths are integers (hundredths),
 * descendant selectors (".vrtl div.pt3") are matched against the element's
 * ancestors (crosspoint-jp keeps only "tag", ".class" and "tag.class"),
 * @import is followed, there is no cache file. Selectors with pseudo-classes,
 * attributes or sibling combinators are left out; ">" is read as a
 * descendant.
 */
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace epub {

enum class CssUnit : uint8_t { Px, Em, Rem, Pt, Percent };

/** @brief A length as hundredths of its unit (1.5em = {150, Em}). */
struct CssLength {
    int32_t hundredths = 0;
    CssUnit unit = CssUnit::Px;
    /** @brief Pixels; em and rem against `em_px`, percent against `percent_base`. */
    int ToPx(int em_px, int percent_base) const;
};

enum class CssAlign : uint8_t { Start, Center, End, Justify };
enum class CssWriting : uint8_t { HorizontalTb, VerticalRl, VerticalLr };
/** @brief text-emphasis-style read as two shapes (open ones drawn as the filled ones). */
enum class CssEmphasis : uint8_t { None, Sesame, Dot };
/** @brief vertical-align: only super and sub matter (the rest is the baseline). */
enum class CssScript : uint8_t { Normal, Super, Sub };

struct CssStyle {
    enum Bit : uint32_t {
        kAlign = 1u << 0,
        kBold = 1u << 1,
        kItalic = 1u << 2,
        kDisplayNone = 1u << 3,
        kWriting = 1u << 4,
        kCombine = 1u << 5,
        kIndent = 1u << 6,
        kFontSize = 1u << 7,
        kEmphasis = 1u << 8,
        kMarginTop = 1u << 9,  // then right, bottom, left
        kPaddingTop = 1u << 13,  // then right, bottom, left
        kVerticalAlign = 1u << 17,
        kWidth = 1u << 18,
        kHeight = 1u << 19,
    };
    uint32_t set = 0;
    CssAlign align = CssAlign::Start;
    bool bold = false;
    bool italic = false;
    bool display_none = false;
    CssWriting writing = CssWriting::HorizontalTb;
    bool combine_upright = false;
    CssEmphasis emphasis = CssEmphasis::None;
    CssScript script = CssScript::Normal;
    CssLength indent;
    CssLength font_size;
    CssLength margin[4];   // top, right, bottom, left
    CssLength padding[4];
    CssLength width;   // "auto" is not set
    CssLength height;

    bool Has(uint32_t bit) const { return (set & bit) != 0; }
    /** @brief Take every property `o` sets. */
    void ApplyOver(const CssStyle& o);
};

/** @brief The element a rule is matched against. */
struct CssElement {
    std::string tag;                   // lower case, without a namespace prefix
    std::vector<std::string> classes;
    std::string id;
};

class CssSheet {
public:
    /** @brief Reads a file of the book (path as in the ZIP); false when there is none. */
    using Loader = std::function<bool(const std::string& path, std::string* out)>;

    /** @brief Add the rules of a style sheet; `path` is its own path (for @import). */
    void Parse(const std::string& css, const std::string& path, const Loader& loader);
    /** @brief A style="" attribute. */
    static CssStyle ParseDeclarations(const std::string& decls);

    /**
     * @brief The cascaded style of `chain.back()`, the others its ancestors
     *        (outermost first). Rules in order of specificity, then of source.
     */
    CssStyle Resolve(const std::vector<const CssElement*>& chain) const;

    size_t RuleCount() const { return rules_.size(); }

private:
    struct Compound {
        std::string tag;  // empty: any
        std::vector<std::string> classes;
        std::string id;
    };
    // A rule: its selector and its declarations kept as text, read the
    // first time the rule is a candidate (a book's style sheets have
    // thousands of rules, few of them used: reading them all took 0.8 s on
    // the device).
    struct Rule {
        uint32_t selector = 0;  // in text_
        uint32_t selector_len = 0;
        int block = 0;          // its declarations (blocks_)
        mutable int parsed = -1;  // in parsed_, once read
    };
    struct Parsed {
        std::vector<Compound> parts;  // outermost first; the last is the element
        int specificity = 0;
    };
    // A rule set's declarations, read at the first match.
    struct Block {
        uint32_t offset = 0;  // in text_
        uint32_t length = 0;
        int style = -1;       // in styles_, once read
    };

    void ParseInto(const std::string& css, const std::string& path, const Loader& loader, int depth);
    void AddRule(const char* selector, size_t len, int block);
    const CssStyle& BlockStyle(int block) const;
    const Parsed& ParsedRule(const Rule& r) const;
    static bool MatchCompound(const Compound& c, const CssElement& e);
    bool Matches(const Parsed& r, const std::vector<const CssElement*>& chain) const;

    // Rules by their last compound's first class (".name"), else its tag, else
    // "*": one block, sorted when first needed. (A vector per key took 4-16
    // byte blocks: internal RAM on the device, thousands of them for a
    // 165 KB style sheet.)
    struct Key {
        std::string key;
        int rule = 0;
    };
    void SortIndex() const;
    std::vector<Rule> rules_;
    std::string text_;  // the sheets without comments, one after another
    mutable std::vector<Block> blocks_;
    mutable std::vector<Parsed> parsed_;
    mutable std::vector<CssStyle> styles_;
    mutable std::vector<Key> index_;
    mutable bool sorted_ = true;
};

}  // namespace epub
