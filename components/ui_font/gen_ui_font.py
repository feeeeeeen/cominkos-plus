#!/usr/bin/env python3
"""Generate one font of the built-in UI font (C++ source) from a TTF.

The UI font (components/ui_font/CMakeLists.txt) is LINE Seed JP, with BIZ
UDGothic for the characters it lacks (--fallback-ttf, drawn at the same
point size), in three fonts:

- large (32 px line) and largeBold: only the characters of the fixed UI
  text. They are collected at build time from the string literals of the
  firmware sources (--collect), plus ASCII, Latin-1, general punctuation
  and the arrows and shapes the UI draws. About 470 glyphs, about 50 KB
  each.
- small (24 px line): the full set used for text that comes from the SD
  card (book titles, folder names): ASCII, Latin-1, CJK punctuation, kana,
  half/full-width forms and JIS X 0208 Level 1 and 2 kanji, about 7,000
  glyphs, about 720 KB. The large fonts fall back to it for a character
  they lack.

Characters in neither font are left out (the firmware draws nothing and
advances).

Point size and baseline: the largest point size at which the ink of the
common characters (core_codepoints: ASCII with its descenders, kana, kanji,
full-width forms) fits the line, measured by drawing them; the baseline
centres that ink in the line. Fonts given to --fit-ttf are fitted together
(the large regular and bold, so they share one size and baseline). Rarer
glyphs that reach further (accented capitals) are drawn whole, a few
pixels above or below the line. A font's ascent and descent values are not
used: LINE Seed JP's are about 1.6 times its em, which would leave the
glyphs far smaller than the line.

Each glyph is cropped to its ink and stored with its own box (left of the
pen, top from the top of the line, width, height), so a glyph may be wider
than the line (W), and its advance is the font's own at the drawn size.
2 bits per pixel (4 coverage levels), 4 pixels per byte, leftmost pixel in
the top two bits, rows padded to whole bytes (ui_font_tables.h).

Run by CMake at build time; writes into the build directory only.

Usage:
  gen_ui_font.py --ttf TTF --cell PX --name NAME --out-dir DIR
                 [--fit-ttf TTF ...] [--fallback-ttf TTF]
                 [--collect DIR|FILE ...] [--exclude DIR|FILE ...]
Writes DIR/ui_font_NAME.cc (defines ui_font_data::k<Name>, declared in
components/ui_font/ui_font_tables.h) and DIR/ui_font_NAME.txt (the characters).
"""

import argparse
import re
from pathlib import Path

# ---------------------------------------------------------------------------
# Character sets


def _jis_kanji():
    """Unicode codepoints of JIS X 0208 Level 1 and 2 kanji (rows 16-84), via EUC-JP."""
    for row in range(16, 85):
        for col in range(1, 95):
            try:
                ch = bytes([row + 0xA0, col + 0xA0]).decode("euc_jp")
            except UnicodeDecodeError:
                continue
            if len(ch) == 1 and 0x3000 < ord(ch) <= 0xFFFD:
                yield ord(ch)


def base_codepoints():
    """Always in both sizes: ASCII, Latin-1, punctuation, UI arrows and shapes."""
    cps = set()
    cps.update(range(0x0020, 0x007F))   # ASCII
    cps.update(range(0x00A0, 0x0100))   # Latin-1 supplement
    cps.update(range(0x2010, 0x2040))   # general punctuation (dashes, quotes, ellipsis)
    cps.update(range(0x2190, 0x2194))   # arrows (UI)
    cps.update(range(0x25A0, 0x25D0))   # geometric shapes (UI)
    return cps


def full_codepoints():
    """The small size: everything a book title or folder name may need."""
    cps = base_codepoints()
    cps.update(range(0x3000, 0x3040))   # CJK symbols and punctuation
    cps.update(range(0x3041, 0x30A0))   # hiragana
    cps.update(range(0x30A0, 0x3100))   # katakana
    cps.update(range(0xFF00, 0xFFF0))   # half/full-width forms
    cps.update(_jis_kanji())
    return cps


# ---------------------------------------------------------------------------
# String literals of C/C++ sources

SOURCE_SUFFIXES = {".c", ".cc", ".cpp", ".h", ".hpp", ".inc"}

# Literals passed to these never reach the screen (logs, checks, printf).
_NOT_SHOWN = re.compile(
    r"^(ESP_(LOG|EARLY_LOG|DRAM_LOG)\w*|ESP_RETURN_ON_\w+|ESP_GOTO_ON_\w+|ESP_ERROR_CHECK\w*"
    r"|ESP_COMPILER_\w+|static_assert|_Static_assert|assert|printf|fprintf|puts|abort\w*)$")

_SIMPLE_ESCAPES = {"n": "\n", "t": "\t", "r": "\r", "0": "\0", "\\": "\\", "'": "'",
                   '"': '"', "?": "?", "a": "\a", "b": "\b", "f": "\f", "v": "\v"}


def _unescape(body):
    """C escapes in a string literal body (non-ASCII text is UTF-8 in the source)."""
    out = []
    i = 0
    while i < len(body):
        c = body[i]
        if c != "\\" or i + 1 >= len(body):
            out.append(c)
            i += 1
            continue
        e = body[i + 1]
        if e in "uU":
            n = 4 if e == "u" else 8
            digits = body[i + 2:i + 2 + n]
            try:
                out.append(chr(int(digits, 16)))
            except ValueError:
                pass
            i += 2 + n
        elif e == "x":
            m = re.match(r"[0-9a-fA-F]+", body[i + 2:])
            i += 2 + (len(m.group(0)) if m else 0)  # a byte: ASCII or part of UTF-8, skip
        elif e in "01234567":
            m = re.match(r"[0-7]{1,3}", body[i + 1:])
            i += 1 + len(m.group(0))
        else:
            out.append(_SIMPLE_ESCAPES.get(e, e))
            i += 2
    return "".join(out)


_TOKEN = re.compile(r"""
    (?P<nl>\n)
  | (?P<ws>[\ \t\r\f\v]+)
  | (?P<line_comment>//[^\n]*)
  | (?P<block_comment>/\*.*?(?:\*/|\Z))
  | (?P<raw>(?:u8|u|U|L)?R"(?P<delim>[^()\\\s]{0,16})\()
  | (?P<str>(?:u8|u|U|L)?"(?P<body>(?:\\.|[^"\\\n])*)"?)
  | (?P<chr>(?:u8|u|U|L)?'(?:\\.|[^'\\\n])*'?)
  | (?P<ident>[A-Za-z_]\w*)
  | (?P<num>\.?\d[\w.']*)
  | (?P<other>.)
""", re.S | re.X)
_INCLUDE = re.compile(r"[\ \t]*\#[\ \t]*include\b[^\n]*", re.X)


def string_literals(text):
    """Yield (literal, shown) for each string literal of C/C++ source text.

    Comments, character literals and #include lines are skipped. `shown` is
    False for literals inside a call to a log or check macro (_NOT_SHOWN),
    which never reach the screen.
    """
    pos, n = 0, len(text)
    calls = []          # name before each open '(' ("" when not a call)
    last_ident = ""
    line_start = True
    while pos < n:
        if line_start:
            m = _INCLUDE.match(text, pos)
            if m:
                pos = m.end()
                continue
        m = _TOKEN.match(text, pos)
        kind = m.lastgroup if m.lastgroup != "delim" and m.lastgroup != "body" else None
        if kind is None:
            kind = "raw" if m.group("raw") else "str"
        pos = m.end()
        if kind == "nl":
            line_start = True
            continue
        if kind in ("ws", "line_comment", "block_comment"):
            continue
        line_start = False
        if kind == "raw":
            close = ")" + m.group("delim") + '"'
            end = text.find(close, pos)
            end = n if end < 0 else end
            yield text[pos:end], not _hidden(calls)
            pos = end + len(close)
        elif kind == "str":
            yield _unescape(m.group("body")), not _hidden(calls)
        elif kind == "ident":
            last_ident = m.group(0)
            continue
        elif kind == "other":
            c = m.group(0)
            if c == "(":
                calls.append(last_ident)
            elif c == ")":
                if calls:
                    calls.pop()
            elif c in ";{}":
                calls.clear()   # resync after unbalanced macros
        last_ident = ""


def _hidden(calls):
    return any(_NOT_SHOWN.match(name) for name in calls if name)


def collect_codepoints(dirs, excludes=()):
    """Non-ASCII characters of the shown string literals under `dirs` (folders, or
    single files: on-screen text kept outside main/), and the files read."""
    cps = set()
    files = []
    excludes = [Path(e).resolve() for e in excludes]
    for d in dirs:
        d = Path(d)
        for path in [d] if d.is_file() else sorted(d.rglob("*")):
            if path.suffix.lower() not in SOURCE_SUFFIXES or not path.is_file():
                continue
            if any(e == path.resolve() or e in path.resolve().parents for e in excludes):
                continue
            files.append(path)
            text = path.read_bytes().decode("utf-8", errors="replace")
            for literal, shown in string_literals(text):
                if shown:
                    cps.update(ord(ch) for ch in literal if ord(ch) >= 0x80)
    cps.discard(0xFFFD)
    return cps, files


# ---------------------------------------------------------------------------
# Rasterising

REF_SIZE = 200  # point size for measuring ink extents


def core_codepoints(cps):
    """Characters whose ink sets the point size and the baseline: the ones the
    UI draws all the time (ASCII with its descenders, kana, kanji, full-width
    forms). Rarer glyphs that reach further (Latin-1 capitals with accents,
    some brackets) are still drawn whole, a few pixels outside the cell."""
    core = set(range(0x0021, 0x007F))
    core |= {c for c in cps if 0x3041 <= c < 0x3100 or 0x4E00 <= c < 0xA000 or 0xFF01 <= c < 0xFF5F}
    return core & set(cps)


def ink_extent(font, cps):
    """Highest ink above and lowest ink below the baseline over `cps`, in pixels."""
    top = bottom = 0
    for c in cps:
        x0, y0, x1, y1 = font.getbbox(chr(c), anchor="ls")
        if x1 > x0 and y1 > y0:
            top = max(top, -y0)
            bottom = max(bottom, y1)
    return top, bottom


def fit_size(ttfs, cell, core):
    """Largest point size at which the core ink (top + bottom) of every font in
    `ttfs` fits in `cell` pixels, and the baseline (from the top of the cell)
    that centres that ink. Regular and bold are fitted together, so both are
    drawn at one size on one baseline."""
    from PIL import ImageFont

    def extent(size):
        t = b = 0
        for ttf in ttfs:
            ft, fb = ink_extent(ImageFont.truetype(str(ttf), size=size), core)
            t, b = max(t, ft), max(b, fb)
        return t, b

    top, bottom = extent(REF_SIZE)
    size = max(4, int(cell * REF_SIZE / (top + bottom)) + 1)
    while size > 4:
        t, b = extent(size)
        if t + b <= cell:
            return size, t + (cell - t - b) // 2
        size -= 1
    raise SystemExit("cell too small")


def notdef_glyph(font):
    """The .notdef box as rasterise() draws it (U+E000, private use: in neither font)."""
    return rasterise(font, chr(0xE000))


def rasterise(font, ch):
    """One glyph cropped to its ink: (left, top, width, height, packed rows).

    left / top are from the pen position on the baseline. 2 bits per pixel
    (coverage 0..3), 4 pixels per byte, leftmost pixel in the top two bits,
    rows padded to whole bytes.
    """
    from PIL import Image, ImageDraw

    x0, y0, x1, y1 = font.getbbox(ch, anchor="ls")
    w, h = x1 - x0, y1 - y0
    if w <= 0 or h <= 0:
        return 0, 0, 0, 0, b""
    img = Image.new("L", (w, h), 0)
    ImageDraw.Draw(img).text((-x0, -y0), ch, font=font, fill=255, anchor="ls")
    data = img.tobytes()
    # Drop the rows and columns that round to no coverage at all.
    def ink(v):
        return (v * 3 + 127) // 255
    rows = [y for y in range(h) if any(ink(v) for v in data[y * w:(y + 1) * w])]
    cols = [x for x in range(w) if any(ink(data[y * w + x]) for y in range(h))]
    if not rows:
        return 0, 0, 0, 0, b""
    ty, by, lx, rx = rows[0], rows[-1] + 1, cols[0], cols[-1] + 1
    gw, gh = rx - lx, by - ty
    row_bytes = (gw + 3) // 4
    out = bytearray(row_bytes * gh)
    for y in range(gh):
        src = data[(ty + y) * w + lx:(ty + y) * w + rx]
        for x, v in enumerate(src):
            level = ink(v)
            if level:
                out[y * row_bytes + (x >> 2)] |= level << (6 - 2 * (x & 3))
    return x0 + lx, y0 + ty, gw, gh, bytes(out)


def _array(lines, ctype, name, values, per_line, fmt):
    lines.append(f"const {ctype} {name}[{len(values)}] = {{")
    for i in range(0, len(values), per_line):
        lines.append("    " + ",".join(fmt(v) for v in values[i:i + per_line]) + ",")
    lines.append("};")
    lines.append("")


def main():
    from PIL import ImageFont

    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--ttf", required=True, type=Path)
    ap.add_argument("--fallback-ttf", type=Path, default=None,
                    help="font for the characters --ttf lacks (drawn at the same point size)")
    ap.add_argument("--fit-ttf", type=Path, nargs="*", default=None,
                    help="fonts whose ink sets the point size (default --ttf): give the "
                         "regular and the bold to both, so they share one size and baseline")
    ap.add_argument("--cell", required=True, type=int)
    ap.add_argument("--name", required=True, help="large, largeBold or small")
    ap.add_argument("--out-dir", required=True, type=Path)
    ap.add_argument("--collect", nargs="*", default=None,
                    help="only the base set plus the characters of these sources' string literals "
                         "(folders, or single files)")
    ap.add_argument("--exclude", nargs="*", default=(), help="source folders not collected")
    args = ap.parse_args()

    ttf, cell, name = args.ttf, args.cell, args.name
    args.out_dir.mkdir(parents=True, exist_ok=True)

    if args.collect is not None:
        collected, files = collect_codepoints(args.collect, args.exclude)
        cps = base_codepoints() | collected
        source_note = f"base set and the string literals of {len(files)} source files"
    else:
        collected = set()
        cps = full_codepoints()
        source_note = "full set"
    cps = sorted(c for c in cps if c <= 0xFFFF)

    size, baseline = fit_size(args.fit_ttf or [ttf], cell, core_codepoints(cps))
    font = ImageFont.truetype(str(ttf), size=size)
    fallback = None
    if args.fallback_ttf is not None:
        fallback = ImageFont.truetype(str(args.fallback_ttf), size=font.size)
    notdef = notdef_glyph(font)
    fb_notdef = notdef_glyph(fallback) if fallback is not None else None

    kept, from_fallback, dropped, in_neither = [], [], [], []
    left, top, width, height, advance, offsets = [], [], [], [], [], []
    blob = bytearray()
    for cp in cps:
        ch = chr(cp)
        use = font
        glyph = rasterise(font, ch)
        if glyph == notdef and not ch.isspace():
            fb_glyph = rasterise(fallback, ch) if fallback is not None else None
            if fb_glyph is not None and fb_glyph != fb_notdef:
                use, glyph = fallback, fb_glyph
                from_fallback.append(cp)
            else:
                # In neither font: left out (the firmware draws nothing and
                # advances; ui_font.cc). The vendor drivers' Chinese log texts
                # are among them.
                (dropped if cp in collected else in_neither).append(cp)
                continue
        x, y, w, h, bits = glyph
        kept.append(cp)
        left.append(x)
        top.append(baseline + y)
        width.append(w)
        height.append(h)
        advance.append(max(0, min(255, int(round(use.getlength(ch))))))
        offsets.append(len(blob))
        blob += bits

    for values, what in ((left, "left"), (top, "top")):
        if min(values) < -128 or max(values) > 127:
            raise SystemExit(f"gen_ui_font: {name}: glyph {what} out of the int8 range")
    if max(width) > 255 or max(height) > 255:
        raise SystemExit(f"gen_ui_font: {name}: glyph wider or taller than 255 px")
    if dropped:
        # Codepoints, not characters: the build console may not be UTF-8.
        print(f"gen_ui_font: {name}: in no font, left out: " + " ".join(f"U+{c:04X}" for c in dropped))

    outside = sum(1 for t, h in zip(top, height) if h and (t < 0 or t + h > cell))
    wide = sum(1 for x, w in zip(left, width) if w and x + w > cell)
    ident = "k" + name[:1].upper() + name[1:]
    fb_note = (f", {len(from_fallback) + len(in_neither)} not in {ttf.name}: {len(from_fallback)} from "
               f"{args.fallback_ttf.name}, {len(in_neither) + len(dropped)} in neither (left out)" if fallback is not None else "")
    lines = [f"// Generated by components/ui_font/gen_ui_font.py from {ttf.name}"
             + (f" and {args.fallback_ttf.name}" if fallback is not None else "")
             + " (SIL OFL 1.1, see components/ui_font/source/). Do not edit.",
             f"// {name}: {len(kept)} glyphs ({source_note}{fb_note}), {cell}px cell, "
             f"point size {font.size}, baseline {baseline}.",
             '#include "ui_font_tables.h"', '', 'namespace ui_font_data {', '', 'namespace {', '']
    _array(lines, "uint16_t", "kCodepoints", kept, 12, lambda c: f"0x{c:04X}")
    _array(lines, "uint32_t", "kOffsets", offsets, 12, str)
    _array(lines, "uint8_t", "kAdvances", advance, 24, str)
    _array(lines, "int8_t", "kLeft", left, 24, str)
    _array(lines, "int8_t", "kTop", top, 24, str)
    _array(lines, "uint8_t", "kWidth", width, 24, str)
    _array(lines, "uint8_t", "kHeight", height, 24, str)
    _array(lines, "uint8_t", "kGlyphs", list(blob) or [0], 24, lambda b: f"0x{b:02X}")
    lines += ['} // namespace', '',
              f'extern const Font {ident} = {{',
              f'    {cell}, {baseline}, {len(kept)},',
              '    kCodepoints, kOffsets, kAdvances, kLeft, kTop, kWidth, kHeight, kGlyphs,',
              '};', '', '} // namespace ui_font_data', '']
    (args.out_dir / f"ui_font_{name}.cc").write_text("\n".join(lines), encoding="utf-8", newline="\n")
    (args.out_dir / f"ui_font_{name}.txt").write_text(
        "".join(chr(c) for c in kept if c >= 0x80) + "\n", encoding="utf-8", newline="\n")
    # codepoint 2 + offset 4 + advance, left, top, width, height 1 each
    total = len(blob) + 11 * len(kept)
    print(f"gen_ui_font: {name}: {len(kept)} glyphs{fb_note}, {cell}px cell, point size {font.size}, "
          f"baseline {baseline}, {total} bytes ({total // 1024} KiB, glyph bits {len(blob)}); "
          f"{outside} reach outside the cell vertically, {wide} wider than the cell; {source_note}")


if __name__ == "__main__":
    main()
