/*
 * Kinsoku (line-breaking rules of JIS X 4051 / W3C JLREQ) for horizontal
 * lines and vertical columns.
 *
 * Adapted from crosspoint-jp (lib/Epub/Epub/Kinsoku.h, e38baec; MIT,
 * Copyright (c) 2025 Dave Allie, Copyright (c) 2025 aBER, Japanese
 * additions by zrn-ns; LICENSE-crosspoint-jp). Changes: namespace and
 * names, comments in English, adjustBreak() reads the words through an
 * accessor (the layout keeps them in its own items).
 *
 * Classes (JLREQ):
 *   line-start prohibited = cl-02 closing brackets, cl-03 hyphens, cl-04
 *     dividing punctuation, cl-05 middle dots and small kana, cl-06 full
 *     stops, cl-07 commas, cl-09 iteration marks, cl-10 prolonged sound
 *     mark, cl-12 postfixed abbreviations
 *   line-end prohibited = cl-01 opening brackets, cl-13 prefixed abbreviations
 *   inseparable = cl-08 (a run of the same character is not split)
 * Pushing out only (no oikomi); hanging punctuation is done in paragraph.cc
 * (docs/epub-ja.md 3.8).
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "utf8.h"
#include "vertical_text.h"

namespace epub {
namespace kinsoku {

/** @brief Must not start a line (column). */
inline constexpr bool IsLineStartProhibited(const uint32_t cp) {
  switch (cp) {
    // cl-06 / cl-07
    case 0x3001:  // 、
    case 0x3002:  // 。
    case 0xFF0C:  // ，
    case 0xFF0E:  // ．
    case 0xFF61:  // ｡
    case 0xFF64:  // ､
    case 0x002C:  // ,
    case 0x002E:  // .
    // cl-05
    case 0x30FB:  // ・
    case 0xFF1A:  // ：
    case 0xFF1B:  // ；
    case 0xFF65:  // ･
    case 0x003A:  // :
    case 0x003B:  // ;
    // cl-04
    case 0xFF01:  // ！
    case 0xFF1F:  // ？
    case 0x203C:  // ‼
    case 0x2047:  // ⁇
    case 0x2048:  // ⁈
    case 0x2049:  // ⁉
    case 0x0021:  // !
    case 0x003F:  // ?
    // cl-02
    case 0x3009:  // 〉
    case 0x300B:  // 》
    case 0x300D:  // 」
    case 0x300F:  // 』
    case 0x3011:  // 】
    case 0x3015:  // 〕
    case 0x3017:  // 〗
    case 0x3019:  // 〙
    case 0x301B:  // 〛
    case 0x301F:  // 〟
    case 0x2019:  // ’
    case 0x201D:  // ”
    case 0xFF09:  // ）
    case 0xFF3D:  // ］
    case 0xFF5D:  // ｝
    case 0xFF60:  // ｠
    case 0x00BB:  // »
    case 0x0029:  // )
    case 0x005D:  // ]
    case 0x007D:  // }
    // cl-03
    case 0x2010:  // ‐
    case 0x2013:  // –
    case 0x301C:  // 〜
    case 0x30A0:  // ゠
    case 0xFF5E:  // ～
    // cl-09
    case 0x3005:  // 々
    case 0x303B:  // 〻
    case 0x309D:  // ゝ
    case 0x309E:  // ゞ
    case 0x30FD:  // ヽ
    case 0x30FE:  // ヾ
    // cl-10
    case 0x30FC:  // ー
    case 0xFF70:  // ｰ
    // half-width voiced marks (stay with the kana before)
    case 0xFF9E:  // ﾞ
    case 0xFF9F:  // ﾟ
    // cl-12
    case 0x00B0:  // °
    case 0x2030:  // ‰
    case 0x2032:  // ′
    case 0x2033:  // ″
    case 0x2103:  // ℃
    case 0xFF05:  // ％
      return true;
    default:
      break;
  }
  // cl-05VerticalTextUtils::isSmallKana() と共有して
  // 2 つのリストが食い違わないようにする（ゎ ヮ ゕ ゖ ヵ ヶ、アイヌ語用小書きカナを含む）。
  return vertical::IsSmallKana(cp);
}

/** @brief Must not end a line (column). */
inline constexpr bool IsLineEndProhibited(const uint32_t cp) {
  switch (cp) {
    // cl-01
    case 0x3008:  // 〈
    case 0x300A:  // 《
    case 0x300C:  // 「
    case 0x300E:  // 『
    case 0x3010:  // 【
    case 0x3014:  // 〔
    case 0x3016:  // 〖
    case 0x3018:  // 〘
    case 0x301A:  // 〚
    case 0x301D:  // 〝
    case 0x2018:  // ‘
    case 0x201C:  // “
    case 0xFF08:  // （
    case 0xFF3B:  // ［
    case 0xFF5B:  // ｛
    case 0xFF5F:  // ｟
    case 0x00AB:  // «
    case 0x0028:  // (
    case 0x005B:  // [
    case 0x007B:  // {
    // cl-13
    case 0x0024:  // $
    case 0x00A3:  // £
    case 0x00A5:  // ¥
    case 0x20AC:  // €
    case 0x2116:  // №
    case 0x3012:  // 〒
    case 0xFFE5:  // ￥
      return true;
    default:
      return false;
  }
}

/** @brief cl-08: two of these in a row are not split ("……", "――"). */
inline constexpr bool IsInseparable(const uint32_t cp) {
  switch (cp) {
    case 0x2014:  // —
    case 0x2015:  // ―
    case 0x2025:  // ‥
    case 0x2026:  // …
    case 0x3033:  // 〳
    case 0x3034:  // 〴
    case 0x3035:  // 〵
      return true;
    default:
      return false;
  }
}

inline constexpr bool IsInseparablePair(const uint32_t tail, const uint32_t head) {
    return tail == head && IsInseparable(tail);
}

/** @brief Most words a break is pulled back by (a line of punctuation only stays as it is). */
inline constexpr int kMaxPullback = 6;

/**
 * @brief Move the break `breakAt` (index of the first word of the next line)
 *        back until no rule is broken: the next line's first character is not
 *        line-start prohibited, this line's last is not line-end prohibited,
 *        the two are not an inseparable pair, and the break is not inside a
 *        word that continues the previous one (`continues[i]`).
 * @param text accessor: text(i) returns the i-th word (std::string)
 * @return the new break, or `breakAt` when none within kMaxPullback words
 */
template <class TextAt>
size_t AdjustBreak(size_t count, TextAt text, const std::vector<bool>& continues, size_t breakAt, size_t lineStart) {
    if (breakAt >= count || breakAt <= lineStart + 1) return breakAt;
    size_t b = breakAt;
    for (int i = 0; i < kMaxPullback; ++i) {
        const uint32_t head = Utf8First(text(b));
        const uint32_t tail = Utf8Last(text(b - 1));
        const bool splitsWord = b < continues.size() && continues[b];
        if (!splitsWord && !IsLineStartProhibited(head) && !IsLineEndProhibited(tail) &&
            !IsInseparablePair(tail, head)) {
            return b;
        }
        if (b <= lineStart + 1) break;
        --b;
    }
    return breakAt;
}

}  // namespace kinsoku
}  // namespace epub
