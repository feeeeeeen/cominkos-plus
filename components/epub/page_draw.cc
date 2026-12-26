#include "page_draw.h"

#include <algorithm>

#include "utf8.h"
#include "vertical_text.h"

namespace epub {

namespace {

struct Ctx {
    Frame& frame;
    FontProvider& fonts;
    const DrawOptions& opt;
    DrawStats* stats;
};

TextFont* FontOf(FontProvider& fonts, int em, bool bold) {
    TextFont* f = fonts.Get(em, bold);
    if (!f && bold) f = fonts.Get(em, false);
    return f;
}

void Blit(Frame& frame, const GlyphImage& g, int x, int y, const uint8_t* lut) {
    for (int gy = 0; gy < g.height; ++gy) {
        const uint8_t* row = g.coverage + gy * g.pitch;
        for (int gx = 0; gx < g.width; ++gx) {
            if (row[gx]) frame.BlendInk(x + gx, y + gy, lut ? lut[row[gx]] : row[gx]);
        }
    }
}

// The glyph as placed in an em box at (box_x, box_y) (pen at box_x + dx,
// baseline at box_y + em_top), turned 90 degrees clockwise about the box centre.
void BlitRotatedInBox(Frame& frame, const GlyphImage& g, int box_x, int box_y, int em, int em_top, int dx,
                      const uint8_t* lut) {
    for (int gy = 0; gy < g.height; ++gy) {
        const uint8_t* row = g.coverage + gy * g.pitch;
        const int by = em_top - g.top + gy;
        for (int gx = 0; gx < g.width; ++gx) {
            if (!row[gx]) continue;
            const int bx = dx + g.left + gx;
            frame.BlendInk(box_x + em - 1 - by, box_y + bx, lut ? lut[row[gx]] : row[gx]);
        }
    }
}

void Tofu(Frame& frame, int x, int y, int em) {
    const int inset = em / 8;
    const int w = em - 2 * inset;
    const int t = std::max(1, em / 24);
    if (w <= 2 * t) return;
    frame.FillRect(x + inset, y + inset, w, t, 0);
    frame.FillRect(x + inset, y + inset + w - t, w, t, 0);
    frame.FillRect(x + inset, y + inset, t, w, 0);
    frame.FillRect(x + inset + w - t, y + inset, t, w, 0);
}

// One upright character in the em box at (x, y).
void DrawUpright(Ctx& c, TextFont& f, uint32_t cp, int x, int y) {
    const int em = f.Em();
    const int em_top = f.EmBoxTop();
    const uint32_t g = f.GlyphIndex(cp);
    if (c.stats) ++c.stats->glyphs;
    if (g == 0) {
        if (c.stats) ++c.stats->missing;
        if (c.opt.tofu && cp != 0x3000) Tofu(c.frame, x, y, em);
        return;
    }
    // 'vrt2' also maps Latin letters and digits to turned forms; full-width
    // ones stay upright in Japanese vertical text, so never for them.
    const bool fullwidth_alnum = (cp >= 0xFF10 && cp <= 0xFF19) || (cp >= 0xFF21 && cp <= 0xFF3A) ||
                                 (cp >= 0xFF41 && cp <= 0xFF5A);
    const bool may_vert = !fullwidth_alnum &&
                          (c.opt.vert == VertPolicy::All ||
                           (c.opt.vert == VertPolicy::Punctuation && vertical::ShouldUseVertGlyph(cp)));
    const uint32_t vg = may_vert ? f.VerticalGlyph(g) : g;
    GlyphImage img;
    if (vg != g) {
        if (c.stats) ++c.stats->vert_substituted;
        if (f.Glyph(vg, &img)) Blit(c.frame, img, x + img.left, y + em_top - img.top, c.opt.coverage);
        return;
    }
    if (!f.Glyph(g, &img)) return;
    const int adv = (f.Advance(g) + 32) >> 6;
    const int dx = (em - adv) / 2;  // a proportional glyph centred in its em
    if (vertical::FallbackRotates(cp)) {
        if (c.stats) ++c.stats->fallback_rotated;
        BlitRotatedInBox(c.frame, img, x, y, em, em_top, dx, c.opt.coverage);
        return;
    }
    int ox = x + dx + img.left;
    int oy = y + em_top - img.top;
    if (vertical::FallbackShiftsToUpperRight(cp)) {
        if (c.stats) ++c.stats->fallback_shifted;
        ox += em * vertical::kPunctShiftPercent / 100;
        oy -= em * vertical::kPunctShiftPercent / 100;
    } else if (vertical::IsSmallKana(cp)) {
        if (c.stats) ++c.stats->small_kana_shifted;
        ox += (em * vertical::kSmallKanaDxPercent + 50) / 100;
        oy -= (em * vertical::kSmallKanaDyPercent + 50) / 100;
    }
    Blit(c.frame, img, ox, oy, c.opt.coverage);
}

// Horizontal text with its pen starting at x, on `baseline`.
void DrawHorizontal(Ctx& c, TextFont& f, std::string_view text, int x, int baseline) {
    const auto* p = reinterpret_cast<const unsigned char*>(text.data());
    const auto* end = p + text.size();
    int32_t pen = 0;
    uint32_t prev = 0;
    const int em = f.Em();
    while (p < end) {
        const uint32_t cp = Utf8Next(&p);
        const uint32_t g = f.GlyphIndex(cp);
        if (c.stats) ++c.stats->glyphs;
        if (g == 0) {
            if (c.stats) ++c.stats->missing;
            const int px = x + ((pen + 32) >> 6);
            if (c.opt.tofu && cp != 0x20 && cp != 0x3000) Tofu(c.frame, px, baseline - f.EmBoxTop(), em);
            pen += em << 6;
            prev = 0;
            continue;
        }
        if (prev) pen += f.Kerning(prev, g);
        GlyphImage img;
        if (f.Glyph(g, &img)) Blit(c.frame, img, x + ((pen + 32) >> 6) + img.left, baseline - img.top, c.opt.coverage);
        pen += f.Advance(g);
        prev = g;
    }
}

// A Latin run turned clockwise, top at y, centred on the column centre cx.
void DrawSideways(Ctx& c, TextFont& f, std::string_view text, int cx, int y) {
    const int base_x = cx - (2 * f.EmBoxTop() - f.Em()) / 2;
    const auto* p = reinterpret_cast<const unsigned char*>(text.data());
    const auto* end = p + text.size();
    int32_t pen = 0;
    uint32_t prev = 0;
    while (p < end) {
        const uint32_t cp = Utf8Next(&p);
        const uint32_t g = f.GlyphIndex(cp);
        if (c.stats) ++c.stats->glyphs;
        if (g == 0) {
            if (c.stats) ++c.stats->missing;
            pen += f.Em() << 6;
            prev = 0;
            continue;
        }
        if (prev) pen += f.Kerning(prev, g);
        GlyphImage img;
        if (f.Glyph(g, &img)) {
            const int hx0 = ((pen + 32) >> 6) + img.left;
            for (int gy = 0; gy < img.height; ++gy) {
                const uint8_t* row = img.coverage + gy * img.pitch;
                const int hy = gy - img.top;  // below the baseline: +
                for (int gx = 0; gx < img.width; ++gx) {
                    if (row[gx]) c.frame.BlendInk(base_x - hy, y + hx0 + gx, c.opt.coverage ? c.opt.coverage[row[gx]] : row[gx]);
                }
            }
        }
        pen += f.Advance(g);
        prev = g;
    }
}

// Tate-chu-yoko: horizontal in the em box at (x, y); a smaller size when wider than the em.
void DrawTcy(Ctx& c, TextFont& f, bool bold, std::string_view text, int x, int y) {
    const int em = f.Em();
    TextFont* use = &f;
    int w = TextAdvance(f, text);
    if (w > em) {
        const int size = std::max(8, em * em / w);
        if (TextFont* small = FontOf(c.fonts, size, bold)) {
            use = small;
            w = TextAdvance(*small, text);
        }
    }
    const int baseline = y + (em - use->Em()) / 2 + use->EmBoxTop();
    DrawHorizontal(c, *use, text, x + (em - w) / 2, baseline);
}

// ---- Emphasis marks (傍点) -------------------------------------------------

// No mark on punctuation, brackets, quotes and spaces (JIS X 4051: marks go on
// the characters of the text, not on its 約物).
bool TakesMark(uint32_t cp) {
    if (cp <= 0x20 || cp == 0xA0 || cp == 0x3000) return false;
    if (cp < 0x80) return (cp >= '0' && cp <= '9') || (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z');
    if (cp >= 0x3001 && cp <= 0x3003) return false;  // 、。〃
    if (cp >= 0x3008 && cp <= 0x3011) return false;  // 〈〉《》「」『』【】
    if (cp >= 0x3014 && cp <= 0x301F) return false;  // 〔〕〖〗〘〙〚〛〜〝〞〟
    if (cp >= 0x2010 && cp <= 0x2027) return false;  // dashes, quotes, ‥…
    if (cp == 0x30FB || cp == 0x22EF) return false;  // ・⋯
    switch (cp) {
        case 0xFF01: case 0xFF08: case 0xFF09: case 0xFF0C: case 0xFF0E: case 0xFF1A: case 0xFF1B:
        case 0xFF1F: case 0xFF3B: case 0xFF3D: case 0xFF5B: case 0xFF5D: case 0xFF5F: case 0xFF60:
        case 0xFF62: case 0xFF63: case 0xFF64: case 0xFF65: case 0xFF61:
            return false;
        default:
            return true;
    }
}

// The mark centred at (cx, cy), `s` px across: a filled circle, or a sesame
// drop (thin at the upper left, round at the lower right, as 丶). 4 x 4
// samples a pixel, integers only.
void DrawMark(Ctx& c, Emphasis kind, int cx, int cy, int s) {
    if (s < 3) s = 3;
    const int x0 = cx - s / 2, y0 = cy - s / 2;
    const int q = 4 * s;  // the box in quarter pixels
    // Sesame: segment A -> B, radius r0 at A, r1 at B (quarter pixels).
    const int ax = q * 30 / 100, ay = q * 18 / 100, bx = q * 62 / 100, by = q * 74 / 100;
    const int r0 = q * 7 / 100, r1 = q * 24 / 100;
    const int dx = bx - ax, dy = by - ay, len2 = dx * dx + dy * dy;
    const int rc = q * 36 / 100;  // circle radius: the dot about 3/4 of the box
    for (int py = 0; py < s; ++py) {
        for (int px = 0; px < s; ++px) {
            int hits = 0;
            for (int sy = 0; sy < 4; ++sy) {
                for (int sx = 0; sx < 4; ++sx) {
                    const int X = px * 4 + sx, Y = py * 4 + sy;  // the sample (quarter pixels)
                    const int X2 = 2 * X + 1, Y2 = 2 * Y + 1;           // in eighth pixels: the sample's centre
                    if (kind == Emphasis::Dot) {
                        const int ex = X2 - q, ey = Y2 - q;  // from the centre (eighths)
                        hits += ex * ex + ey * ey <= 4 * rc * rc;
                    } else {
                        const int px2 = X2 - 2 * ax, py2 = Y2 - 2 * ay;
                        int num = px2 * dx + py2 * dy;  // eighths x quarters
                        const int den = 2 * len2;
                        num = std::clamp(num, 0, den);
                        const int cx2 = 2 * ax + static_cast<int>(static_cast<int64_t>(2 * dx) * num / den);
                        const int cy2 = 2 * ay + static_cast<int>(static_cast<int64_t>(2 * dy) * num / den);
                        const int r2 = 2 * r0 + static_cast<int>(static_cast<int64_t>(2 * (r1 - r0)) * num / den);
                        const int ex = X2 - cx2, ey = Y2 - cy2;
                        hits += ex * ex + ey * ey <= r2 * r2;
                    }
                }
            }
            if (!hits) continue;
            const int ink = hits * 255 / 16;
            c.frame.BlendInk(x0 + px, y0 + py, c.opt.coverage ? c.opt.coverage[ink] : ink);
        }
    }
    if (c.stats) ++c.stats->emphasis_marks;
}

// Inline ranges (from the line's start) where ruby is drawn: a mark there gives way.
struct RubySpans {
    static constexpr int kMax = 48;
    int from[kMax];
    int to[kMax];
    int n = 0;
    bool Covers(int at) const {
        for (int i = 0; i < n; ++i) {
            if (at >= from[i] && at < to[i]) return true;
        }
        return false;
    }
};

// The size of a mark, and how far out from the em box its centre is (in the ruby's place).
int MarkSize(int em) { return std::max(3, em / 3); }
int MarkOffset(const LayoutParams& p, int em) {
    const int rem = p.RubySize(em) > 0 ? p.RubySize(em) : em / 2;
    return 1 + rem / 2;
}

// ---- Small pictures in the text ------------------------------------------

struct SmallPicture {
    std::string path;
    int size = 0;
    bool ok = false;
    std::vector<uint8_t> ink;
};

const SmallPicture* FindPicture(const std::vector<SmallPicture>& pics, std::string_view path, int size) {
    for (const SmallPicture& p : pics) {
        if (p.size == size && p.path == path) return &p;
    }
    return nullptr;
}

void BlitPicture(Ctx& c, const SmallPicture& pic, int x, int y) {
    for (int yy = 0; yy < pic.size; ++yy) {
        const uint8_t* row = pic.ink.data() + static_cast<size_t>(yy) * pic.size;
        for (int xx = 0; xx < pic.size; ++xx) {
            if (row[xx]) c.frame.BlendInk(x + xx, y + yy, row[xx]);
        }
    }
}

// ---- Lines ------------------------------------------------------------------

void DrawLineHorizontal(Ctx& c, const LayoutParams& p, const Page& page, const Line& line,
                        const std::vector<SmallPicture>& pics) {
    TextFont* regular = FontOf(c.fonts, line.em, false);
    if (!regular) return;
    const int em = line.em;
    const int top = p.margin_top + line.block_pos;
    const int em_box_top = top + (line.thickness - regular->Em()) / 2;
    const int baseline = em_box_top + regular->EmBoxTop();
    const int x0 = p.margin_left + line.inline_start;
    TextFont* r = (c.opt.ruby && line.ruby_count > 0) ? FontOf(c.fonts, p.RubySize(line.em), false) : nullptr;

    // Where the ruby goes (centred on its box, kept on the text area).
    RubySpans spans;
    int ruby_x[RubySpans::kMax];
    const PlacedRuby* rubies = page.Rubies(line);
    if (r) {
        for (int i = 0; i < line.ruby_count && i < RubySpans::kMax; ++i) {
            const PlacedRuby& ruby = rubies[i];
            const int rw = TextAdvance(*r, page.Text(ruby));
            int rx = x0 + ruby.pos + (ruby.size - rw) / 2;
            rx = std::min(rx, p.margin_left + p.TextWidth() - rw);
            rx = std::max(rx, p.margin_left);
            ruby_x[i] = rx;
            spans.from[spans.n] = rx - x0;
            spans.to[spans.n] = rx - x0 + rw;
            ++spans.n;
        }
    }

    const PlacedWord* words = page.Words(line);
    for (int i = 0; i < line.word_count; ++i) {
        const PlacedWord& w = words[i];
        if (w.Image()) {
            if (c.stats) ++c.stats->inline_images;
            if (const SmallPicture* pic = FindPicture(pics, page.Text(w), em); pic && pic->ok) {
                BlitPicture(c, *pic, x0 + w.pos, em_box_top);
            } else if (TextFont* f = FontOf(c.fonts, em, false)) {
                DrawHorizontal(c, *f, "\xE3\x80\x93", x0 + w.pos + (w.size - em) / 2, baseline);
            }
            continue;
        }
        const Script script = w.Script();
        const int wem = script == Script::Normal ? em : ScriptEm(em);
        TextFont* f = FontOf(c.fonts, wem, w.Bold());
        if (!f) continue;
        int base = baseline;
        if (script == Script::Super) base = em_box_top + f->EmBoxTop();
        else if (script == Script::Sub) base = em_box_top + em - f->Em() + f->EmBoxTop();
        if (script != Script::Normal && c.stats) ++c.stats->script_words;
        const std::string_view text = page.Text(w);
        DrawHorizontal(c, *f, text, x0 + w.pos, base);
        if (w.Emphasis() == Emphasis::None) continue;
        // One mark over each character's advance (the pen as DrawHorizontal moves it).
        const int s = MarkSize(em);
        const int cy = em_box_top - MarkOffset(p, em);
        const auto* q = reinterpret_cast<const unsigned char*>(text.data());
        const auto* end = q + text.size();
        int32_t pen = 0;
        uint32_t prev = 0;
        while (q < end) {
            const uint32_t cp = Utf8Next(&q);
            const uint32_t g = f->GlyphIndex(cp);
            if (g && prev) pen += f->Kerning(prev, g);
            const int adv = g ? ((f->Advance(g) + 32) >> 6) : f->Em();
            const int mid = w.pos + ((pen + 32) >> 6) + adv / 2;
            if (TakesMark(cp) && !spans.Covers(mid)) DrawMark(c, w.Emphasis(), x0 + mid, cy, s);
            pen += g ? f->Advance(g) : (f->Em() << 6);
            prev = g;
        }
    }
    if (!r) return;
    const int ruby_baseline = em_box_top - 1 - r->Em() + r->EmBoxTop();
    for (int i = 0; i < line.ruby_count; ++i) {
        const PlacedRuby& ruby = rubies[i];
        const std::string_view text = page.Text(ruby);
        int rx;
        if (i < RubySpans::kMax) {
            rx = ruby_x[i];
        } else {
            const int rw = TextAdvance(*r, text);
            rx = std::max(std::min(x0 + ruby.pos + (ruby.size - rw) / 2, p.margin_left + p.TextWidth() - rw),
                          p.margin_left);
        }
        DrawHorizontal(c, *r, text, rx, ruby_baseline);
    }
}

void DrawLineVertical(Ctx& c, const LayoutParams& p, const Page& page, const Line& line,
                      const std::vector<SmallPicture>& pics) {
    TextFont* regular = FontOf(c.fonts, line.em, false);
    if (!regular) return;
    const int em = regular->Em();
    const int col_right = p.page_width - p.margin_right - line.block_pos;
    const int col_left = col_right - line.thickness;
    const int cell_x = col_left + (line.thickness - em) / 2;
    const int y0 = p.margin_top + line.inline_start;
    TextFont* r = (c.opt.ruby && line.ruby_count > 0) ? FontOf(c.fonts, p.RubySize(line.em), false) : nullptr;

    RubySpans spans;
    int ruby_y[RubySpans::kMax];
    const PlacedRuby* rubies = page.Rubies(line);
    if (r) {
        const int rem = r->Em();
        for (int i = 0; i < line.ruby_count && i < RubySpans::kMax; ++i) {
            const PlacedRuby& ruby = rubies[i];
            const int total = Utf8Count(page.Text(ruby)) * rem;
            int ry = y0 + ruby.pos + (ruby.size - total) / 2;
            ry = std::min(ry, p.margin_top + p.TextHeight() - total);
            ry = std::max(ry, p.margin_top);
            ruby_y[i] = ry;
            spans.from[spans.n] = ry - y0;
            spans.to[spans.n] = ry - y0 + total;
            ++spans.n;
        }
    }
    const int s = MarkSize(em);
    const int mark_x = cell_x + em + MarkOffset(p, em);
    auto mark = [&](Emphasis kind, uint32_t cp, int mid) {
        if (TakesMark(cp) && !spans.Covers(mid)) DrawMark(c, kind, mark_x, y0 + mid, s);
    };

    const PlacedWord* words = page.Words(line);
    for (int i = 0; i < line.word_count; ++i) {
        const PlacedWord& w = words[i];
        const int y = y0 + w.pos;
        if (w.Image()) {
            if (c.stats) ++c.stats->inline_images;
            if (const SmallPicture* pic = FindPicture(pics, page.Text(w), em); pic && pic->ok) {
                BlitPicture(c, *pic, cell_x, y + (w.size - em) / 2);
            } else if (TextFont* f = FontOf(c.fonts, em, false)) {
                DrawUpright(c, *f, 0x3013, cell_x, y + (w.size - em) / 2);
            }
            continue;
        }
        const Script script = w.Script();
        const int wem = script == Script::Normal ? em : ScriptEm(em);
        TextFont* f = FontOf(c.fonts, wem, w.Bold());
        if (!f) continue;
        const int fem = f->Em();
        // The word's em box across the column: centred, or to the right (super) / left (sub).
        int x = cell_x;
        if (script == Script::Super) x = cell_x + em - fem;
        else if (script == Script::Sub) x = cell_x;
        if (script != Script::Normal && c.stats) ++c.stats->script_words;
        const std::string_view text = page.Text(w);
        const Emphasis emph = w.Emphasis();
        switch (w.Behavior()) {
            case vertical::Behavior::Sideways: {
                DrawSideways(c, *f, text, x + fem / 2, y);
                if (emph == Emphasis::None) break;
                const auto* q = reinterpret_cast<const unsigned char*>(text.data());
                const auto* end = q + text.size();
                int32_t pen = 0;
                uint32_t prev = 0;
                while (q < end) {
                    const uint32_t cp = Utf8Next(&q);
                    const uint32_t g = f->GlyphIndex(cp);
                    if (g && prev) pen += f->Kerning(prev, g);
                    const int adv = g ? ((f->Advance(g) + 32) >> 6) : fem;
                    mark(emph, cp, w.pos + ((pen + 32) >> 6) + adv / 2);
                    pen += g ? f->Advance(g) : (fem << 6);
                    prev = g;
                }
                break;
            }
            case vertical::Behavior::TateChuYoko: {
                DrawTcy(c, *f, w.Bold(), text, x, y);
                if (emph != Emphasis::None) mark(emph, Utf8First(text), w.pos + fem / 2);
                break;
            }
            default: {
                const auto* q = reinterpret_cast<const unsigned char*>(text.data());
                const auto* end = q + text.size();
                int yy = y;
                while (q < end) {
                    const uint32_t cp = Utf8Next(&q);
                    DrawUpright(c, *f, cp, x, yy);
                    if (emph != Emphasis::None) mark(emph, cp, yy - y0 + fem / 2);
                    yy += fem;
                }
                break;
            }
        }
    }
    if (!r) return;
    const int rem = r->Em();
    const int rx = cell_x + em + 1;
    for (int i = 0; i < line.ruby_count; ++i) {
        const PlacedRuby& ruby = rubies[i];
        const std::string_view text = page.Text(ruby);
        const int total = Utf8Count(text) * rem;
        int ry;
        if (i < RubySpans::kMax) {
            ry = ruby_y[i];
        } else {
            ry = std::max(std::min(y0 + ruby.pos + (ruby.size - total) / 2, p.margin_top + p.TextHeight() - total),
                          p.margin_top);
        }
        const auto* q = reinterpret_cast<const unsigned char*>(text.data());
        const auto* end = q + text.size();
        while (q < end) {
            DrawUpright(c, *r, Utf8Next(&q), rx, ry);
            ry += rem;
        }
    }
}

}  // namespace

void DrawPage(const Page& page, const LayoutParams& params, FontProvider& fonts, Frame& frame,
              const DrawOptions& options, DrawStats* stats) {
    Ctx c{frame, fonts, options, stats};
    const bool hooks = options.heavy_begin && options.heavy_end;
    if (!page.image.empty()) {
        const int x = params.margin_left, y = params.margin_top;
        const int w = params.TextWidth(), h = params.TextHeight();
        if (hooks) options.heavy_begin();
        if (options.image) options.image(page.image, frame, x, y, w, h);
        else frame.FillRect(x, y, w, h, 12);
        if (hooks) options.heavy_end();
    }
    // The page's small pictures, each picture and size decoded once (only
    // while the page is drawn: nothing kept).
    std::vector<SmallPicture> pics;
    if (options.small_image) {
        for (const Line& line : page.lines) {
            const PlacedWord* words = page.Words(line);
            for (int i = 0; i < line.word_count; ++i) {
                if (!words[i].Image() || FindPicture(pics, page.Text(words[i]), line.em)) continue;
                SmallPicture pic;
                pic.path = std::string(page.Text(words[i]));
                pic.size = line.em;
                pic.ok = options.small_image(pic.path, pic.size, &pic.ink) &&
                         pic.ink.size() == static_cast<size_t>(pic.size) * pic.size;
                if (stats) ++stats->images_decoded;
                pics.push_back(std::move(pic));
            }
        }
    }
    for (const Line& line : page.lines) {
        if (hooks) options.heavy_begin();
        if (params.vertical) DrawLineVertical(c, params, page, line, pics);
        else DrawLineHorizontal(c, params, page, line, pics);
        if (hooks) options.heavy_end();
    }
}

}  // namespace epub
