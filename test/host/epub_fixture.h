/*
 * A small EPUB made up for the tests and the glyph sheet (no text from any
 * real book): written with miniz into a file.
 *
 * Chapters (spine, right to left, Japanese):
 *   ch1.xhtml    ruby, kinsoku, paragraphs with an ideographic space indent
 *   ch2.xhtml    a heading, tate-chu-yoko (1-2 digits, .tcy), Latin runs,
 *                CSS padding-top (indent in a vertical document), <br/>
 *   glyphs.xhtml one line per kind of character that vertical text treats
 *                specially (the glyph comparison sheet)
 *   pic.xhtml    an illustration page (a 2 x 2 PNG)
 *   title.xhtml  a title page (body class "p-titlepage", blocks with large
 *                paddings, as Aozora Bunko's EPUBs)
 *   marks.xhtml  emphasis marks (sesame, dot; with ruby), superscripts and
 *                subscripts (<sup>, <sub>, CSS vertical-align)
 *   inline.xhtml small pictures in the text (gaiji, width / height of 2 em
 *                or less, one missing), a large one (a page), a table
 *   ruby2.xhtml  long ruby (overhanging kana, spaced kanji), punctuation at
 *                the line ends (hanging)
 * (docs/epub-ja.md; the sentences are made up.)
 */
#pragma once

#include <cstring>
#include <string>
#include <vector>

#include "local/miniz.h"

namespace fixture {

inline const char* kStyle =
    "@charset \"UTF-8\";\n"
    "@import url(\"base.css\");\n"
    ".vrtl body { writing-mode: vertical-rl; -epub-writing-mode: vertical-rl; }\n"
    "h1 { font-size: 1.4em; margin-left: 2em; }\n"
    ".vrtl div.pt2 { padding-top: 2em; }\n"
    "div.idt-1 { text-indent: -1em; }\n"
    ".tcy { text-combine-upright: all; -webkit-text-combine: horizontal; }\n"
    "p.center { text-align: center }\n"
    "a:hover { font-weight: bold }\n"
    "/* a comment { text-align: right } */\n"
    "@media screen { p { text-align: right } }\n"
    ".em-sesame { -webkit-text-emphasis-style: filled sesame; -epub-text-emphasis-style: filled sesame; }\n"
    ".em-dot { text-emphasis: filled dot #000; }\n"
    ".super { font-size: smaller; vertical-align: super; }\n"
    "img.gaiji { width: 1em; height: 1em; }\n";

inline const char* kBase = "p { margin: 0; } .bold { font-weight: bold } .x > .y { text-align: right }\n";

inline std::string Xhtml(const char* body) {
    return std::string(
               "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE html>\n"
               "<html xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:epub=\"http://www.idpf.org/2007/ops\" "
               "xml:lang=\"ja\" class=\"vrtl\">\n<head><meta charset=\"UTF-8\"/><title>t</title>\n"
               "<link rel=\"stylesheet\" type=\"text/css\" href=\"../style/book.css\"/></head>\n<body>\n") +
           body + "\n</body>\n</html>\n";
}

// Made-up sentences.
inline const char* kCh1 =
    "<div class=\"main\">\n"
    "<p>\xE3\x80\x80"  // ideographic space
    "<ruby>\xE6\x9C\x9D<rt>\xE3\x81\x82\xE3\x81\x95</rt></ruby>"                                  // 朝(あさ)
    "\xE3\x81\xAE\xE5\x85\x89\xE3\x81\x8C"                                                        // の光が
    "<ruby>\xE7\xAA\x93\xE8\xBE\xBA<rt>\xE3\x81\xBE\xE3\x81\xA9\xE3\x81\xB9</rt></ruby>"          // 窓辺(まどべ)
    "\xE3\x81\xAB\xE5\xB7\xAE\xE3\x81\x97\xE8\xBE\xBC\xE3\x82\x93\xE3\x81\xA0\xE3\x80\x82</p>\n"  // に差し込んだ。
    "<p>\xE3\x80\x8C\xE3\x81\x8A\xE3\x81\xAF\xE3\x82\x88\xE3\x81\x86\xE3\x80\x8D"  // 「おはよう」
    "\xE3\x81\xA8\xE5\xBD\xBC\xE3\x81\xAF\xE8\xA8\x80\xE3\x81\xA3\xE3\x81\x9F\xE3\x80\x82"  // と彼は言った。
    "\xE3\x81\x9D\xE3\x82\x8C\xE3\x81\x8B\xE3\x82\x89\xE2\x80\xA6\xE2\x80\xA6"             // それから……
    "\xE9\x95\xB7\xE3\x81\x84\xE6\xB2\x88\xE9\xBB\x99\xE3\x80\x82</p>\n"                   // 長い沈黙。
    "<p><br/></p>\n"
    "<p>\xE3\x80\x80<ruby>\xE5\xA4\x95\xE6\x9A\xAE\xE3\x82\x8C<rt>\xE3\x82\x86\xE3\x81\x86\xE3\x81\x90\xE3\x82\x8C</rt></ruby></p>\n"
    "</div>";

inline const char* kCh2 =
    "<div class=\"main\">\n"
    "<h1 id=\"h\">\xE7\xAC\xAC\xE4\xB8\x80\xE7\xAB\xA0\xE3\x80\x80\xE6\x97\x85\xE3\x81\xAE\xE5\xA7\x8B\xE3\x81\xBE\xE3\x82\x8A</h1>\n"  // 第一章　旅の始まり
    "<p>12\xE6\x9C\x88" "3\xE6\x97\xA5\xE3\x81\xAB" "Tokyo\xE3\x82\x92\xE5\x87\xBA\xE3\x81\x9F\xE3\x80\x82"  // 12月3日にTokyoを出た。
    "<span class=\"tcy\">!?</span>\xE3\x80\x80" "2026\xE5\xB9\xB4\xE3\x80\x82</p>\n"  // !?　2026年。
    "<div class=\"pt2\"><p>\xE5\xAD\x97\xE4\xB8\x8B\xE3\x81\x92\xE3\x81\xAE\xE6\xAE\xB5\xE8\x90\xBD\xE3\x80\x82"  // 字下げの段落。
    "<br/>\xE6\x94\xB9\xE8\xA1\x8C\xE3\x81\xAE\xE3\x81\x82\xE3\x81\xA8\xE3\x80\x82</p></div>\n"  // 改行のあと。
    "<p class=\"center\"><span class=\"bold\">\xE5\xA4\xAA\xE5\xAD\x97</span></p>\n"  // 太字
    "<p style=\"display:none\">\xE8\xA6\x8B\xE3\x81\x88\xE3\x81\xAA\xE3\x81\x84</p>\n"  // 見えない (hidden)
    "</div>";

inline const char* kGlyphs =
    "<div class=\"main\">\n"
    // 句読点：あ、い。う，え．
    "<p>\xE5\x8F\xA5\xE8\xAA\xAD\xE7\x82\xB9\xEF\xBC\x9A\xE3\x81\x82\xE3\x80\x81\xE3\x81\x84\xE3\x80\x82\xE3\x81\x86\xEF\xBC\x8C\xE3\x81\x88\xEF\xBC\x8E</p>\n"
    // 括弧：「」『』（）〔〕【】《》〈〉［］｛｝
    "<p>\xE6\x8B\xAC\xE5\xBC\xA7\xEF\xBC\x9A\xE3\x80\x8C\xE3\x80\x8D\xE3\x80\x8E\xE3\x80\x8F\xEF\xBC\x88\xEF\xBC\x89\xE3\x80\x94\xE3\x80\x95\xE3\x80\x90\xE3\x80\x91\xE3\x80\x8A\xE3\x80\x8B\xE3\x80\x88\xE3\x80\x89\xEF\xBC\xBB\xEF\xBC\xBD\xEF\xBD\x9B\xEF\xBD\x9D</p>\n"
    // 長音：ラーメン――……‥〜～
    "<p>\xE9\x95\xB7\xE9\x9F\xB3\xEF\xBC\x9A\xE3\x83\xA9\xE3\x83\xBC\xE3\x83\xA1\xE3\x83\xB3\xE2\x80\x95\xE2\x80\x95\xE2\x80\xA6\xE2\x80\xA6\xE2\x80\xA5\xE3\x80\x9C\xEF\xBD\x9E</p>\n"
    // 小書き：ぁぃぅぇぉっゃゅょゎ
    "<p>\xE5\xB0\x8F\xE6\x9B\xB8\xE3\x81\x8D\xEF\xBC\x9A\xE3\x81\x81\xE3\x81\x83\xE3\x81\x85\xE3\x81\x87\xE3\x81\x89\xE3\x81\xA3\xE3\x82\x83\xE3\x82\x85\xE3\x82\x87\xE3\x82\x8E</p>\n"
    // 小書き：ァィゥェォッャュョヮヵヶ
    "<p>\xE5\xB0\x8F\xE6\x9B\xB8\xE3\x81\x8D\xEF\xBC\x9A\xE3\x82\xA1\xE3\x82\xA3\xE3\x82\xA5\xE3\x82\xA7\xE3\x82\xA9\xE3\x83\x83\xE3\x83\xA3\xE3\x83\xA5\xE3\x83\xA7\xE3\x83\xAE\xE3\x83\xB5\xE3\x83\xB6</p>\n"
    // 縦中横：12月3日、2026年、第100回
    "<p>\xE7\xB8\xA6\xE4\xB8\xAD\xE6\xA8\xAA\xEF\xBC\x9A" "12\xE6\x9C\x88" "3\xE6\x97\xA5\xE3\x80\x81" "2026\xE5\xB9\xB4\xE3\x80\x81\xE7\xAC\xAC" "100\xE5\x9B\x9E</p>\n"
    // 英字：ABC abc Tokyo
    "<p>\xE8\x8B\xB1\xE5\xAD\x97\xEF\xBC\x9A" "ABC abc Tokyo</p>\n"
    // 記号：！？：；＝－※
    "<p>\xE8\xA8\x98\xE5\x8F\xB7\xEF\xBC\x9A\xEF\xBC\x81\xEF\xBC\x9F\xEF\xBC\x9A\xEF\xBC\x9B\xEF\xBC\x9D\xEF\xBC\x8D\xE2\x80\xBB</p>\n"
    // ルビ：漢字(かんじ)と振(ふ)り仮名(がな)、明日(あした)
    "<p>\xE3\x83\xAB\xE3\x83\x93\xEF\xBC\x9A<ruby>\xE6\xBC\xA2\xE5\xAD\x97<rt>\xE3\x81\x8B\xE3\x82\x93\xE3\x81\x98</rt></ruby>\xE3\x81\xA8"
    "<ruby>\xE6\x8C\xAF<rt>\xE3\x81\xB5</rt></ruby>\xE3\x82\x8A<ruby>\xE4\xBB\xAE\xE5\x90\x8D<rt>\xE3\x81\x8C\xE3\x81\xAA</rt></ruby>\xE3\x80\x81"
    "<ruby>\xE6\x98\x8E\xE6\x97\xA5<rt>\xE3\x81\x82\xE3\x81\x97\xE3\x81\x9F</rt></ruby></p>\n"
    "</div>";

// A title page: a vertical block in a horizontal document, large paddings
// (made-up names: テストの本 / 試験 太郎).
inline const char* kTitle =
    "<div class=\"main\">\n<br/><br/>\n"
    "<div style=\"padding-top: 12em; margin-right: 6em\"><p>\xE3\x83\x86\xE3\x82\xB9\xE3\x83\x88"
    "\xE3\x81\xAE\xE6\x9C\xAC</p></div>\n"
    "<div style=\"padding-bottom: 8em; margin-left: 10em; text-align: right\">"
    "\xE8\xA9\xA6\xE9\xA8\x93 \xE5\xA4\xAA\xE9\x83\x8E</div>\n</div>";

// Made-up sentences (docs/epub-ja.md).
inline const char* kMarks =
    "<div class=\"main\">\n"
    "<p>　これは<span class=\"em-sesame\">大切な話、</span>だから<span class=\"em-dot\">よく聞いて</span>ほしい。</p>\n"
    "<p>　<span class=\"em-sesame\"><ruby>心<rt>こころ</rt></ruby>から</span>そう思う。</p>\n"
    "<p>　注<sup>1</sup>とH<sub>2</sub>Oと<span class=\"super\">※印</span>。</p>\n"
    "</div>";

inline const char* kInline =
    "<div class=\"main\">\n"
    "<p>　外字<img class=\"gaiji\" src=\"../image/g1.png\" alt=\"\"/>と、もう一度<img class=\"gaiji\" "
    "src=\"../image/g1.png\" alt=\"\"/>。小さい絵<img style=\"width: 1em; height: 1em\" src=\"../image/g1.png\" "
    "alt=\"\"/>と<img width=\"20\" height=\"20\" src=\"../image/g1.png\" alt=\"\"/>。読めない外字<img class=\"gaiji\" "
    "src=\"../image/none.png\" alt=\"\"/>。</p>\n"
    "<p>大きい絵<img width=\"400\" src=\"../image/pic.png\" alt=\"\"/>のあと。</p>\n"
    "<table><tr><th>名前</th><th>色</th></tr><tr><td>りんご</td><td>赤</td></tr></table>\n"
    "<p>表のあと。</p>\n"
    "</div>";

inline const char* kRuby2 =
    "<div class=\"main\">\n"
    "<p>　<ruby>譲<rt>ゆずりは</rt></ruby>の葉と<ruby>杠<rt>ゆずりは</rt></ruby><ruby>葉<rt>ば</rt></ruby>"
    "が並ぶ。<ruby>山<rt>やま</rt></ruby>の<ruby>頂<rt>いただき</rt></ruby>に立ち、<ruby>雲海<rt>うんかい</rt></ruby>"
    "を見る。</p>\n"
    "<p>　朝が来て、窓を開け、風を入れた。鳥が鳴き、花が咲き、川が流れる。道を歩き、橋を渡り、坂を上る。"
    "雨が止み、空が晴れ、虹が出た。人が集まり、声が響き、町が目覚める。</p>\n"
    "</div>";

inline const char* kPic = "<div class=\"main\"><img class=\"fit\" src=\"../image/pic.png\" alt=\"\"/></div>";

inline std::string TitleXhtml() {
    std::string x = Xhtml(kTitle);
    const std::string body = "<body>";
    const size_t at = x.find(body);
    if (at != std::string::npos) x.replace(at, body.size(), "<body class=\"p-titlepage\">");
    return x;
}

// An 8 x 8 PNG: a black cross on white (a stand-in gaiji).
inline std::vector<uint8_t> GaijiPng() {
    size_t len = 0;
    uint8_t pixels[64];
    for (int i = 0; i < 64; ++i) pixels[i] = (i % 8 == 3 || i % 8 == 4 || i / 8 == 3 || i / 8 == 4) ? 0 : 255;
    void* p = tdefl_write_image_to_png_file_in_memory(pixels, 8, 8, 1, &len);
    std::vector<uint8_t> out(static_cast<uint8_t*>(p), static_cast<uint8_t*>(p) + len);
    mz_free(p);
    return out;
}

// A w x h gray PNG: a checker of 8 px squares (a full-page picture; a
// picture with a side below 16 px is a spacer, image_sniff.h).
inline std::vector<uint8_t> PicturePng(int w = 32, int h = 32) {
    size_t len = 0;
    std::vector<uint8_t> pixels(static_cast<size_t>(w) * h);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) pixels[static_cast<size_t>(y) * w + x] = (x / 8 + y / 8) % 2 ? 0 : 255;
    }
    void* p = tdefl_write_image_to_png_file_in_memory(pixels.data(), w, h, 1, &len);
    std::vector<uint8_t> out(static_cast<uint8_t*>(p), static_cast<uint8_t*>(p) + len);
    mz_free(p);
    return out;
}

inline bool WriteEpub(const std::string& path) {
    mz_zip_archive zip;
    std::memset(&zip, 0, sizeof(zip));
    if (!mz_zip_writer_init_file(&zip, path.c_str(), 0)) return false;
    auto add = [&](const char* name, const std::string& data, bool store = false) {
        return mz_zip_writer_add_mem(&zip, name, data.data(), data.size(),
                                     store ? MZ_NO_COMPRESSION : MZ_DEFAULT_COMPRESSION) != 0;
    };
    const std::string container =
        "<?xml version=\"1.0\"?>\n<container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\">"
        "<rootfiles><rootfile full-path=\"item/standard.opf\" media-type=\"application/oebps-package+xml\"/>"
        "</rootfiles></container>\n";
    const std::string opf =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" unique-identifier=\"id\">\n"
        "<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">"
        "<dc:title>\xE3\x83\x86\xE3\x82\xB9\xE3\x83\x88\xE3\x81\xAE\xE6\x9C\xAC</dc:title>"  // テストの本
        "<dc:creator>\xE8\xA9\xA6\xE9\xA8\x93 \xE5\xA4\xAA\xE9\x83\x8E</dc:creator>"         // 試験 太郎
        "<dc:language>ja</dc:language><dc:identifier id=\"id\">x</dc:identifier></metadata>\n"
        "<manifest>\n"
        "<item id=\"nav\" href=\"nav.xhtml\" media-type=\"application/xhtml+xml\" properties=\"nav\"/>\n"
        "<item id=\"css\" href=\"style/book.css\" media-type=\"text/css\"/>\n"
        "<item id=\"base\" href=\"style/base.css\" media-type=\"text/css\"/>\n"
        "<item id=\"pic\" href=\"image/pic.png\" media-type=\"image/png\" properties=\"cover-image\"/>\n"
        "<item id=\"c1\" href=\"xhtml/ch1.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
        "<item id=\"c2\" href=\"xhtml/ch%202.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
        "<item id=\"g\" href=\"xhtml/glyphs.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
        "<item id=\"p\" href=\"xhtml/pic.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
        "<item id=\"t\" href=\"xhtml/title.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
        "<item id=\"m\" href=\"xhtml/marks.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
        "<item id=\"i\" href=\"xhtml/inline.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
        "<item id=\"r\" href=\"xhtml/ruby2.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
        "<item id=\"g1\" href=\"image/g1.png\" media-type=\"image/png\"/>\n"
        "</manifest>\n"
        "<spine page-progression-direction=\"rtl\"><itemref idref=\"c1\"/><itemref idref=\"c2\"/>"
        "<itemref idref=\"g\"/><itemref idref=\"p\"/><itemref idref=\"t\"/><itemref idref=\"m\"/>"
        "<itemref idref=\"i\"/><itemref idref=\"r\"/></spine>\n</package>\n";
    const std::string nav =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<html xmlns=\"http://www.w3.org/1999/xhtml\" "
        "xmlns:epub=\"http://www.idpf.org/2007/ops\"><head><title>n</title></head><body>"
        "<nav epub:type=\"toc\"><ol><li><a href=\"xhtml/ch1.xhtml\">One</a></li>"
        "<li><a href=\"xhtml/ch%202.xhtml#h\">Two</a><ol><li><a href=\"xhtml/glyphs.xhtml\">Glyphs</a></li></ol></li>"
        "</ol></nav></body></html>\n";
    const std::string ch1 = kCh1;
    bool ok = add("mimetype", "application/epub+zip", true) && add("META-INF/container.xml", container) &&
              add("item/standard.opf", opf) && add("item/nav.xhtml", nav) && add("item/style/book.css", kStyle) &&
              add("item/style/base.css", kBase) && add("item/xhtml/ch1.xhtml", Xhtml(ch1.c_str())) &&
              add("item/xhtml/ch 2.xhtml", Xhtml(kCh2)) && add("item/xhtml/glyphs.xhtml", Xhtml(kGlyphs)) &&
              add("item/xhtml/pic.xhtml", Xhtml(kPic)) && add("item/xhtml/title.xhtml", TitleXhtml()) &&
              add("item/xhtml/marks.xhtml", Xhtml(kMarks)) && add("item/xhtml/inline.xhtml", Xhtml(kInline)) &&
              add("item/xhtml/ruby2.xhtml", Xhtml(kRuby2));
    const std::vector<uint8_t> png = PicturePng();
    ok = ok && mz_zip_writer_add_mem(&zip, "item/image/pic.png", png.data(), png.size(), MZ_NO_COMPRESSION);
    const std::vector<uint8_t> gaiji = GaijiPng();
    ok = ok && mz_zip_writer_add_mem(&zip, "item/image/g1.png", gaiji.data(), gaiji.size(), MZ_NO_COMPRESSION);
    ok = mz_zip_writer_finalize_archive(&zip) && ok;
    mz_zip_writer_end(&zip);
    return ok;
}

}  // namespace fixture
