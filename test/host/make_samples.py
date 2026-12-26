"""Make a synthetic test CBZ for page_view_cli (no third-party images).

Pages (stored out of order in the archive, to check the natural sort):
  page2.jpg    1400x2000 baseline JPEG, 4:2:0    -> JPEGDEC 1/2, area resize
  page10.jpg   2267x3153 progressive JPEG        -> lib/ProgressiveJpeg
  page1.png    800x1200  8-bit gray PNG          -> enlarged to the page
  page3.png    3000x1000 RGB PNG (wide spread)   -> fits by width
  page4.jpg    684x1216  baseline gray JPEG      -> exactly the page, no resize
  page5.webp   600x800   lossy WebP              -> enlarged to the page
  page6.webp   1400x2000 lossy WebP              -> shrunk while decoding (1/2)
  page7.webp   800x1200  lossless WebP (VP8L)    -> enlarged to the page
  page8.webp   1000x1400 lossy WebP, alpha       -> lower half see-through: white
  __MACOSX/._page1.png, .hidden.jpg, notes.txt   -> skipped

Each page has a 16-step gray ramp, thin lines and a frame, so the PGM
output shows orientation, tone and line handling at a glance.

Usage: python make_samples.py OUT.cbz
"""
import io
import sys
import zipfile

from PIL import Image, ImageDraw


def page(w, h, mode="L"):
    img = Image.new("L", (w, h), 255)
    d = ImageDraw.Draw(img)
    # Frame and a solid corner block at the top-left (orientation check).
    d.rectangle([0, 0, w - 1, h - 1], outline=0, width=max(2, w // 200))
    d.rectangle([w // 40, h // 40, w // 40 + w // 10, h // 40 + w // 10], fill=0)
    # 16-step ramp across the upper middle.
    top, bottom = h // 5, h // 5 + h // 8
    for i in range(16):
        x0 = w // 10 + i * (w * 8 // 10) // 16
        x1 = w // 10 + (i + 1) * (w * 8 // 10) // 16
        d.rectangle([x0, top, x1, bottom], fill=i * 17)
    # Fine lines of growing width, like text strokes and screen tones.
    for i in range(30):
        y = h // 2 + i * h // 80
        d.line([w // 10, y, w * 9 // 10, y], fill=0, width=1 + i // 10)
    for i in range(40):
        x = w // 10 + i * w // 60
        d.line([x, h * 3 // 4, x + w // 20, h * 9 // 10], fill=0, width=1)
    return img.convert(mode)


def page_with_alpha(w, h):
    """The test page, with its lower half see-through (shows white)."""
    img = page(w, h, "RGB").convert("RGBA")
    alpha = Image.new("L", (w, h), 255)
    ImageDraw.Draw(alpha).rectangle([0, h // 2, w - 1, h - 1], fill=0)
    img.putalpha(alpha)
    return img


def encode(img, fmt, **kw):
    buf = io.BytesIO()
    img.save(buf, fmt, **kw)
    return buf.getvalue()


def main(out):
    entries = [
        ("book/page10.jpg", encode(page(2267, 3153, "RGB"), "JPEG", quality=80, progressive=True)),
        ("book/page2.jpg", encode(page(1400, 2000, "RGB"), "JPEG", quality=85, subsampling=2)),
        ("book/page1.png", encode(page(800, 1200), "PNG")),
        ("book/page3.png", encode(page(3000, 1000, "RGB"), "PNG")),
        ("book/page4.jpg", encode(page(684, 1216), "JPEG", quality=90)),
        ("book/page5.webp", encode(page(600, 800, "RGB"), "WEBP", quality=80)),
        ("book/page6.webp", encode(page(1400, 2000, "RGB"), "WEBP", quality=80)),
        ("book/page7.webp", encode(page(800, 1200, "RGB"), "WEBP", lossless=True)),
        ("book/page8.webp", encode(page_with_alpha(1000, 1400), "WEBP", quality=80)),
        ("__MACOSX/book/._page1.png", b"\0" * 64),
        ("book/.hidden.jpg", b"\0" * 64),
        ("book/notes.txt", b"not a page"),
    ]
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
        for name, data in entries:
            z.writestr(name, data)
    print(f"wrote {out}: {len(entries)} entries")


if __name__ == "__main__":
    main(sys.argv[1])
