"""EPUB pages as PNGs, to judge the look (EPUB stage E0, docs/epub-ja.md).

Usage (the ESP-IDF Python has Pillow), after build.cmd (or build_epub.cmd):
  C:\\Espressif\\tools\\python\\v6.1\\venv\\Scripts\\python.exe -I test\\host\\epub_look_png.py

Books: every *.epub in sample/ (put there by the user; not committed: their
text is not copied anywhere else, the pages go to image/ui-sample/ only).
Faces: LINE Seed JP (components/ui_font/source), and Noto Sans JP / Noto
Serif JP (Regular and Bold, the static files; not the variable ones, whose
default weight is 100) when the user's fonts/ has them. BIZ UDGothic is the
fallback for characters a face lacks.

For each face, book and setting, build/epub_sample.exe lists the pages; this
picks the first text pages, the page with the most ruby, a heading page and
an illustration page, has them drawn, and writes into image/ui-sample/:
  epub_look_<face>_<book>_<setting>_<kind>.png   one page each
  epub_look_<face>_sheet.png   the pages at 34 px (vertical and horizontal), smaller
  epub_look_<face>_sizes.png   one page per book at 28 / 34 / 40 px and two pitches
  epub_look_<face>_glyphs.png  the made-up glyph lines (epub_fixture.h) at 40 px,
                               with 'vert' (all / punctuation only / none), x2
  epub_look_<face>_ruby.png    lines with ruby from the books, x2
  epub_look_faces.png          the same pages in each face side by side
It also prints, per face and book, the characters the face lacks.

  --typeset   only the sheets of docs/epub-ja.md (emphasis
              marks, super- and subscripts, hanging punctuation, long ruby,
              small pictures, tables): the made-up chapters of epub_fixture.h
              in each face, vertical and horizontal, and the pages of the books
              that have emphasis marks or superscripts:
    epub_typeset_<face>.png          the made-up chapters (34 px, v and h)
    epub_typeset_<face>_books.png    book pages with marks / scripts (v34)
    epub_typeset_ruby.png            long ruby at ruby 50 / 60 % and pitch 150 / 175 %, x2
    epub_typeset_hang.png            hanging at the margins 狭い / 普通 (34 px, v), x2
"""

import os
import re
import subprocess
import sys
import tempfile

from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
EXE = os.path.join(HERE, "build", "epub_sample.exe")
OUT = os.path.join(ROOT, "image", "ui-sample")
SAMPLE = os.path.join(ROOT, "sample")
FONTS = os.path.join(ROOT, "components", "ui_font", "source")
REGULAR = os.path.join(FONTS, "LINESeedJP_A_TTF_Rg.ttf")
BOLD = os.path.join(FONTS, "LINESeedJP_A_TTF_Bd.ttf")
FALLBACK = os.path.join(FONTS, "BIZUDGothic-Regular.ttf")
USER_FONTS = os.path.join(ROOT, "fonts")
# name, regular, bold
FACES = [
    ("lineseed", REGULAR, BOLD),
    ("notosans", os.path.join(USER_FONTS, "Noto_Sans_JP", "static", "NotoSansJP-Regular.ttf"),
     os.path.join(USER_FONTS, "Noto_Sans_JP", "static", "NotoSansJP-Bold.ttf")),
    ("notoserif", os.path.join(USER_FONTS, "Noto_Serif_JP", "static", "NotoSerifJP-Regular.ttf"),
     os.path.join(USER_FONTS, "Noto_Serif_JP", "static", "NotoSerifJP-Bold.ttf")),
]
FACE = FACES[0]  # the face run() uses
W, H = 684, 1216
PAPER = (200, 200, 200)
GAP = 12

# Short names for the books (file names stay ASCII).
BOOK_IDS = [("NYARLATHOTEP", "nyar"), ("RED-HEADED", "akage")]

# name: (mode, size, pitch %, margins T,R,B,L)
SETTINGS = {
    "v28": ("v", 28, 175, "64,48,64,48"),
    "v34": ("v", 34, 175, "64,48,64,48"),
    "v40": ("v", 40, 175, "64,48,64,48"),
    "v34p160": ("v", 34, 160, "48,36,48,36"),
    "v34p200": ("v", 34, 200, "64,48,64,48"),
    "h28": ("h", 28, 175, "64,48,64,48"),
    "h34": ("h", 34, 175, "64,48,64,48"),
    "h40": ("h", 40, 175, "64,48,64,48"),
    "h34p160": ("h", 34, 160, "48,36,48,36"),
}


def book_id(path):
    name = os.path.basename(path)
    for key, short in BOOK_IDS:
        if key in name:
            return short
    return "kyoki" if name.startswith("\u72c2") else "book%d" % (abs(hash(name)) % 1000)


def font(size):
    try:
        return ImageFont.truetype(REGULAR, size)
    except OSError:
        return ImageFont.load_default()


def run(book, out_dir, setting, extra):
    mode, size, pitch, margins = SETTINGS[setting] if setting in SETTINGS else setting
    cmd = [EXE, book, out_dir, "--font", FACE[1], "--bold", FACE[2], "--fallback", FALLBACK, "--mode", mode,
           "--size", str(size), "--pitch", str(pitch), "--margins", margins] + extra
    r = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8")
    if r.returncode != 0:
        sys.exit("epub_sample failed: %s\n%s" % (r.stdout, r.stderr))
    return r.stdout


def list_pages(book, out_dir, setting):
    pages = []
    for line in run(book, out_dir, setting, ["--list"]).splitlines():
        m = re.match(r"page (\d+) spine (-?\d+) lines (\d+) chars (\d+) rubies (\d+) heading (\d) image (\d) "
                     r"rubybox (-?\d+) (-?\d+) (\d+) (\d+)(?: marks (\d+) scripts (\d+) pictures (\d+))?", line)
        if m:
            v = [int(x) if x is not None else 0 for x in m.groups()]
            pages.append(dict(index=v[0], spine=v[1], lines=v[2], chars=v[3], rubies=v[4], heading=v[5],
                              image=v[6], rubybox=tuple(v[7:11]), marks=v[11], scripts=v[12], pictures=v[13]))
    return pages


def pick(pages):
    """kind -> page: the first two full text pages, the most ruby, a heading, an illustration."""
    chosen = {}
    text = [p for p in pages if not p["image"] and p["chars"] > 0]
    full = [p for p in text if p["chars"] >= 150] or text
    if full:
        chosen["text1"] = full[0]
    if len(full) > 1:
        chosen["text2"] = full[1]
    ruby = max(text, key=lambda p: p["rubies"], default=None)
    if ruby and ruby["rubies"] > 0:
        chosen["ruby"] = ruby
    heads = [p for p in text if p["heading"]]
    if heads:
        chosen["heading"] = heads[min(1, len(heads) - 1)]
    images = [p for p in pages if p["image"]]
    if images:
        chosen["image"] = images[min(1, len(images) - 1)]
    return chosen


def draw(book, out_dir, setting, indices, prefix, vert="all"):
    run(book, out_dir, setting, ["--pages", ",".join(str(i) for i in indices), "--prefix", prefix, "--vert", vert])
    return {i: Image.open(os.path.join(out_dir, "%s_p%03d.pgm" % (prefix, i))).convert("RGB") for i in indices}


def frame_page(img):
    """A thin line around the panel, so the paper edge shows on gray."""
    out = img.copy()
    ImageDraw.Draw(out).rectangle([0, 0, W - 1, H - 1], outline=(120, 120, 120))
    return out


def sheet(cells, columns, scale, title):
    """cells: [(label, image)]"""
    tw, th = int(W * scale), int(H * scale)
    rows = (len(cells) + columns - 1) // columns
    top = 40
    img = Image.new("RGB", (columns * (tw + GAP) + GAP, top + rows * (th + 30 + GAP) + GAP), PAPER)
    d = ImageDraw.Draw(img)
    d.text((GAP, 10), title, fill=(0, 0, 0), font=font(18))
    for k, (text, page) in enumerate(cells):
        x = GAP + (k % columns) * (tw + GAP)
        y = top + (k // columns) * (th + 30 + GAP)
        d.text((x, y), text, fill=(0, 0, 0), font=font(14 if len(text) * 7 < tw else 11))
        img.paste(frame_page(page).resize((tw, th), Image.LANCZOS), (x, y + 24))
    return img


def ruby_sheet(ruby_cells, fid):
    vertical = [c for c in ruby_cells if c[1].height > c[1].width]
    horizontal = [c for c in ruby_cells if c[1].height <= c[1].width]
    vw = sum(c.width + GAP for _, c in vertical) + GAP
    vh = max([c.height for _, c in vertical], default=0) + 40
    hh = sum(c.height + 30 for _, c in horizontal)
    hw = max([c.width for _, c in horizontal], default=0) + 2 * GAP
    img = Image.new("RGB", (max(vw, hw, 400), vh + hh + 60), PAPER)
    d = ImageDraw.Draw(img)
    d.text((GAP, 8), "Ruby lines from the books, x2 (labels: book, setting, page), " + fid, fill=(0, 0, 0),
           font=font(16))
    x = GAP
    for label, c in vertical:
        d.text((x, 34), label, fill=(0, 0, 0), font=font(11))
        img.paste(c, (x, 52))
        x += c.width + GAP
    y = vh + 40
    for label, c in horizontal:
        d.text((GAP, y), label, fill=(0, 0, 0), font=font(12))
        img.paste(c, (GAP, y + 18))
        y += c.height + 30
    return img


def glyph_sheet(tmp, fid):
    fixture = os.path.join(tmp, "fixture.epub")
    subprocess.run([EXE, "--fixture", fixture], check=True, capture_output=True)
    gl = ("v", 40, 175, "40,24,40,24")
    pages = list_pages(fixture, tmp, gl)
    glyph_page = next((p["index"] for p in pages if p["spine"] == 2), None)
    if glyph_page is None:
        return None
    crops = []
    for vert in ("all", "punct", "none"):
        img = draw(fixture, tmp, gl, [glyph_page], fid + "_glyph_" + vert, vert)[glyph_page]
        crop = img.crop((W - 24 - 9 * 70 - 8, 32, W - 16, 40 + 880))
        crops.append((vert, crop.resize((crop.width * 2, crop.height * 2), Image.NEAREST)))
    cw, ch = crops[0][1].size
    img = Image.new("RGB", (len(crops) * (cw + GAP) + GAP, ch + 90), PAPER)
    d = ImageDraw.Draw(img)
    d.text((GAP, 8), "Glyphs in vertical text at 40 px, x2, " + fid + ". Columns from the right: punctuation, "
           "brackets, long marks, small kana (2), tate-chu-yoko, Latin, symbols, ruby.", fill=(0, 0, 0), font=font(16))
    names = {"all": "vert: every substitute of the font", "punct": "vert: punctuation only (crosspoint-jp)",
             "none": "vert: none (fallback: turned / moved)"}
    for k, (vert, c) in enumerate(crops):
        x = GAP + k * (cw + GAP)
        d.text((x, 40), names[vert], fill=(0, 0, 0), font=font(16))
        img.paste(c, (x, 70))
    return img


def one_face(books, tmp, compare):
    """All the pictures of the current FACE; the pages to compare go into `compare`."""
    fid = FACE[0]
    main_cells, size_cells, ruby_cells = [], [], []
    for book in books:
        bid = book_id(book)
        stats = run(book, tmp, "v34", ["--stats"])
        m = re.search(r"missing: (\d+) distinct, (\d+) times; the fallback face has (\d+)", stats)
        v = re.search(r"chars: (\d+) distinct; (\d+) of them have a vert form", stats)
        lacks = " ".join(re.findall(r"missing (U\+[0-9A-F]+)", stats))
        print("%s %s: %s characters (%s with a vert form); lacks %s (%s times), fallback has %s: %s" % (
            fid, bid, v.group(1) if v else "?", v.group(2) if v else "?", m.group(1) if m else "?",
            m.group(2) if m else "?", m.group(3) if m else "?", lacks or "-"))
        for setting in SETTINGS:
            pages = list_pages(book, tmp, setting)
            chosen = pick(pages)
            # Size / pitch comparison: the first text page only; the full set at 34 px.
            if setting not in ("v34", "h34"):
                chosen = {k: p for k, p in chosen.items() if k in ("text1", "ruby")}
            if not chosen:
                continue
            imgs = draw(book, tmp, setting, sorted({p["index"] for p in chosen.values()}),
                        "%s_%s_%s" % (fid, bid, setting))
            for kind, p in chosen.items():
                img = imgs[p["index"]]
                img.save(os.path.join(OUT, "epub_look_%s_%s_%s_%s.png" % (fid, bid, setting, kind)))
                label = "%s %s %s (p%d)" % (bid, setting, kind, p["index"])
                if setting in ("v34", "h34"):
                    main_cells.append((label, img))
                    if kind in ("text1", "ruby"):
                        compare.setdefault((bid, setting, kind), []).append((fid, p["index"], img))
                if kind == "text1":
                    size_cells.append((label, img))
                if kind == "ruby" and setting in ("v34", "h34", "v40"):
                    x, y, w, h = p["rubybox"]
                    if w > 0:
                        crop = img.crop((max(0, x), max(0, y), min(W, x + w), min(H, y + h)))
                        ruby_cells.append((label, crop.resize((crop.width * 2, crop.height * 2), Image.NEAREST)))
    if main_cells:
        sheet(main_cells, 8, 0.33, "EPUB E0: pages at 34 px (v = vertical, h = horizontal), " + fid).save(
            os.path.join(OUT, "epub_look_%s_sheet.png" % fid))
    if size_cells:
        sheet(size_cells, 9, 0.30, "EPUB E0: sizes 28 / 34 / 40 px, pitch 160 / 175 / 200 %, first text page, " +
              fid).save(os.path.join(OUT, "epub_look_%s_sizes.png" % fid))
    if ruby_cells:
        ruby_sheet(ruby_cells, fid).save(os.path.join(OUT, "epub_look_%s_ruby.png" % fid))
    g = glyph_sheet(tmp, fid)
    if g:
        g.save(os.path.join(OUT, "epub_look_%s_glyphs.png" % fid))


FIXTURE_CHAPTERS = {5: "marks", 6: "inline", 7: "ruby2"}


def typeset(books, tmp):
    """The sheets of docs/epub-ja.md (see --typeset)."""
    global FACE
    fixture = os.path.join(tmp, "fixture.epub")
    subprocess.run([EXE, "--fixture", fixture], check=True, capture_output=True)
    faces = [f for f in FACES if os.path.exists(f[1])]
    ruby_cells, hang_cells = [], []
    for face in faces:
        FACE = face
        fid = face[0]
        cells = []
        for setting in ("v34", "h34"):
            pages = list_pages(fixture, tmp, setting)
            wanted = [p for p in pages if p["spine"] in FIXTURE_CHAPTERS and not p["image"]]
            imgs = draw(fixture, tmp, setting, [p["index"] for p in wanted], "%s_ts_%s" % (fid, setting))
            for p in wanted:
                name = "%s %s p%d" % (FIXTURE_CHAPTERS[p["spine"]], setting, p["index"])
                img = imgs[p["index"]]
                img.save(os.path.join(OUT, "epub_typeset_%s_%s_%s_p%d.png" % (
                    fid, setting, FIXTURE_CHAPTERS[p["spine"]], p["index"])))
                cells.append((name, img))
        sheet(cells, 6, 0.45, "Typesetting (docs/epub-ja.md), made-up text, " + fid).save(
            os.path.join(OUT, "epub_typeset_%s.png" % fid))
        # Long ruby: the ruby chapter's first lines at ruby 50 / 60 % and pitch 150 / 175 %.
        for ruby, pitch in ((50, 175), (60, 175), (60, 150)):
            for mode in ("v", "h"):
                st = (mode, 34, pitch, "64,48,64,48")
                pages = [p for p in list_pages(fixture, tmp, st) if p["spine"] == 7]
                if not pages:
                    continue
                idx = pages[0]["index"]
                run(fixture, tmp, st, ["--pages", str(idx), "--prefix", "%s_r%d_%d_%s" % (fid, ruby, pitch, mode),
                                       "--ruby", str(ruby)])
                img = Image.open(os.path.join(tmp, "%s_r%d_%d_%s_p%03d.pgm" % (fid, ruby, pitch, mode, idx))).convert("RGB")
                crop = img.crop((W - 48 - 4 * 60, 40, W - 20, 64 + 560)) if mode == "v" else img.crop((30, 40, W - 20, 64 + 4 * 60))
                ruby_cells.append(("%s ruby %d%% pitch %d%% %s" % (fid, ruby, pitch, mode),
                                   crop.resize((crop.width * 2, crop.height * 2), Image.NEAREST)))
        # Hanging: the second paragraph of the ruby chapter (many 、。) at 狭い and 普通.
        for margins, label in (("40,28,40,28", "narrow (no hanging)"), ("64,48,64,48", "normal")):
            st = ("v", 34, 175, margins)
            pages = [p for p in list_pages(fixture, tmp, st) if p["spine"] == 7]
            if not pages:
                continue
            idx = pages[0]["index"]
            prefix = "%s_hang_%s" % (fid, margins.split(",")[0])
            img = draw(fixture, tmp, st, [idx], prefix)[idx]
            bottom = H - int(margins.split(",")[2])
            crop = img.crop((0, bottom - 200, W, min(H, bottom + 60)))
            d = ImageDraw.Draw(crop)
            d.line([(0, 200), (W, 200)], fill=(255, 0, 0))  # the text area's end
            d.line([(0, 200 + int(margins.split(",")[2]) - 44), (W, 200 + int(margins.split(",")[2]) - 44)],
                   fill=(0, 0, 255))  # the status bar's tallest band starts here
            hang_cells.append(("%s %s" % (fid, label), crop.resize((crop.width * 2, crop.height * 2), Image.NEAREST)))
        # The books: pages with emphasis marks or super- / subscripts.
        book_cells = []
        for book in books:
            bid = book_id(book)
            for setting in ("v34", "h34"):
                pages = list_pages(book, tmp, setting)
                marked = [p for p in pages if p.get("marks", 0) > 0][:3]
                scripted = [p for p in pages if p.get("scripts", 0) > 0][:3]
                chosen = {p["index"]: p for p in marked + scripted}
                if not chosen:
                    continue
                imgs = draw(book, tmp, setting, sorted(chosen), "%s_%s_tsb_%s" % (fid, bid, setting))
                for i in sorted(chosen):
                    p = chosen[i]
                    kind = "marks %d" % p["marks"] if p["marks"] else "scripts %d" % p["scripts"]
                    imgs[i].save(os.path.join(OUT, "epub_typeset_%s_%s_%s_p%d.png" % (fid, bid, setting, i)))
                    book_cells.append(("%s %s p%d (%s)" % (bid, setting, i, kind), imgs[i]))
        if book_cells:
            sheet(book_cells, 6, 0.45, "Book pages with emphasis marks or superscripts, " + fid).save(
                os.path.join(OUT, "epub_typeset_%s_books.png" % fid))
    if ruby_cells:
        sheet_free(ruby_cells, "Long ruby: ruby 50 / 60 %, pitch 175 / 150 % (made-up text), x2").save(
            os.path.join(OUT, "epub_typeset_ruby.png"))
    if hang_cells:
        sheet_free(hang_cells, "Hanging: the column ends (red: the text area's end, blue: the status bar's tallest "
                   "band), x2").save(os.path.join(OUT, "epub_typeset_hang.png"))


def sheet_free(cells, title):
    """cells of any size, one after another in rows up to 2400 px wide."""
    rows, row, width = [], [], 0
    for c in cells:
        if row and width + c[1].width + GAP > 2400:
            rows.append(row)
            row, width = [], 0
        row.append(c)
        width += c[1].width + GAP
    if row:
        rows.append(row)
    total_w = max(sum(c[1].width + GAP for c in r) + GAP for r in rows)
    total_h = 40 + sum(max(c[1].height for c in r) + 30 + GAP for r in rows)
    img = Image.new("RGB", (total_w, total_h), PAPER)
    d = ImageDraw.Draw(img)
    d.text((GAP, 10), title, fill=(0, 0, 0), font=font(18))
    y = 40
    for r in rows:
        x = GAP
        for label, c in r:
            d.text((x, y), label, fill=(0, 0, 0), font=font(14))
            img.paste(c, (x, y + 22))
            x += c.width + GAP
        y += max(c.height for _, c in r) + 30 + GAP
    return img


def main():
    global FACE
    if not os.path.exists(EXE):
        sys.exit("build test\\host\\build.cmd first")
    books = sorted(os.path.join(SAMPLE, f) for f in os.listdir(SAMPLE) if f.endswith(".epub")) \
        if os.path.isdir(SAMPLE) else []
    os.makedirs(OUT, exist_ok=True)
    tmp = tempfile.mkdtemp(prefix="epub_look_")
    if "--typeset" in sys.argv[1:]:
        typeset(books, tmp)
        print("written to", OUT)
        return
    compare = {}
    faces = [f for f in FACES if os.path.exists(f[1])]
    for face in faces:
        FACE = face
        one_face(books, tmp, compare)
    # The same pages (by index: the faces may break pages a little apart), one row a page.
    if len(faces) > 1 and compare:
        cells = []
        for key in sorted(compare):
            for fid, index, img in compare[key]:
                cells.append(("%s: %s %s %s (p%d)" % (fid, key[0], key[1], key[2], index), img))
        sheet(cells, len(faces) * 2, 0.30, "EPUB E0: the faces side by side (%s), 34 px" %
              ", ".join(f[0] for f in faces)).save(os.path.join(OUT, "epub_look_faces.png"))
    print("written to", OUT)


if __name__ == "__main__":
    main()
