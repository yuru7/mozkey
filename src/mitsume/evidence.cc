// Copyright 2026 Mozkey contributors
// SPDX-License-Identifier: BSD-3-Clause

#include "mitsume/evidence.h"

#include <algorithm>
#include <cmath>
#include <string_view>

#include "base/util.h"

namespace mozc::mitsume {
namespace {

bool IsHiragana(char32_t ch) {
  return ch >= 0x3041 && ch <= 0x3096;
}

bool IsReadingDigit(char32_t ch) {
  return (ch >= U'0' && ch <= U'9') || (ch >= U'０' && ch <= U'９');
}

bool IsReadingPunctuation(char32_t ch) {
  // Ordinary Japanese prose, including incomplete quotations and clauses.
  constexpr std::u32string_view kAllowed =
      U"、。，．,.？！?!「」『』（）()・…‥〜～ 　";
  return kAllowed.find(ch) != std::u32string_view::npos;
}

}  // namespace

bool IsReadingLiteral(char32_t ch) {
  return IsReadingDigit(ch) || IsReadingPunctuation(ch);
}

bool ValidReading(std::string_view text) {
  if (text.empty() || text.size() > kMaxReading * 4 ||
      !Util::IsValidUtf8(text) || Util::CharsLen(text) > kMaxReading)
    return false;
  // Accept ordinary prose and intermediate numeric expressions without
  // validating number formats. A number or symbol sequence alone is not
  // eligible; the session still applies its existing privacy checks.
  bool has_hiragana = false;
  for (const char32_t ch : Util::Utf8ToUtf32(text)) {
    if (IsHiragana(ch)) {
      has_hiragana = true;
    } else if (ch != U'ー' && !IsReadingLiteral(ch)) {
      return false;
    }
  }
  return has_hiragana;
}

bool ValidSurfaces(const std::vector<std::string>& surfaces) {
  if (surfaces.size() < 2 || surfaces.size() > kMaxPaths) return false;
  for (auto it = surfaces.begin(); it != surfaces.end(); ++it) {
    if (it->empty() || it->size() > 4 * kMaxReading ||
        !Util::IsValidUtf8(*it) || Util::CharsLen(*it) > kMaxReading ||
        it->find_first_of("\0\r\n", 0, 3) != std::string::npos ||
        std::find(surfaces.begin(), it, *it) != it)
      return false;
  }
  return true;
}

bool Evidence::Matches(std::string_view key,
                       const std::vector<std::string>& expected) const {
  return reading == key && surfaces == expected &&
         scores.size() == surfaces.size() &&
         std::all_of(scores.begin(), scores.end(),
                     [](double x) { return std::isfinite(x); });
}
}  // namespace mozc::mitsume
