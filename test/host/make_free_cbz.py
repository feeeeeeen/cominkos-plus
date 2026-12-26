"""Make small CBZs from the free sample images (image/sample/free/*.png).

Usage: python -I make_free_cbz.py OUT_DIR
Writes OUT_DIR/free_01.cbz, free_02.cbz, ... (one page each, the picture as
a JPEG), for the host tests that need books with different covers
(shelf_prep_test.exe). Only image/sample/free/ is used (the other pictures
under image/sample/ are not ours).
"""

import io
import os
import sys
import zipfile

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
FREE = os.path.join(HERE, "..", "..", "image", "sample", "free")


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    names = sorted(n for n in os.listdir(FREE) if n.lower().endswith(".png"))
    for i, name in enumerate(names, 1):
        im = Image.open(os.path.join(FREE, name)).convert("RGB")
        data = io.BytesIO()
        im.save(data, "JPEG", quality=90)
        path = os.path.join(out, "free_%02d.cbz" % i)
        with zipfile.ZipFile(path, "w", zipfile.ZIP_STORED) as z:
            z.writestr("001.jpg", data.getvalue())
        print("wrote", path)
    return 0


if __name__ == "__main__":
    sys.exit(main())
