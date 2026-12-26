"""The home screen (recent books) looks as PNGs (docs/home-ja.md).

Usage (the ESP-IDF Python has Pillow), after build.cmd:
  C:\\Espressif\\tools\\python\\v6.1\\venv\\Scripts\\python.exe -I test\\host\\home_look_png.py

1. Covers from image/sample/free/ only (pictures made by an AI agent; not
   committed; no other image is used): 18 variants (3 pictures x 6 crops,
   some mirrored), each as the device would have them:
     thumb_NN.pgm  200 x 280, 16 levels (the bookshelf's thumbnail)
     big_NN.pgm    300 x 420, 16 levels (the large cover, stage 4)
     small_NN.pgm  100 x 140, 16 levels, made from the picture directly (to
                   compare with the half-size one made from the thumbnail)
   Without image/sample/free/, home_sample.exe draws gray patterns.
2. Runs build/home_sample.exe (main/shelf/home_view draws the screens as
   PGMs, "S2" as chosen; and its checks).
3. Writes into image/ui-sample/ (not committed): home_look_<case>.png,
   home_look_sheet.png (all of them, smaller) and home_look_thumbs_compare.png.
"""

import glob
import os
import subprocess
import sys

from PIL import Image, ImageDraw, ImageFont, ImageOps

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
BUILD = os.path.join(HERE, "build", "home")
COVERS = os.path.join(BUILD, "covers")
SCREENS = os.path.join(BUILD, "screens")
OUT = os.path.join(ROOT, "image", "ui-sample")
FREE = os.path.join(ROOT, "image", "sample", "free")
W, H = 684, 1216
PAPER = (200, 200, 200)
GAP = 16


def levels16(im):
    """16 even grays, Floyd-Steinberg, as the thumbnails are made."""
    palette = Image.new("P", (1, 1))
    entries = []
    for i in range(16):
        entries += [i * 17] * 3
    palette.putpalette(entries + [0] * (768 - len(entries)))
    q = im.convert("RGB").quantize(palette=palette, dither=Image.Dither.FLOYDSTEINBERG)
    return Image.frombytes("L", im.size, bytes(v * 17 for v in q.tobytes()))


def crop_variant(im, v):
    """Six 5:7 crops of one picture (top, middle, bottom; two mirrored)."""
    w, h = im.size
    cw = min(w, int(h * 5 / 7))
    ch = int(cw * 7 / 5)
    if ch > h:
        ch = h
        cw = int(ch * 5 / 7)
    place = v % 3
    x = (w - cw) // 2 if v < 3 else (w - cw) * (place % 2)
    y = (h - ch) * place // 2
    out = im.crop((x, y, x + cw, y + ch))
    return ImageOps.mirror(out) if v >= 3 else out


def make_covers():
    pictures = sorted(glob.glob(os.path.join(FREE, "*.png")))
    if not pictures:
        print(f"no {FREE}: gray patterns")
        return False
    os.makedirs(COVERS, exist_ok=True)
    n = 0
    for v in range(6):
        for p in pictures[:3]:
            src = ImageOps.autocontrast(Image.open(p).convert("L"), cutoff=0.5)
            page = crop_variant(src, v)
            levels16(page.resize((200, 280), Image.LANCZOS)).save(os.path.join(COVERS, f"thumb_{n:02d}.pgm"))
            levels16(page.resize((300, 420), Image.LANCZOS)).save(os.path.join(COVERS, f"big_{n:02d}.pgm"))
            levels16(page.resize((100, 140), Image.LANCZOS)).save(os.path.join(COVERS, f"small_{n:02d}.pgm"))
            n += 1
    print(f"{n} covers from {len(pictures[:3])} pictures")
    return True


def label(img, text, xy):
    ImageDraw.Draw(img).text(xy, text, fill=(0, 0, 0), font=ImageFont.load_default())


def main():
    exe = os.path.join(HERE, "build", "home_sample.exe")
    os.makedirs(SCREENS, exist_ok=True)
    for old in glob.glob(os.path.join(SCREENS, "*.pgm")):
        os.remove(old)  # screens of earlier runs (other names)
    os.makedirs(OUT, exist_ok=True)
    have = make_covers()
    run = subprocess.run([exe, SCREENS] + ([COVERS] if have else []), capture_output=True, text=True,
                         encoding="utf-8", errors="replace")
    print(run.stdout)
    if run.returncode != 0:
        print(run.stderr)
        sys.exit("home_sample.exe failed")
    names = sorted(os.path.basename(p)[:-4] for p in glob.glob(os.path.join(SCREENS, "home_*.pgm")))
    for old in glob.glob(os.path.join(OUT, "home_look_*.png")):
        os.remove(old)
    written = []
    for name in names:
        img = Image.open(os.path.join(SCREENS, name + ".pgm")).convert("RGB")
        page = Image.new("RGB", (W + 2 * GAP, H + 2 * GAP + 12), PAPER)
        page.paste(img, (GAP, GAP + 12))
        label(page, name[len("home_"):], (GAP, 4))
        path = os.path.join(OUT, "home_look_" + name[len("home_"):] + ".png")
        page.save(path, optimize=True)
        written.append(os.path.basename(path))

    # The sheet: every screen at 40 %, 5 a row.
    scale = 0.4
    cw, ch = int(W * scale), int(H * scale)
    cols = 5
    rows = (len(names) + cols - 1) // cols
    sheet = Image.new("RGB", (GAP + cols * (cw + GAP), GAP + rows * (ch + 20 + GAP)), PAPER)
    for i, name in enumerate(names):
        x = GAP + (i % cols) * (cw + GAP)
        y = GAP + (i // cols) * (ch + 20 + GAP)
        label(sheet, name[len("home_"):], (x, y))
        im = Image.open(os.path.join(SCREENS, name + ".pgm")).convert("RGB").resize((cw, ch), Image.LANCZOS)
        sheet.paste(im, (x, y + 16))
    sheet.save(os.path.join(OUT, "home_look_sheet.png"), optimize=True)
    written.append("home_look_sheet.png")

    # The small covers enlarged x4 (nearest): S2 made from the 200 x 280
    # thumbnail (as the screen does), and 100 x 140 from the picture (for scale).
    cmp_path = os.path.join(SCREENS, "compare.pgm")
    if os.path.exists(cmp_path):
        im = Image.open(cmp_path).convert("RGB")
        big = im.resize((im.width * 2, im.height * 2), Image.NEAREST)
        big.save(os.path.join(OUT, "home_look_thumbs_compare.png"), optimize=True)
        written.append("home_look_thumbs_compare.png")
    print(f"{len(written)} PNGs in {OUT}:")
    for w in written:
        print("  " + w)


if __name__ == "__main__":
    main()
