#include "css.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>

#include "book.h"

namespace epub {

namespace {

bool IsSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

std::string Trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && IsSpace(s[a])) ++a;
    while (b > a && IsSpace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

std::string Lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::vector<std::string> SplitSpaces(const std::string& s) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && IsSpace(s[i])) ++i;
        size_t j = i;
        while (j < s.size() && !IsSpace(s[j])) ++j;
        if (j > i) out.push_back(s.substr(i, j - i));
        i = j;
    }
    return out;
}

std::string StripComments(const std::string& css) {
    std::string out;
    out.reserve(css.size());
    for (size_t i = 0; i < css.size(); ++i) {
        if (css[i] == '/' && i + 1 < css.size() && css[i + 1] == '*') {
            const size_t end = css.find("*/", i + 2);
            if (end == std::string::npos) break;
            i = end + 1;
            out.push_back(' ');
            continue;
        }
        out.push_back(css[i]);
    }
    return out;
}

// "1.5em", "-2em", "120%", "0", "12px", "10pt" -> hundredths and unit.
bool ParseLength(const std::string& v, CssLength* out) {
    const char* s = v.c_str();
    bool neg = false;
    if (*s == '-' || *s == '+') neg = (*s++ == '-');
    if (!std::isdigit(static_cast<unsigned char>(*s)) && *s != '.') return false;
    int64_t whole = 0;
    while (std::isdigit(static_cast<unsigned char>(*s))) whole = whole * 10 + (*s++ - '0');
    int frac = 0, digits = 0;
    if (*s == '.') {
        ++s;
        while (std::isdigit(static_cast<unsigned char>(*s))) {
            if (digits < 2) frac = frac * 10 + (*s - '0');
            ++digits;
            ++s;
        }
    }
    if (digits == 1) frac *= 10;
    int32_t h = static_cast<int32_t>(std::min<int64_t>(whole, 100000) * 100 + frac);
    if (neg) h = -h;
    const std::string unit = Lower(s);
    CssLength len;
    len.hundredths = h;
    if (unit.empty() || unit == "px") len.unit = CssUnit::Px;
    else if (unit == "em") len.unit = CssUnit::Em;
    else if (unit == "rem") len.unit = CssUnit::Rem;
    else if (unit == "pt") len.unit = CssUnit::Pt;
    else if (unit == "%") len.unit = CssUnit::Percent;
    else if (unit == "ex") { len.unit = CssUnit::Em; len.hundredths /= 2; }
    else return false;
    if (unit.empty() && h != 0) return false;  // a bare number other than 0
    *out = len;
    return true;
}

bool ParseFontSize(const std::string& v, CssLength* out) {
    static const struct { const char* name; int percent; } kKeywords[] = {
        {"xx-small", 60}, {"x-small", 75}, {"small", 89}, {"medium", 100}, {"large", 120},
        {"x-large", 150}, {"xx-large", 200}, {"smaller", 83}, {"larger", 120},
    };
    for (const auto& k : kKeywords) {
        if (v == k.name) {
            out->hundredths = k.percent * 100;
            out->unit = CssUnit::Percent;
            return true;
        }
    }
    return ParseLength(v, out);
}

void SetBox(CssStyle& st, uint32_t first_bit, CssLength* box, const std::vector<std::string>& values) {
    CssLength l[4];
    const size_t n = std::min<size_t>(values.size(), 4);
    for (size_t i = 0; i < n; ++i) {
        if (!ParseLength(values[i], &l[i])) {
            if (values[i] == "auto") l[i] = CssLength{};
            else return;
        }
    }
    CssLength t, r, b, lft;
    if (n == 1) t = r = b = lft = l[0];
    else if (n == 2) { t = b = l[0]; r = lft = l[1]; }
    else if (n == 3) { t = l[0]; r = lft = l[1]; b = l[2]; }
    else if (n == 4) { t = l[0]; r = l[1]; b = l[2]; lft = l[3]; }
    else return;
    box[0] = t; box[1] = r; box[2] = b; box[3] = lft;
    st.set |= first_bit * 15;  // the four consecutive bits
}

void SetSide(CssStyle& st, uint32_t first_bit, CssLength* box, int side, const std::string& value) {
    CssLength l;
    if (!ParseLength(value, &l)) {
        if (value != "auto") return;
    }
    box[side] = l;
    st.set |= first_bit << side;
}

void ParseDeclaration(const std::string& name, std::string value, CssStyle& st) {
    const size_t imp = value.find("!important");
    if (imp != std::string::npos) value = Trim(value.substr(0, imp));
    value = Lower(value);
    if (name == "text-align") {
        if (value == "center") st.align = CssAlign::Center;
        else if (value == "right" || value == "end") st.align = CssAlign::End;
        else if (value == "justify") st.align = CssAlign::Justify;
        else if (value == "left" || value == "start") st.align = CssAlign::Start;
        else return;
        st.set |= CssStyle::kAlign;
    } else if (name == "font-weight") {
        const int n = std::atoi(value.c_str());
        st.bold = value == "bold" || value == "bolder" || n >= 600;
        st.set |= CssStyle::kBold;
    } else if (name == "font-style") {
        st.italic = value == "italic" || value == "oblique";
        st.set |= CssStyle::kItalic;
    } else if (name == "display") {
        st.display_none = value == "none";
        st.set |= CssStyle::kDisplayNone;
    } else if (name == "writing-mode" || name == "-epub-writing-mode" || name == "-webkit-writing-mode") {
        if (value == "vertical-rl" || value == "tb-rl" || value == "tb") st.writing = CssWriting::VerticalRl;
        else if (value == "vertical-lr") st.writing = CssWriting::VerticalLr;
        else if (value == "horizontal-tb" || value == "lr-tb" || value == "lr") st.writing = CssWriting::HorizontalTb;
        else return;
        st.set |= CssStyle::kWriting;
    } else if (name == "text-combine-upright" || name == "-webkit-text-combine-upright" ||
               name == "-epub-text-combine" || name == "-webkit-text-combine" || name == "-ms-text-combine-horizontal") {
        st.combine_upright = value != "none";
        st.set |= CssStyle::kCombine;
    } else if (name == "text-emphasis-style" || name == "-epub-text-emphasis-style" ||
               name == "-webkit-text-emphasis-style" || name == "text-emphasis") {
        // "filled sesame", "open dot", "circle", "'x'" (a string: a dot) ...;
        // a color alone ("text-emphasis: red") sets no shape.
        if (value == "none") st.emphasis = CssEmphasis::None;
        else if (value.find("sesame") != std::string::npos) st.emphasis = CssEmphasis::Sesame;
        else if (value.find("dot") != std::string::npos || value.find("circle") != std::string::npos ||
                 value.find("triangle") != std::string::npos || value[0] == '\'' || value[0] == '"')
            st.emphasis = CssEmphasis::Dot;
        else if (value.find("filled") != std::string::npos || value.find("open") != std::string::npos)
            st.emphasis = CssEmphasis::Sesame;  // the shape left out: sesame in vertical Japanese text
        else return;
        st.set |= CssStyle::kEmphasis;
    } else if (name == "vertical-align") {
        // Only these two: "top", "bottom" and the like are kept on the baseline
        // (Aozora Bunko's sideways spans have "bottom").
        if (value == "super") st.script = CssScript::Super;
        else if (value == "sub") st.script = CssScript::Sub;
        else st.script = CssScript::Normal;
        st.set |= CssStyle::kVerticalAlign;
    } else if (name == "width") {
        if (ParseLength(value, &st.width)) st.set |= CssStyle::kWidth;
    } else if (name == "height") {
        if (ParseLength(value, &st.height)) st.set |= CssStyle::kHeight;
    } else if (name == "text-indent") {
        if (ParseLength(value, &st.indent)) st.set |= CssStyle::kIndent;
    } else if (name == "font-size") {
        if (ParseFontSize(value, &st.font_size)) st.set |= CssStyle::kFontSize;
    } else if (name == "margin") {
        SetBox(st, CssStyle::kMarginTop, st.margin, SplitSpaces(value));
    } else if (name == "padding") {
        SetBox(st, CssStyle::kPaddingTop, st.padding, SplitSpaces(value));
    } else {
        static const char* kSides[] = {"top", "right", "bottom", "left"};
        for (int i = 0; i < 4; ++i) {
            if (name == std::string("margin-") + kSides[i]) SetSide(st, CssStyle::kMarginTop, st.margin, i, value);
            if (name == std::string("padding-") + kSides[i]) SetSide(st, CssStyle::kPaddingTop, st.padding, i, value);
        }
    }
}

// The path of `href` (a url(...) or a quoted string) relative to `base`.
std::string ImportTarget(std::string arg) {
    arg = Trim(arg);
    if (arg.compare(0, 4, "url(") == 0) {
        const size_t end = arg.find(')');
        arg = Trim(arg.substr(4, end == std::string::npos ? std::string::npos : end - 4));
    } else {
        const size_t sp = arg.find_first_of(" \t");
        if (sp != std::string::npos && arg[0] != '"' && arg[0] != '\'') arg = arg.substr(0, sp);
    }
    if (!arg.empty() && (arg[0] == '"' || arg[0] == '\'')) {
        const char q = arg[0];
        const size_t end = arg.find(q, 1);
        arg = arg.substr(1, end == std::string::npos ? std::string::npos : end - 1);
    }
    return arg;
}

size_t SkipBlock(const std::string& s, size_t open) {
    int depth = 0;
    for (size_t i = open; i < s.size(); ++i) {
        if (s[i] == '{') ++depth;
        else if (s[i] == '}' && --depth == 0) return i + 1;
    }
    return s.size();
}

}  // namespace

int CssLength::ToPx(int em_px, int percent_base) const {
    switch (unit) {
        case CssUnit::Em:
        case CssUnit::Rem:
            return static_cast<int>((static_cast<int64_t>(hundredths) * em_px + (hundredths >= 0 ? 50 : -50)) / 100);
        case CssUnit::Pt:
            return static_cast<int>(static_cast<int64_t>(hundredths) * 4 / 300);
        case CssUnit::Percent:
            return static_cast<int>(static_cast<int64_t>(hundredths) * percent_base / 10000);
        default:
            return hundredths / 100;
    }
}

void CssStyle::ApplyOver(const CssStyle& o) {
    if (o.Has(kAlign)) align = o.align;
    if (o.Has(kBold)) bold = o.bold;
    if (o.Has(kItalic)) italic = o.italic;
    if (o.Has(kDisplayNone)) display_none = o.display_none;
    if (o.Has(kWriting)) writing = o.writing;
    if (o.Has(kCombine)) combine_upright = o.combine_upright;
    if (o.Has(kEmphasis)) emphasis = o.emphasis;
    if (o.Has(kVerticalAlign)) script = o.script;
    if (o.Has(kWidth)) width = o.width;
    if (o.Has(kHeight)) height = o.height;
    if (o.Has(kIndent)) indent = o.indent;
    if (o.Has(kFontSize)) font_size = o.font_size;
    for (int i = 0; i < 4; ++i) {
        if (o.Has(kMarginTop << i)) margin[i] = o.margin[i];
        if (o.Has(kPaddingTop << i)) padding[i] = o.padding[i];
    }
    set |= o.set;
}

CssStyle CssSheet::ParseDeclarations(const std::string& decls) {
    CssStyle st;
    size_t i = 0;
    while (i < decls.size()) {
        size_t end = decls.find(';', i);
        if (end == std::string::npos) end = decls.size();
        const std::string d = decls.substr(i, end - i);
        const size_t colon = d.find(':');
        if (colon != std::string::npos) {
            ParseDeclaration(Lower(Trim(d.substr(0, colon))), Trim(d.substr(colon + 1)), st);
        }
        i = end + 1;
    }
    return st;
}

void CssSheet::Parse(const std::string& css, const std::string& path, const Loader& loader) {
    ParseInto(css, path, loader, 0);
}

void CssSheet::ParseInto(const std::string& raw, const std::string& path, const Loader& loader, int depth) {
    const std::string css = StripComments(raw);
    size_t i = 0;
    while (i < css.size()) {
        while (i < css.size() && IsSpace(css[i])) ++i;
        if (i >= css.size()) break;
        if (css[i] == '@') {
            size_t j = i + 1;
            while (j < css.size() && (std::isalnum(static_cast<unsigned char>(css[j])) || css[j] == '-')) ++j;
            const std::string kw = Lower(css.substr(i + 1, j - i - 1));
            const size_t semi = css.find(';', j);
            const size_t brace = css.find('{', j);
            if (semi != std::string::npos && (brace == std::string::npos || semi < brace)) {
                if (kw == "import" && loader && depth < 4) {
                    const std::string target = ResolvePath(path, ImportTarget(css.substr(j, semi - j)));
                    std::string sub;
                    if (loader(target, &sub)) ParseInto(sub, target, loader, depth + 1);
                }
                i = semi + 1;
            } else if (brace != std::string::npos) {
                i = SkipBlock(css, brace);  // @media, @font-face, @page ...: left out
            } else {
                break;
            }
            continue;
        }
        const size_t open = css.find('{', i);
        if (open == std::string::npos) break;
        const size_t close = css.find('}', open);
        if (close == std::string::npos) break;
        // The declarations and the selectors are kept as text (Rule, Block).
        Block b;
        b.offset = static_cast<uint32_t>(text_.size());
        b.length = static_cast<uint32_t>(close - open - 1);
        text_.append(css, open + 1, close - open - 1);
        const int block = static_cast<int>(blocks_.size());
        blocks_.push_back(b);
        size_t s = i;
        while (s < open) {
            size_t comma = css.find(',', s);
            if (comma == std::string::npos || comma > open) comma = open;
            size_t from = s, to = comma;
            while (from < to && IsSpace(css[from])) ++from;
            while (to > from && IsSpace(css[to - 1])) --to;
            AddRule(css.data() + from, to - from, block);
            s = comma + 1;
        }
        i = close + 1;
    }
}

const CssStyle& CssSheet::BlockStyle(int block) const {
    Block& b = blocks_[block];
    if (b.style < 0) {
        b.style = static_cast<int>(styles_.size());
        styles_.push_back(ParseDeclarations(text_.substr(b.offset, b.length)));
    }
    return styles_[b.style];
}

void CssSheet::AddRule(const char* s, size_t n, int block) {
    if (n == 0) return;
    for (size_t i = 0; i < n; ++i) {
        const char c = s[i];
        if (c == ':' || c == '[' || c == '+' || c == '~') return;  // not supported
    }
    // The index key from the last compound alone: its first class, else its tag, else "*".
    size_t last = n;
    while (last > 0 && !IsSpace(s[last - 1]) && s[last - 1] != '>') --last;
    if (last == n) return;
    Key key;
    key.rule = static_cast<int>(rules_.size());
    size_t k = last;
    while (k < n && s[k] != '.' && s[k] != '#') ++k;
    size_t dot = k;
    while (dot < n && s[dot] != '.') ++dot;
    if (dot < n) {
        size_t e = dot + 1;
        while (e < n && s[e] != '.' && s[e] != '#') ++e;
        key.key.assign(s + dot, e - dot);  // ".name"
    } else {
        size_t from = last;
        for (size_t t = last; t < k; ++t) {
            if (s[t] == '|') from = t + 1;  // a namespace prefix
        }
        if (k > from && !(k - from == 1 && s[from] == '*')) {
            key.key.assign(s + from, k - from);
            for (char& ch : key.key) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        } else {
            key.key = "*";
        }
    }
    Rule rule;
    rule.selector = static_cast<uint32_t>(text_.size());
    rule.selector_len = static_cast<uint32_t>(n);
    rule.block = block;
    text_.append(s, n);
    index_.push_back(std::move(key));
    sorted_ = false;
    rules_.push_back(rule);
}

const CssSheet::Parsed& CssSheet::ParsedRule(const Rule& r) const {
    if (r.parsed >= 0) return parsed_[r.parsed];
    Parsed out;
    const char* const s = text_.data() + r.selector;
    const size_t n = r.selector_len;
    size_t i = 0;
    while (i < n) {
        while (i < n && (IsSpace(s[i]) || s[i] == '>')) ++i;  // ">" read as a descendant
        if (i >= n) break;
        size_t end = i;
        while (end < n && !IsSpace(s[end]) && s[end] != '>') ++end;
        Compound c;
        size_t k = i;
        while (k < end && s[k] != '.' && s[k] != '#') ++k;
        size_t tag_from = i;
        for (size_t t = i; t < k; ++t) {
            if (s[t] == '|') tag_from = t + 1;
        }
        if (!(k - tag_from == 1 && s[tag_from] == '*')) {
            c.tag.assign(s + tag_from, k - tag_from);
            for (char& ch : c.tag) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        }
        while (k < end) {
            const char kind = s[k++];
            size_t e = k;
            while (e < end && s[e] != '.' && s[e] != '#') ++e;
            if (kind == '.') c.classes.emplace_back(s + k, e - k);
            else c.id.assign(s + k, e - k);
            k = e;
        }
        out.specificity += (c.id.empty() ? 0 : 100) + static_cast<int>(c.classes.size()) * 10 + (c.tag.empty() ? 0 : 1);
        out.parts.push_back(std::move(c));
        i = end;
    }
    r.parsed = static_cast<int>(parsed_.size());
    parsed_.push_back(std::move(out));
    return parsed_[r.parsed];
}

bool CssSheet::MatchCompound(const Compound& c, const CssElement& e) {
    if (!c.tag.empty() && c.tag != e.tag) return false;
    if (!c.id.empty() && c.id != e.id) return false;
    for (const std::string& cl : c.classes) {
        if (std::find(e.classes.begin(), e.classes.end(), cl) == e.classes.end()) return false;
    }
    return true;
}

bool CssSheet::Matches(const Parsed& r, const std::vector<const CssElement*>& chain) const {
    if (r.parts.empty() || !MatchCompound(r.parts.back(), *chain.back())) return false;
    // The other compounds against the ancestors, nearest first (greedy).
    int a = static_cast<int>(chain.size()) - 2;
    for (int p = static_cast<int>(r.parts.size()) - 2; p >= 0; --p) {
        while (a >= 0 && !MatchCompound(r.parts[p], *chain[a])) --a;
        if (a < 0) return false;
        --a;
    }
    return true;
}

void CssSheet::SortIndex() const {
    if (sorted_) return;
    std::stable_sort(index_.begin(), index_.end(), [](const Key& a, const Key& b) { return a.key < b.key; });
    index_.shrink_to_fit();
    sorted_ = true;
}

CssStyle CssSheet::Resolve(const std::vector<const CssElement*>& chain) const {
    CssStyle out;
    if (chain.empty() || rules_.empty()) return out;
    SortIndex();
    const CssElement& e = *chain.back();
    // Reserved past 16 bytes: the device's malloc keeps smaller blocks in internal RAM.
    std::vector<int> candidates;
    candidates.reserve(32);
    auto add = [&](const std::string& key) {
        auto it = std::lower_bound(index_.begin(), index_.end(), key,
                                   [](const Key& k, const std::string& v) { return k.key < v; });
        for (; it != index_.end() && it->key == key; ++it) candidates.push_back(it->rule);
    };
    add(e.tag);
    for (const std::string& cl : e.classes) add("." + cl);
    add("*");
    std::sort(candidates.begin(), candidates.end());
    candidates.erase(std::unique(candidates.begin(), candidates.end()), candidates.end());
    struct Hit {
        int specificity;
        int order;
        int block;
    };
    std::vector<Hit> matched;
    matched.reserve(16);
    for (const int idx : candidates) {
        const Parsed& p = ParsedRule(rules_[idx]);
        if (Matches(p, chain)) matched.push_back({p.specificity, idx, rules_[idx].block});
    }
    std::stable_sort(matched.begin(), matched.end(), [](const Hit& a, const Hit& b) {
        return a.specificity != b.specificity ? a.specificity < b.specificity : a.order < b.order;
    });
    for (const Hit& h : matched) out.ApplyOver(BlockStyle(h.block));
    return out;
}

}  // namespace epub
