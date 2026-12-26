#!/usr/bin/env python3
"""How gen_ui_font.py collects the large font's characters from the sources.

Run with the ESP-IDF Python (any Python 3 works; no Pillow needed):
  python -I test/host/ui_font_collect_test.py
"""

import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "components" / "ui_font"))
import gen_ui_font as g  # noqa: E402

failures = 0
checks = 0


def check(ok, what):
    global failures, checks
    checks += 1
    if not ok:
        failures += 1
        print("FAIL:", what)


def literals(src):
    return list(g.string_literals(src))


SRC = r'''#include "ヘッダ.h"
  #  include <x.h>
// "行のコメント"
/* "ブロックの
    コメント" */
ESP_LOGW(TAG, "ログ%d", Count("中"));
ESP_RETURN_ON_ERROR(err, TAG, "戻り");
char c = '"'; int n = 1'000;
const char* a = u8"表示" "あ\n" "\x41";
auto r = R"x(生の"文字")x";
canvas.DrawTextIn(r, "閉じる", kInk);
#define LABEL "定義"
'''

found = literals(SRC)
shown = [s for s, ok in found if ok]
hidden = [s for s, ok in found if not ok]
check(shown == ["表示", "あ\n", "", '生の"文字"', "閉じる", "定義"], f"shown literals: {shown}")
check(hidden == ["ログ%d", "中", "戻り"], f"log/check literals: {hidden}")
check(not any("コメント" in s or "ヘッダ" in s for s, _ in found), "comments and includes skipped")

# Unbalanced parentheses do not leak a log context past the statement.
found = literals('ESP_LOGI(TAG, "a" ;\nDraw("見える");')
check(found[-1] == ("見える", True), f"resync after ';': {found}")

# The firmware's own sources: every non-ASCII character of the UI files is
# collected, the vendor drivers' log texts are not.
cps, files = g.collect_codepoints([ROOT / "main"])
check(len(files) > 50, f"source files read: {len(files)}")
for rel, text in [("main/ui/settings_screen.cc", "本棚のフォルダ"), ("main/shelf/shelf_view.cc", "充電中"),
                  ("main/viewer/comic_reader.cc", "このページは表示できません")]:
    check(all(ord(ch) in cps for ch in text), f"{rel}: {text} collected")
check(ord("暂") not in cps, "暂 (only in an ESP_LOGW of a vendor driver) not collected")
for c in g.base_codepoints():
    check(c < 0x80 or c in range(0xA0, 0x100) or 0x2010 <= c < 0x2040 or 0x2190 <= c < 0x2194
          or 0x25A0 <= c < 0x25D0, f"base set U+{c:04X}")
check(len(g.full_codepoints()) > 7000, "small size: full set")

print(f"ui_font_collect_test: {checks} checks, {failures} failures; "
      f"{len(cps)} non-ASCII characters from {len(files)} files")
sys.exit(1 if failures else 0)
