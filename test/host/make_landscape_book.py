"""Make a small CBZ for the 横表示 checks (render_test.exe).

Only the AI-made pictures in image/sample/free/ are used (docs/development-ja.md, 3.2): the
portrait pages as they are, and wide pages put together from them (two side
by side, a strip, a small one), so that every shape the landscape pages
handle comes up: portrait, wide, very wide, smaller than the screen, odd
sizes, PNG, baseline and progressive JPEG.

Usage (the ESP-IDF Python has Pillow):
  python -I test/host/make_landscape_book.py OUT.cbz
"""

import io
import os
import sys
import zipfile

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
FREE = os.path.join(HERE, "..", "..", "image", "sample", "free")


def load(name):
    return Image.open(os.path.join(FREE, name)).convert("L")


def encode(image, fmt, **kw):
    out = io.BytesIO()
    image.save(out, fmt, **kw)
    return out.getvalue()


def main():
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    a, b, c = load("01.png"), load("02.png"), load("03.png")
    spread = Image.new("L", (a.width + c.width, a.height), 255)
    spread.paste(c, (0, 0))
    spread.paste(a, (a.width, 0))
    strip = b.crop((0, 300, b.width, 300 + 241)).resize((1601, 241))
    small = spread.resize((611, 349))
    pages = [
        ("001.png", encode(a, "PNG")),                                        # portrait
        ("002.jpg", encode(spread, "JPEG", quality=85)),                      # wide (two pages)
        ("003.jpg", encode(b, "JPEG", quality=85, progressive=True)),         # portrait, progressive
        ("004.jpg", encode(spread.resize((2001, 1403)), "JPEG", quality=85,
                           progressive=True)),                                # wide, progressive, odd
        ("005.png", encode(strip, "PNG")),                                    # very wide strip
        ("006.png", encode(small, "PNG")),                                    # wide, smaller than the screen
        ("007.jpg", encode(c.resize((683, 1215)), "JPEG", quality=85)),       # portrait, odd
    ]
    with zipfile.ZipFile(sys.argv[1], "w", zipfile.ZIP_STORED) as z:
        for name, data in pages:
            z.writestr(name, data)
    print("wrote", sys.argv[1], len(pages), "pages")
    return 0


if __name__ == "__main__":
    sys.exit(main())
