#!/usr/bin/env python3
"""Build cominkos-plus-typesetting-check.epub: an EPUB 3 for checking the
reader's typesetting on the device (emphasis marks, hanging punctuation,
line-breaking rules, long ruby, super/subscript, tables, small and
full-page pictures, a title page, an unsupported picture).

Standard library only. Every sentence and picture is made here for this
purpose. Usage:

    python make_check_epub.py [OUTPUT.epub]

The book is vertical (spine page-progression-direction="rtl" and language
"ja": the reader's 本の指定 sets such a book vertically).
"""

import struct
import sys
import zipfile
import zlib
from pathlib import Path

TITLE = "組版の確認用の本"
AUTHOR = "ComInkOS Plus"
BOOK_ID = "urn:uuid:7d1c2f60-5b0e-4a8e-9c3a-2f6b8d4e1a90"

# ---- Pictures (PNG, 8-bit grey, drawn here) ----------------------------------


def png_grey(width, height, pixel):
    """A greyscale PNG; pixel(x, y) -> 0..255."""
    rows = bytearray()
    for y in range(height):
        rows.append(0)  # filter: none
        rows.extend(pixel(x, y) for x in range(width))

    def chunk(kind, data):
        body = kind + data
        return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)

    header = struct.pack(">IIBBBBB", width, height, 8, 0, 0, 0, 0)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(bytes(rows), 9)) +
            chunk(b"IEND", b""))


def full_page_picture():
    """600 x 900: a frame, a circle, a triangle and grey bars."""
    w, h = 600, 900

    def px(x, y):
        if x < 12 or y < 12 or x >= w - 12 or y >= h - 12:
            return 0
        dx, dy = x - 300, y - 300
        if 150 * 150 >= dx * dx + dy * dy >= 130 * 130:
            return 0
        if 520 <= y <= 760 and abs(x - 300) <= (y - 520) // 2 + 1:
            return 80
        if 800 <= y <= 860:
            return (x * 255) // w  # a grey ramp
        return 255

    return png_grey(w, h, px)


def gaiji_picture():
    """64 x 64: a filled diamond with a dot (one em in the text)."""

    def px(x, y):
        d = abs(x - 32) + abs(y - 32)
        if d <= 6:
            return 255
        return 0 if d <= 28 else 255

    return png_grey(64, 64, px)


# A 1 x 1 transparent GIF (43 bytes): a spacer, a format the reader does not draw.
SPACER_GIF = (b"GIF89a\x01\x00\x01\x00\x80\x00\x00\x00\x00\x00\xff\xff\xff!\xf9\x04\x01\x00\x00\x00\x00"
              b",\x00\x00\x00\x00\x01\x00\x01\x00\x00\x02\x02D\x01\x00;")

# ---- Text --------------------------------------------------------------------

CSS = """\
@charset "UTF-8";
html { writing-mode: vertical-rl; -epub-writing-mode: vertical-rl; -webkit-writing-mode: vertical-rl; }
p { margin: 0; text-indent: 0; }
p.note { text-indent: 0; }
h1 { font-size: 1.3em; font-weight: bold; }
.sesame { -epub-text-emphasis-style: filled sesame; -webkit-text-emphasis-style: filled sesame; text-emphasis-style: filled sesame; }
.circle { text-emphasis: filled circle; -webkit-text-emphasis: filled circle; }
.dot { -webkit-text-emphasis-style: dot; }
.open { text-emphasis-style: open sesame; }
.super { vertical-align: super; font-size: smaller; }
.sub { vertical-align: sub; font-size: smaller; }
img.gaiji { width: 1em; height: 1em; }
"""

# A line of text without punctuation, to fill lines (made up for this book).
FILL = "ここに字を並べて行の長さをためしていますどの字も同じ幅で一つずつ進みます"


def fill(n):
    s = ""
    while len(s) < n:
        s += FILL
    return s[:n]


def xhtml(title, body, body_class=None):
    cls = f' class="{body_class}"' if body_class else ""
    return f"""<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE html>
<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops" xml:lang="ja" lang="ja">
<head><meta charset="UTF-8"/><title>{title}</title><link rel="stylesheet" type="text/css" href="style.css"/></head>
<body{cls}>
{body}
</body>
</html>
"""


def note(*lines):
    return "".join(f'<p class="note">{line}</p>\n' for line in lines) + "<p>　</p>\n"


def chapter_title_page():
    return xhtml("扉", "<h1>組版の確認用の本</h1>\n<p>ComInkOS Plus</p>", "p-titlepage")


def chapter_emphasis():
    b = "<h1>一　傍点</h1>\n"
    b += note("この章では、字の横に付く傍点を確かめます。",
              "ゴマの形の点と、丸い点が、指定した字にだけ一つずつ付いていれば正しい表示です。",
              "句読点、括弧、空白には点が付きません。ルビを付けた字にも付きません。")
    b += '<p>漢字に付けるゴマ：<span class="sesame">確認</span>の字だけに点が付きます。</p>\n'
    b += '<p>かなに付けるゴマ：<span class="sesame">ここだけ</span>に点が付きます。</p>\n'
    b += '<p>漢字とかなが混ざると：<span class="sesame">読みやすい表示</span>になります。</p>\n'
    b += '<p>丸い点：<span class="circle">丸い点</span>は、ゴマとは形が違います。</p>\n'
    b += '<p>点の形だけの指定：<span class="dot">点だけ</span>の指定も丸になります。</p>\n'
    b += '<p>白抜きの指定：<span class="open">白抜き</span>は、塗った形で描きます。</p>\n'
    b += '<p>句読点を含む：<span class="sesame">朝、晴れた。</span>読点と句点には付きません。</p>\n'
    b += '<p>括弧を含む：<span class="circle">「静か」</span>の括弧には付きません。</p>\n'
    b += ('<p>ルビと並ぶ：<span class="sesame">この<ruby>言葉<rt>ことば</rt></ruby>を見る</span>'
          '。ルビの付いた二字には点が付かず、前後の字にだけ付きます。</p>\n')
    b += ('<p>行をまたぐ：<span class="sesame">' + fill(70) +
          '</span>。点の付いた字が次の行へ続いても、行の頭から点が続きます。</p>\n')
    b += ('<p>行の頭と終わり：<span class="circle">' + fill(120) +
          '</span>。行の頭の字にも、行の終わりの字にも点が付きます。</p>\n')
    return xhtml("傍点", b)


def chapter_hanging():
    b = "<h1>二　ぶら下げ</h1>\n"
    b += note("この章では、行の終わりに来た読点と句点のぶら下げを確かめます。",
              "下の段落は、字の数を一字ずつ変えてあります。どの大きさでも、どこかの段落で「、」「。」が行の終わりに来ます。",
              "正しい表示：行に入りきらない「、」「。」が、行を折り返さずに、その行の終わりの外（縦書きでは列の下）に一字だけはみ出します。",
              "ぶら下げないときの表示：「、」「。」の前の字ごと次の行へ送られ、その行の字の間が少し広がります。",
              "縦書きで余白を「狭い」にしたときは、ぶら下げない決まりです（列の下にステータスバーがあるため）。",
              "余白が「普通」のときは、文字の大きさ 44 と 48 もぶら下げません（列の下の空きが足りないため）。")
    for n in range(16, 52):
        b += f"<p>{fill(n)}、{fill(5)}。</p>\n"
    b += note("ここから先は、句点で終わる段落です。")
    for n in range(16, 52):
        b += f"<p>{fill(n)}。</p>\n"
    b += note("ここから先は、全角のコンマとピリオドです。")
    for n in range(20, 50, 2):
        b += f"<p>{fill(n)}，{fill(3)}．</p>\n"
    return xhtml("ぶら下げ", b)


def chapter_kinsoku():
    b = "<h1>三　行の頭と終わりの決まり</h1>\n"
    b += note("この章では、行の頭に来てはいけない字と、行の終わりに来てはいけない字を確かめます。",
              "閉じ括弧、小さいかな、長音の記号が行の頭に来ないこと、開き括弧が行の終わりに残らないことを見ます。",
              "文字の大きさ 34、余白「普通」のときに、各組のどこかの段落で決まりが働きます。")
    for n in range(28, 37):
        b += f"<p>{fill(n)}」と閉じる。</p>\n"
    b += note("小さいかな：")
    for n in range(28, 37):
        b += f"<p>{fill(n)}ちょっと待つ。</p>\n"
    b += note("長音の記号：")
    for n in range(28, 37):
        b += f"<p>{fill(n)}ノート。</p>\n"
    b += note("開き括弧：")
    for n in range(28, 37):
        b += f"<p>{fill(n)}「開く」</p>\n"
    return xhtml("行の頭と終わり", b)


def chapter_ruby():
    b = "<h1>四　ルビ</h1>\n"
    b += note("この章では、親の字より長いルビと、行の終わりのルビを確かめます。",
              "ルビが親の字より長いときは、となりがルビのないかなであれば、ルビの字一つ分までかなの上にかかります。",
              "それでも余るときは、親の字の前後が空きます。ルビが行をまたいで切れないことも見ます。")
    b += '<p>短い親に長いルビ：<ruby>柊<rt>ひいらぎ</rt></ruby>のとなりは、かなです。</p>\n'
    b += '<p>となりが漢字：漢字<ruby>柊<rt>ひいらぎ</rt></ruby>漢字の前後が空きます。</p>\n'
    b += '<p>二字の親：<ruby>紫陽花<rt>あじさい</rt></ruby>と<ruby>向日葵<rt>ひまわり</rt></ruby>。</p>\n'
    b += '<p>ルビが続く：<ruby>春<rt>はる</rt></ruby><ruby>夏<rt>なつ</rt></ruby><ruby>秋<rt>あき</rt></ruby><ruby>冬<rt>ふゆ</rt></ruby>。</p>\n'
    b += note("行の終わりのルビ：一字ずつ長さを変えてあります。どこかの段落で、ルビの付いた字が行の終わりに来ます。")
    for n in range(26, 38):
        b += f"<p>{fill(n)}<ruby>景色<rt>けしき</rt></ruby>を見る。</p>\n"
    return xhtml("ルビ", b)


def chapter_misc():
    b = "<h1>五　上付き、下付き、表、小さい画像</h1>\n"
    b += note("この章では、めったに出てこない組み方をまとめて確かめます。")
    b += '<p>上付き：十の二乗は十<sup>二</sup>と書きます。CSS の指定でも<span class="super">上</span>に寄ります。</p>\n'
    b += '<p>下付き：水は H<sub>2</sub>O と書きます。CSS の指定でも<span class="sub">下</span>に寄ります。</p>\n'
    b += "<p>上付きと下付きは、本文の六割ほどの大きさで、行の中で片側に寄って見えれば正しい表示です。</p>\n"
    b += note("表：一つの行が一つの段落になり、欄の間が一字分空きます。見出しの欄は太字です。")
    b += ("<table><tr><th>項目</th><th>内容</th></tr>"
          "<tr><td>大きさ</td><td>三十四</td></tr>"
          "<tr><td>行間</td><td>百七十五</td></tr></table>\n")
    b += note("外字：下の文の、ひし形の印が、ほかの字と同じ大きさで並んでいれば正しい表示です。")
    b += '<p>この印<img class="gaiji" src="gaiji.png" alt="印"/>は、一字分の画像です。</p>\n'
    return xhtml("いろいろ", b)


def chapter_picture():
    b = "<h1>六　挿絵</h1>\n"
    b += note("次のページは、一ページを使う挿絵です。枠、丸、三角、灰色の帯が、画面に収まって見えれば正しい表示です。")
    b += '<div><img src="picture.png" alt="図"/></div>\n'
    b += "<p>挿絵のあとの文です。</p>\n"
    return xhtml("挿絵", b)


def chapter_unsupported():
    b = "<h1>七　表示しない画像</h1>\n"
    b += note("この章には、本ファームウェアが描かない形式（一画素の GIF）の画像があります。",
              "画像は飛ばされ、文だけが表示されれば正しい表示です。空のページは出ません。")
    b += '<div><img src="spacer.gif" alt=""/></div>\n'
    b += "<p>画像のあとの文です。この文が見えていれば確認は終わりです。</p>\n"
    return xhtml("表示しない画像", b)


def chapter_horizontal():
    b = "<h1>八　横書きでの確認</h1>\n"
    b += note("横書きでも確かめるときは、読書中に下の端から上へスワイプして文字の設定を開き、「組み方」を「横書き」にしてください。",
              "同じ本が横書きで組み直されます。横書きでは、ぶら下げは右の余白に出ます。余白が「狭い」でもぶら下げます。",
              "確かめ終わったら「本の指定」に戻してください。")
    return xhtml("横書き", b)


CHAPTERS = [
    ("title", "扉", chapter_title_page),
    ("emphasis", "一　傍点", chapter_emphasis),
    ("hanging", "二　ぶら下げ", chapter_hanging),
    ("kinsoku", "三　行の頭と終わりの決まり", chapter_kinsoku),
    ("ruby", "四　ルビ", chapter_ruby),
    ("misc", "五　上付き、下付き、表、小さい画像", chapter_misc),
    ("picture", "六　挿絵", chapter_picture),
    ("unsupported", "七　表示しない画像", chapter_unsupported),
    ("horizontal", "八　横書きでの確認", chapter_horizontal),
]


def opf():
    items = ['<item id="nav" href="nav.xhtml" media-type="application/xhtml+xml" properties="nav"/>',
             '<item id="css" href="style.css" media-type="text/css"/>',
             '<item id="img-picture" href="picture.png" media-type="image/png"/>',
             '<item id="img-gaiji" href="gaiji.png" media-type="image/png"/>',
             '<item id="img-spacer" href="spacer.gif" media-type="image/gif"/>']
    spine = []
    for key, _, _ in CHAPTERS:
        items.append(f'<item id="{key}" href="{key}.xhtml" media-type="application/xhtml+xml"/>')
        spine.append(f'<itemref idref="{key}"/>')
    nl = "\n    "
    return f"""<?xml version="1.0" encoding="UTF-8"?>
<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="bookid" xml:lang="ja">
  <metadata xmlns:dc="http://purl.org/dc/elements/1.1/">
    <dc:identifier id="bookid">{BOOK_ID}</dc:identifier>
    <dc:title>{TITLE}</dc:title>
    <dc:creator>{AUTHOR}</dc:creator>
    <dc:language>ja</dc:language>
    <meta property="dcterms:modified">2026-12-26T00:00:00Z</meta>
  </metadata>
  <manifest>
    {nl.join(items)}
  </manifest>
  <spine page-progression-direction="rtl">
    {nl.join(spine)}
  </spine>
</package>
"""


def nav():
    entries = "\n".join(f'<li><a href="{key}.xhtml">{label}</a></li>' for key, label, _ in CHAPTERS)
    return f"""<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE html>
<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops" xml:lang="ja" lang="ja">
<head><meta charset="UTF-8"/><title>目次</title></head>
<body>
<nav epub:type="toc" id="toc"><h1>目次</h1><ol>
{entries}
</ol></nav>
</body>
</html>
"""


CONTAINER = """<?xml version="1.0" encoding="UTF-8"?>
<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">
  <rootfiles><rootfile full-path="OEBPS/content.opf" media-type="application/oebps-package+xml"/></rootfiles>
</container>
"""


def build(path):
    fixed = (2026, 12, 26, 0, 0, 0)  # the same bytes on every run

    def add(z, name, data, stored=False):
        info = zipfile.ZipInfo(name, fixed)
        info.compress_type = zipfile.ZIP_STORED if stored else zipfile.ZIP_DEFLATED
        z.writestr(info, data)

    with zipfile.ZipFile(path, "w") as z:
        add(z, "mimetype", "application/epub+zip", stored=True)  # first, not compressed
        add(z, "META-INF/container.xml", CONTAINER)
        add(z, "OEBPS/content.opf", opf())
        add(z, "OEBPS/nav.xhtml", nav())
        add(z, "OEBPS/style.css", CSS)
        add(z, "OEBPS/picture.png", full_page_picture())
        add(z, "OEBPS/gaiji.png", gaiji_picture())
        add(z, "OEBPS/spacer.gif", SPACER_GIF)
        for key, _, make in CHAPTERS:
            add(z, f"OEBPS/{key}.xhtml", make())


def main():
    out = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).with_name("cominkos-plus-typesetting-check.epub")
    build(out)
    print(f"wrote {out} ({out.stat().st_size} bytes)")


if __name__ == "__main__":
    main()
