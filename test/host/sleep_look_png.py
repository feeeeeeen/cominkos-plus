"""The sleep and power-off screen looks as PNGs (docs/ui-ja.md).

Usage (the ESP-IDF Python has Pillow), after build.cmd:
  C:\\Espressif\\tools\\python\\v6.1\\venv\\Scripts\\python.exe -I test\\host\\sleep_look_png.py

1. Covers from image/sample/free/ only (pictures made by an AI agent; not
   committed; no other image is used): a light one (03.png, a comic page)
   and a dark one (01.png made dark: none of the three is dark), cropped to
   fill 684 x 1216 (the mark over the picture);
   sleep_screen_sample.exe draws a gray pattern when they are missing.
2. Runs build/sleep_screen_sample.exe (the screens as PGMs, and its checks).
3. Writes into image/ui-sample/ (not committed):
   sleep_look_badge_<look>_<light|dark>.png      sleep | power off, side by side
   sleep_look_picture_<look>_<dark|light>_<center|top>.png   the same
   sleep_look_badges_sheet.png    every mark: the bottom of each screen
   sleep_look_pictures_sheet.png  every picture screen, smaller
"""

import os
import subprocess
import sys

from PIL import Image, ImageDraw, ImageFont, ImageOps

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
BUILD = os.path.join(HERE, "build", "sleep_screen")
SCREENS = os.path.join(BUILD, "screens")
OUT = os.path.join(ROOT, "image", "ui-sample")
W, H = 684, 1216

BADGES = [("current", "Current"), ("a1", "A1"), ("a2", "A2"), ("b", "B"), ("c", "C"), ("d", "D")]
PICTURES = [("p0", "P0"), ("p1", "P1"), ("p2", "P2"), ("p3", "P3")]
GAP = 24
PAPER = (200, 200, 200)


def fit_page(path, dark):
    """A cover filling the screen (cropped, no margins): the mark is checked
    over the picture itself, the hardest case."""
    im = Image.open(path).convert("L")
    if dark:
        # A dark cover for the check: the page's tones pushed down.
        im = im.point(lambda v: int(v * 0.35))
    return ImageOps.fit(im, (W, H), Image.LANCZOS)


def make_covers():
    covers = []
    for name, dark in (("03.png", False), ("01.png", True)):
        src = os.path.join(ROOT, "image", "sample", "free", name)
        dst = os.path.join(BUILD, "cover_dark.pgm" if dark else "cover_light.pgm")
        if os.path.exists(src):
            fit_page(src, dark).save(dst)
            covers.append(dst)
        else:
            print(f"no {src}: the gray pattern")
            return []
    return covers


def screen(name):
    return Image.open(os.path.join(SCREENS, name + ".pgm")).convert("RGB")


def label(img, text, xy):
    ImageDraw.Draw(img).text(xy, text, fill=(0, 0, 0), font=ImageFont.load_default())


def pair(left, right, title):
    """Two screens side by side with a title line."""
    top = 28
    img = Image.new("RGB", (2 * W + 3 * GAP, H + top + GAP), PAPER)
    img.paste(left, (GAP, top))
    img.paste(right, (2 * GAP + W, top))
    label(img, title + "   (left: sleep, right: power off)", (GAP, 8))
    return img


def save(img, name):
    path = os.path.join(OUT, name)
    img.save(path, optimize=True)
    print("wrote", path)
    return name


def main():
    exe = os.path.join(HERE, "build", "sleep_screen_sample.exe")
    os.makedirs(SCREENS, exist_ok=True)
    os.makedirs(OUT, exist_ok=True)
    covers = make_covers()
    run = subprocess.run([exe, SCREENS] + covers)
    if run.returncode != 0:
        sys.exit("sleep_screen_sample.exe failed")
    written = []

    # One per look and cover, and the sheet of the marks: the bottom of each
    # screen at 70 % (the marks are small; the whole screens are in the pairs).
    crop_h, scale = 260, 0.7
    cell_w, cell_h = int(W * scale), int(crop_h * scale)
    cols = [("light", "sleep"), ("light", "off"), ("dark", "sleep"), ("dark", "off")]
    head = 24
    sheet = Image.new("RGB", (GAP + len(cols) * (cell_w + GAP), head + len(BADGES) * (cell_h + head + GAP)), PAPER)
    for c, (cover, state) in enumerate(cols):
        label(sheet, f"{cover} cover, {'power off' if state == 'off' else 'sleep'}", (GAP + c * (cell_w + GAP), 6))
    for r, (key, title) in enumerate(BADGES):
        for cover in ("light", "dark"):
            sleep = screen(f"badge_{key}_{cover}_sleep")
            off = screen(f"badge_{key}_{cover}_off")
            written.append(save(pair(sleep, off, f"{title}, {cover} cover"), f"sleep_look_badge_{key}_{cover}.png"))
        y = head + r * (cell_h + head + GAP)
        label(sheet, title, (GAP, y + 4))
        for c, (cover, state) in enumerate(cols):
            im = screen(f"badge_{key}_{cover}_{state}").crop((0, H - crop_h, W, H))
            sheet.paste(im.resize((cell_w, cell_h), Image.LANCZOS), (GAP + c * (cell_w + GAP), y + head))
    written.append(save(sheet, "sleep_look_badges_sheet.png"))

    # The picture screens: one per look, tone and position; the sheet at 30 %.
    scale = 0.3
    cell_w, cell_h = int(W * scale), int(H * scale)
    cols = [(tone, place, state) for tone in ("dark", "light") for place in ("center", "top") for state in ("sleep", "off")]
    sheet = Image.new("RGB", (GAP + len(cols) * (cell_w + 8) + GAP, head + len(PICTURES) * (cell_h + head + GAP)),
                      PAPER)
    for c, (tone, place, state) in enumerate(cols):
        x = GAP + c * (cell_w + 8) + (GAP if c >= 4 else 0)
        label(sheet, f"{tone} {place}", (x, 6))
        label(sheet, "power off" if state == "off" else "sleep", (x, 16))
    for r, (key, title) in enumerate(PICTURES):
        for tone in ("dark", "light"):
            for place in ("center", "top"):
                sleep = screen(f"picture_{key}_{tone}_{place}_sleep")
                off = screen(f"picture_{key}_{tone}_{place}_off")
                written.append(save(pair(sleep, off, f"{title}, {tone}, picture {place}"),
                                    f"sleep_look_picture_{key}_{tone}_{place}.png"))
        y = head + 8 + r * (cell_h + head + GAP)
        label(sheet, title, (GAP, y + 2))
        for c, (tone, place, state) in enumerate(cols):
            im = screen(f"picture_{key}_{tone}_{place}_{state}").resize((cell_w, cell_h), Image.LANCZOS)
            sheet.paste(im, (GAP + c * (cell_w + 8) + (GAP if c >= 4 else 0), y + head))
    written.append(save(sheet, "sleep_look_pictures_sheet.png"))

    # The chosen looks: B over the cover, P2 with the picture
    # at the centre, both drawn by the firmware's parts.
    for cover in ("light", "dark"):
        written.append(save(pair(screen(f"badge_b_{cover}_sleep"), screen(f"badge_b_{cover}_off"),
                                 f"Chosen: B, {cover} cover"), f"sleep_look_final_cover_{cover}.png"))
    for tone in ("dark", "light"):
        written.append(save(pair(screen(f"picture_p2_{tone}_center_sleep"), screen(f"picture_p2_{tone}_center_off"),
                                 f"Chosen: P2, {tone}"), f"sleep_look_final_picture_{tone}.png"))
    print(f"{len(written)} PNGs in {OUT}")


if __name__ == "__main__":
    main()
