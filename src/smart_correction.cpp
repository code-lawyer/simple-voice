#include "smart_correction.hpp"
#include "recognition_text.hpp"
#include "utf8.hpp"

#include <algorithm>
#include <cstdint>
#include <cwctype>
#include <string>
#include <string_view>
#include <vector>

namespace {
using View = std::wstring_view;

bool IsHan(wchar_t c) { return c >= 0x4e00 && c <= 0x9fff; }
bool IsAsciiAlnum(wchar_t c) {
  return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z');
}
bool IsPunctOrSpace(wchar_t c) {
  return iswspace(c) || View(L"，。！？；：、,.!?;:…—").find(c) != View::npos;
}
bool IsDigitOrSensitive(wchar_t c) {
  return (c >= L'0' && c <= L'9') ||
         View(L"零〇一二三四五六七八九十百千万亿两几周星期礼拜不没别勿非未").find(c) != View::npos;
}

bool LiteralText(View text) {
  if (text.find_first_of(L"\\/:@#$%^&*+=_-~|<>\"'\x60[]{}()“”‘’「」『』《》.\r\n") != View::npos)
    return true;
  for (View marker : {L"文件名", L"目录名", L"变量", L"路径", L"命令", L"原话", L"账号", L"用户名", L"全名", L"后缀"})
    if (text.find(marker) != View::npos) return true;
  return false;
}

std::wstring ToLowerAscii(View s) {
  std::wstring out;
  out.reserve(s.size());
  for (wchar_t c : s) out.push_back(c >= L'A' && c <= L'Z' ? wchar_t(c + 32) : c);
  return out;
}

std::wstring Trim(View s) {
  size_t b = 0, e = s.size();
  while (b < e && IsPunctOrSpace(s[b])) ++b;
  while (e > b && IsPunctOrSpace(s[e - 1])) --e;
  return std::wstring(s.substr(b, e - b));
}

std::vector<std::wstring> ParseHints(const std::string& hints) {
  std::vector<std::wstring> out;
  const auto w = Utf8ToWide(hints);
  for (size_t i = 0; i < w.size();) {
    const auto sep = w.find_first_of(L",，、", i);
    const auto term = Trim(w.substr(i, sep == std::wstring::npos ? sep : sep - i));
    if (!term.empty()) out.push_back(ToLowerAscii(term));
    if (sep == std::wstring::npos) break;
    i = sep + 1;
  }
  return out;
}

bool MatchesHint(View span, const std::vector<std::wstring>& hints) {
  if (hints.empty()) return false;
  const auto clean = ToLowerAscii(Trim(span));
  if (clean.empty()) return false;
  for (const auto& h : hints) {
    if (clean == h || (h.size() >= 2 && clean.find(h) != std::wstring::npos && clean.size() <= h.size() + 2))
      return true;
  }
  return false;
}

// Convert spoken Chinese digit strings ("八三一七", "零点二点零", "一千零五十") to
// canonical Arabic form to verify exact value-preserving ITN (preserving leading zeros).
bool ParseChineseDigitsExact(View s, std::wstring& out) {
  if (s.empty() || s.size() > 12) return false;
  static constexpr View kDigits = L"零一二三四五六七八九";
  out.clear();
  for (wchar_t c : s) {
    int d = (c == L'〇') ? 0 : static_cast<int>(kDigits.find(c));
    if (d < 0) return false;
    out.push_back(static_cast<wchar_t>(L'0' + d));
  }
  return true;
}

bool ParseChineseInteger(View s, long long& value, bool& has_unit) {
  if (s.empty()) return false;
  static constexpr View kDigits = L"零一二三四五六七八九";
  has_unit = false;
  for (wchar_t c : s) {
    if (View(L"十百千万").find(c) != View::npos) { has_unit = true; break; }
  }
  if (!has_unit) return false;
  long long total = 0, section = 0, digit = -1;
  int last_unit = 100000;
  bool seen_wan = false;
  bool saw_zero = false;
  for (wchar_t c : s) {
    int d = (c == L'〇') ? 0 : (c == L'两' ? 2 : static_cast<int>(kDigits.find(c)));
    if (d >= 0) {
      if (d == 0) {
        if (digit >= 0) return false;
        saw_zero = true;
      } else {
        if (digit >= 0) return false; // reject consecutive digits like "一二百"
        digit = d;
      }
    } else if (c == L'十') {
      if (last_unit <= 10) return false;
      section += (digit < 0 ? 1 : digit) * 10;
      digit = -1; last_unit = 10; saw_zero = false;
    } else if (c == L'百') {
      if (digit < 0 || last_unit <= 100) return false;
      section += digit * 100;
      digit = -1; last_unit = 100; saw_zero = false;
    } else if (c == L'千') {
      if (digit < 0 || last_unit <= 1000) return false;
      section += digit * 1000;
      digit = -1; last_unit = 1000; saw_zero = false;
    } else if (c == L'万') {
      if (seen_wan) return false;
      seen_wan = true;
      section += (digit < 0 ? 0 : digit);
      if (section > 100000LL) return false;
      total += (section == 0 ? 1 : section) * 10000;
      section = 0; digit = -1; last_unit = 10000; saw_zero = false;
    } else {
      return false;
    }
  }
  // Reject colloquial shorthand like "一千五" (1500 != 1005) or "一百二" (120 != 102)
  // unless preceded by 十 or explicit 零 (e.g. "一千零五" -> 1005, "二十五" -> 25).
  if (digit >= 0 && last_unit >= 100 && !saw_zero) return false;
  value = total + section + (digit < 0 ? 0 : digit);
  return true;
}

bool SpokenNumberMatchesArabic(View spoken_raw, View arabic_raw) {
  const auto spoken = Trim(spoken_raw);
  const auto arabic = Trim(arabic_raw);
  if (spoken.empty() || arabic.empty()) return false;
  // Split by "点" in spoken and "." in arabic (handles decimals and versions like 0.2.0)
  std::vector<std::wstring> sp_parts, ar_parts;
  for (size_t i = 0; i <= spoken.size();) {
    const auto p = spoken.find(L'点', i);
    sp_parts.emplace_back(spoken.substr(i, p == std::wstring::npos ? p : p - i));
    if (p == std::wstring::npos) break;
    i = p + 1;
  }
  for (size_t i = 0; i <= arabic.size();) {
    const auto p = arabic.find(L'.', i);
    ar_parts.emplace_back(arabic.substr(i, p == std::wstring::npos ? p : p - i));
    if (p == std::wstring::npos) break;
    i = p + 1;
  }
  if (sp_parts.size() != ar_parts.size()) return false;
  for (size_t k = 0; k < sp_parts.size(); ++k) {
    if (sp_parts[k].empty() || ar_parts[k].empty()) return false;
    for (wchar_t c : ar_parts[k]) if (c < L'0' || c > L'9') return false;
    std::wstring exact_digits;
    if (ParseChineseDigitsExact(sp_parts[k], exact_digits)) {
      if (exact_digits != ar_parts[k]) return false;
      continue;
    }
    if (k > 0) return false; // fractional/version parts after 点 must be digit-by-digit
    if (ar_parts[k].size() > 1 && ar_parts[k][0] == L'0') return false;
    long long sv = 0;
    bool has_unit = false;
    if (!ParseChineseInteger(sp_parts[k], sv, has_unit)) return false;
    long long av = 0;
    for (wchar_t c : ar_parts[k]) {
      if (av > 1000000000LL) return false;
      av = av * 10 + (c - L'0');
    }
    if (sv != av) return false;
  }
  return true;
}

bool HasSelfCorrectionCue(View span) {
  for (View cue : {L"啊不对", L"不对", L"哦不是", L"不是", L"说错了", L"打错了", L"念错了",
                   L"等一下", L"等下", L"算了", L"，不，", L"不，"}) {
    if (span.find(cue) != View::npos) return true;
  }
  return false;
}

bool IsPureFillerDeletion(View span) {
  // Strip punctuation/spaces and see if remaining text is a sequence of known oral fillers.
  std::wstring s;
  for (wchar_t c : span) if (!IsPunctOrSpace(c)) s.push_back(c);
  if (s.empty()) return true;
  static constexpr View kFillers[] = {
    L"怎么说呢", L"然后的话", L"就是那个", L"怎么讲",
    L"那个", L"就是", L"然后", L"嗯嗯", L"嗯", L"呃", L"啊"
  };
  size_t pos = 0;
  while (pos < s.size()) {
    bool matched = false;
    for (View f : kFillers) {
      if (s.compare(pos, f.size(), f) == 0) {
        pos += f.size();
        matched = true;
        break;
      }
    }
    if (!matched) return false;
  }
  return true;
}

bool IsEmphaticReduplication(View word) {
  auto check = [](View w) {
    for (View e : {L"真的", L"非常", L"特别", L"好好", L"慢慢", L"轻轻", L"常常", L"刚刚",
                   L"仅仅", L"天天", L"年年", L"人人", L"次次", L"看看", L"想想", L"试试", L"等等",
                   L"走走", L"说说", L"听听", L"问问", L"找找", L"渐渐", L"悄悄", L"明明", L"偏偏",
                   L"爸爸", L"妈妈", L"哥哥", L"姐姐", L"弟弟", L"妹妹", L"爷爷", L"奶奶", L"谢谢"}) {
      if (w == e) return true;
    }
    return false;
  };
  if (check(word)) return true;
  if (word.size() == 1) {
    const wchar_t pair[2] = {word[0], word[0]};
    if (check(View(pair, 2))) return true;
  }
  return false;
}

wchar_t TerminalModality(View s) {
  size_t e = s.size();
  while (e > 0 && iswspace(s[e - 1])) --e;
  if (!e) return 0;
  const wchar_t c = s[e - 1];
  if (c == L'？' || c == L'?') return L'?';
  if (c == L'！' || c == L'!') return L'!';
  if (c == L'。' || c == L'.') return L'.';
  return 0;
}

int CountNegations(View s) {
  int count = 0;
  static constexpr View kNeg[] = {L"千万别", L"不要", L"不能", L"没有", L"暂不", L"先不", L"绝不", L"别", L"勿"};
  for (size_t i = 0; i < s.size();) {
    bool hit = false;
    for (View n : kNeg) {
      if (s.compare(i, n.size(), n) == 0) {
        ++count;
        i += n.size();
        hit = true;
        break;
      }
    }
    if (!hit) ++i;
  }
  return count;
}

std::vector<std::wstring> ExtractAsciiWords(View s) {
  std::vector<std::wstring> words;
  for (size_t i = 0; i < s.size();) {
    if (!IsAsciiAlnum(s[i])) { ++i; continue; }
    const size_t start = i++;
    while (i < s.size() && IsAsciiAlnum(s[i])) ++i;
    words.emplace_back(s.substr(start, i - start));
  }
  return words;
}

struct Hunk {
  size_t a0, a1;
  size_t b0, b1;
};

bool AllPunctOrSpace(View s) {
  return std::all_of(s.begin(), s.end(), IsPunctOrSpace);
}

bool AllHan(View s) {
  return !s.empty() && std::all_of(s.begin(), s.end(), IsHan);
}

std::vector<Hunk> DiffHunks(View a, View b, const std::vector<std::wstring>& hints) {
  const size_t n = a.size(), m = b.size();
  const size_t cols = m + 1;
  std::vector<uint16_t> dp((n + 1) * cols, 0);
  for (size_t i = n; i-- > 0;) {
    for (size_t j = m; j-- > 0;) {
      dp[i * cols + j] = (a[i] == b[j])
          ? static_cast<uint16_t>(1 + dp[(i + 1) * cols + (j + 1)])
          : std::max(dp[(i + 1) * cols + j], dp[i * cols + (j + 1)]);
    }
  }
  std::vector<Hunk> hunks;
  size_t i = 0, j = 0;
  while (i < n || j < m) {
    if (i < n && j < m && a[i] == b[j]) {
      ++i; ++j; continue;
    }
    const size_t a0 = i, b0 = j;
    while (i < n || j < m) {
      if (i < n && j < m && a[i] == b[j]) break;
      if (i < n && (j == m || dp[(i + 1) * cols + j] >= dp[i * cols + (j + 1)])) ++i;
      else ++j;
    }
    // Only merge close hunks (gap <= 2) when the gap is pure punctuation/space,
    // or the combined span is a self-correction cue or a configured hotword.
    bool should_merge = false;
    if (!hunks.empty() && a0 - hunks.back().a1 <= 2 && b0 - hunks.back().b1 <= 2) {
      const View gap_a = a.substr(hunks.back().a1, a0 - hunks.back().a1);
      const View gap_b = b.substr(hunks.back().b1, b0 - hunks.back().b1);
      const View merged_a = a.substr(hunks.back().a0, i - hunks.back().a0);
      const View merged_b = b.substr(hunks.back().b0, j - hunks.back().b0);
      if (AllPunctOrSpace(gap_a) && AllPunctOrSpace(gap_b)) {
        should_merge = true;
      } else if (HasSelfCorrectionCue(merged_a) || MatchesHint(merged_b, hints)) {
        should_merge = true;
      }
    }
    if (should_merge) {
      hunks.back().a1 = i;
      hunks.back().b1 = j;
    } else {
      hunks.push_back({a0, i, b0, j});
    }
  }
  return hunks;
}

bool IsCoordConnector(wchar_t c) {
  return View(L"和与跟、及").find(c) != View::npos;
}

// Prevent merging two distinct homophone entities (e.g. 沈嘉祺 + 沈佳琪 -> 沈嘉祺 + 沈嘉祺,
// 张建国和张建军 -> 张建国和张建国, 张丽和张莉 -> 张丽和张丽).
bool DuplicatesExistingEntity(View original, View proposed, const Hunk& h,
                              const std::vector<std::wstring>& hints) {
  size_t ctx_a0 = h.a0, ctx_a1 = h.a1;
  size_t ctx_b0 = h.b0, ctx_b1 = h.b1;
  for (int k = 0; k < 2 && ctx_a0 > 0 && IsHan(original[ctx_a0 - 1]) && !IsCoordConnector(original[ctx_a0 - 1]); ++k) --ctx_a0;
  for (int k = 0; k < 2 && ctx_a1 < original.size() && IsHan(original[ctx_a1]) && !IsCoordConnector(original[ctx_a1]); ++k) ++ctx_a1;
  for (int k = 0; k < 2 && ctx_b0 > 0 && IsHan(proposed[ctx_b0 - 1]) && !IsCoordConnector(proposed[ctx_b0 - 1]); ++k) --ctx_b0;
  for (int k = 0; k < 2 && ctx_b1 < proposed.size() && IsHan(proposed[ctx_b1]) && !IsCoordConnector(proposed[ctx_b1]); ++k) ++ctx_b1;
  const View old_ctx = original.substr(ctx_a0, ctx_a1 - ctx_a0);
  const View new_ctx = proposed.substr(ctx_b0, ctx_b1 - ctx_b0);
  if (new_ctx.size() < 2 || old_ctx == new_ctx || MatchesHint(new_ctx, hints)) return false;
  const bool near_coord =
      (ctx_b0 > 0 && IsCoordConnector(proposed[ctx_b0 - 1])) ||
      (ctx_b1 < proposed.size() && IsCoordConnector(proposed[ctx_b1]));
  const size_t min_len = near_coord ? 2 : 3;
  for (size_t len = min_len; len <= std::min<size_t>(4, new_ctx.size()); ++len) {
    for (size_t off = 0; off + len <= new_ctx.size(); ++off) {
      const size_t abs_s = ctx_b0 + off;
      const size_t abs_e = abs_s + len;
      if (abs_e <= h.b0 || abs_s >= h.b1) continue; // must overlap the edit
      const View cand = proposed.substr(abs_s, len);
      if (!AllHan(cand) || MatchesHint(cand, hints)) continue;
      if (original.substr(0, ctx_a0).find(cand) != View::npos ||
          original.substr(ctx_a1).find(cand) != View::npos) {
        return true;
      }
    }
  }
  return false;
}

// Strip leading/trailing known oral fillers and punctuation from a pure deletion span,
// returning the remaining non-filler content (if any).
std::wstring StripOuterFillers(View span) {
  static constexpr View kFillers[] = {
    L"怎么说呢", L"然后的话", L"就是那个", L"怎么讲",
    L"那个", L"就是", L"然后", L"嗯嗯", L"嗯", L"呃", L"啊"
  };
  size_t b = 0, e = span.size();
  for (;;) {
    while (b < e && IsPunctOrSpace(span[b])) ++b;
    bool matched = false;
    for (View f : kFillers) {
      if (e - b >= f.size() && span.substr(b, f.size()) == f) {
        b += f.size();
        matched = true;
        break;
      }
    }
    if (!matched) break;
  }
  for (;;) {
    while (e > b && IsPunctOrSpace(span[e - 1])) --e;
    bool matched = false;
    for (View f : kFillers) {
      if (e - b >= f.size() && span.substr(e - f.size(), f.size()) == f) {
        e -= f.size();
        matched = true;
        break;
      }
    }
    if (!matched) break;
  }
  return std::wstring(span.substr(b, e - b));
}

std::string Escape(const std::string& value) {
  std::string result;
  for (char ch : value) {
    if (ch == '<') result += "&lt;";
    else if (ch == '>') result += "&gt;";
    else if (ch == '&') result += "&amp;";
    else result += ch;
  }
  return result;
}
}  // namespace

bool CanCorrect(const std::string& text) {
  return text.find_first_not_of(" \r\n\t") != std::string::npos &&
         !HasUnknownSpeech(text) && text.find('\0') == std::string::npos &&
         text.find("<|") == std::string::npos && WideToUtf8(Utf8ToWide(text)) == text;
}

bool MayChangeTranscript(const std::string& text) {
  if (!CanCorrect(text)) return false;
  const auto original = Utf8ToWide(text);
  if (LiteralText(original)) return false;
  // Skip trivial 1-2 character acknowledgments like "好。" / "行。".
  size_t content = 0;
  for (wchar_t c : original) if (!IsPunctOrSpace(c)) ++content;
  if (content < 3) {
    // Still allow adding a missing terminal period on a 1-2 char CJK reply if needed? No, leave 1-2 chars untouched.
    return false;
  }
  return true;
}

bool SafeCorrection(const std::string& source, const std::string& candidate, const std::string& hints_raw) {
  if (!CanCorrect(source) || !CanCorrect(candidate)) return false;
  if (source == candidate) return true;
  const auto original_str = Utf8ToWide(source);
  const auto proposed_str = Utf8ToWide(candidate);
  const View original = original_str;
  const View proposed = proposed_str;
  if (LiteralText(original)) return false;
  if (original.size() > 600 || proposed.size() > 640) return false;

  // Invariant 1: Terminal sentence modality must never flip (? <-> .).
  const wchar_t mod_a = TerminalModality(original);
  const wchar_t mod_b = TerminalModality(proposed);
  if ((mod_a == L'?') != (mod_b == L'?')) return false;
  if (mod_a == L'!' && mod_b == L'.') return false;

  // Invariant 2: Reject wild expansions or catastrophic shrinkage.
  const auto hints = ParseHints(hints_raw);
  const auto hunks = DiffHunks(original, proposed, hints);
  if (hunks.empty()) return true;

  size_t total_local_sub = 0;
  std::vector<std::wstring> allowed_removed_ascii;

  for (const auto& h : hunks) {
    const View old_span = original.substr(h.a0, h.a1 - h.a0);
    const View new_span = proposed.substr(h.b0, h.b1 - h.b0);

    // Case 1: Punctuation / spacing only hunk
    if (AllPunctOrSpace(old_span) && AllPunctOrSpace(new_span)) {
      // Never drop a comma immediately following a negation ("不要，提交代码" -> "不要提交代码").
      if (old_span.find(L'，') != View::npos && new_span.find(L'，') == View::npos) {
        const View before = original.substr(0, h.a0);
        if (before.size() >= 2 && (before.substr(before.size() - 2) == L"不要" ||
                                   before.substr(before.size() - 2) == L"不能" ||
                                   before.back() == L'别')) {
          return false;
        }
        // Never collapse list commas between single-char items ("一，二，三" -> "一二三").
        if (h.a0 > 0 && h.a1 < original.size() &&
            IsDigitOrSensitive(original[h.a0 - 1]) && IsDigitOrSensitive(original[h.a1])) {
          return false;
        }
      }
      continue;
    }

    // Case 2: Pure insertion of substantive characters is only allowed when
    // completing an explicit user hotword inside an ASCII token (e.g. "pyton" -> "Python").
    if (AllPunctOrSpace(old_span) && !AllPunctOrSpace(new_span)) {
      size_t eb0 = h.b0, eb1 = h.b1, ea0 = h.a0, ea1 = h.a1;
      while (eb0 > 0 && IsAsciiAlnum(proposed[eb0 - 1])) --eb0;
      while (eb1 < proposed.size() && IsAsciiAlnum(proposed[eb1])) ++eb1;
      while (ea0 > 0 && IsAsciiAlnum(original[ea0 - 1])) --ea0;
      while (ea1 < original.size() && IsAsciiAlnum(original[ea1])) ++ea1;
      const View expanded_new = proposed.substr(eb0, eb1 - eb0);
      const View expanded_old = original.substr(ea0, ea1 - ea0);
      if (!expanded_old.empty() && MatchesHint(expanded_new, hints) &&
          expanded_old.size() <= Trim(expanded_new).size() * 2 + 4) {
        for (auto& w : ExtractAsciiWords(expanded_old)) allowed_removed_ascii.push_back(std::move(w));
        continue;
      }
      return false;
    }

    // Case 3: Pure deletion (removing non-punct text, keeping at most punct)
    if (!AllPunctOrSpace(old_span) && AllPunctOrSpace(new_span)) {
      // 3a. Pure oral filler deletion ("嗯，", "呃，", "那个，", "就是那个", "怎么说呢")
      if (IsPureFillerDeletion(old_span)) {
        // If a negated clause preceded two commas ("不要改，嗯，再说"), keep a separator so clauses don't fuse.
        const bool had_left_comma = (h.a0 > 0 && original[h.a0 - 1] == L'，') || (!old_span.empty() && old_span.front() == L'，');
        const bool had_right_comma = (h.a1 < original.size() && original[h.a1] == L'，') || (!old_span.empty() && old_span.back() == L'，');
        const bool has_sep = (h.b0 > 0 && IsPunctOrSpace(proposed[h.b0 - 1])) ||
                             (h.b1 < proposed.size() && IsPunctOrSpace(proposed[h.b1])) ||
                             !new_span.empty();
        if (had_left_comma && had_right_comma && !has_sep && CountNegations(original.substr(0, h.a0)) > 0)
          return false;
        continue;
      }

      // 3b. Stutter repetition deletion at clause boundary ("我们我们" -> "我们",
      // or compound filler + stutter like "嗯，那个，我们我们" -> "我们"),
      // excluding emphatic/lexical AA reduplications ("真的真的", "好好学习", "爸爸来了").
      const auto rem = StripOuterFillers(old_span);
      const bool had_outer_sep = rem.size() < Trim(old_span).size() ||
          (!old_span.empty() && (IsPunctOrSpace(old_span.front()) || IsPunctOrSpace(old_span.back())));
      if (rem.size() >= 1 && rem.size() <= 4 && !IsEmphaticReduplication(rem) &&
          (rem.size() >= 2 || had_outer_sep)) {
        const bool dup_after = proposed.substr(h.b1).compare(0, rem.size(), rem) == 0;
        const bool boundary_after =
            (h.a0 == 0 || IsPunctOrSpace(original[h.a0 - 1]) || rem.size() < Trim(old_span).size());
        const bool dup_before = h.b0 >= rem.size() &&
                                proposed.substr(h.b0 - rem.size(), rem.size()) == rem;
        const bool boundary_before =
            h.a0 >= rem.size() &&
            (h.a0 == rem.size() || IsPunctOrSpace(original[h.a0 - rem.size() - 1]));
        if ((dup_after && boundary_after) || (dup_before && boundary_before)) continue;
      }

      // 3c. Explicit self-correction deletion ("周二，啊不对，改成" before "周三").
      // Never delete an unrelated preceding negation (like "千万别删，周二，啊不对，周三").
      if (HasSelfCorrectionCue(old_span) && h.b1 < proposed.size() && CountNegations(old_span) == 0) {
        if (proposed.size() >= 3 && old_span.size() <= 32) {
          for (auto& w : ExtractAsciiWords(old_span)) allowed_removed_ascii.push_back(std::move(w));
          continue;
        }
      }
      return false;
    }

    // Case 4: Substitution (both old_span and new_span have substantive characters)
    // 4a. Self-correction reorder/condensation ("三张票，不，订两张" -> "两张票", "蓝色，算了，还是用灰色" -> "灰色")
    if (HasSelfCorrectionCue(old_span)) {
      bool all_from_old = true;
      for (wchar_t c : new_span) {
        if (!IsPunctOrSpace(c) && old_span.find(c) == View::npos) {
          all_from_old = false;
          break;
        }
      }
      if (all_from_old && old_span.size() <= 36 && CountNegations(new_span) >= CountNegations(old_span)) {
        for (auto& w : ExtractAsciiWords(old_span)) allowed_removed_ascii.push_back(std::move(w));
        continue;
      }
      return false;
    }

    // 4b. Explicit user hotword replacement ("扣得克斯" -> "Codex", "codex" -> "Codex", "派森" -> "Python")
    {
      size_t eb0 = h.b0, eb1 = h.b1, ea0 = h.a0, ea1 = h.a1;
      while (eb0 > 0 && IsAsciiAlnum(proposed[eb0 - 1])) --eb0;
      while (eb1 < proposed.size() && IsAsciiAlnum(proposed[eb1])) ++eb1;
      while (ea0 > 0 && IsAsciiAlnum(original[ea0 - 1])) --ea0;
      while (ea1 < original.size() && IsAsciiAlnum(original[ea1])) ++ea1;
      const View expanded_new = proposed.substr(eb0, eb1 - eb0);
      const View expanded_old = original.substr(ea0, ea1 - ea0);
      if ((MatchesHint(new_span, hints) && old_span.size() <= Trim(new_span).size() * 2 + 4) ||
          (MatchesHint(expanded_new, hints) && expanded_old.size() <= Trim(expanded_new).size() * 2 + 4)) {
        for (auto& w : ExtractAsciiWords(expanded_old)) allowed_removed_ascii.push_back(std::move(w));
        continue;
      }
    }

    // 4c. Exact value-preserving spoken-number ITN ("八三一七" -> " 8317", "零点二点零" -> " 0.2.0")
    if (SpokenNumberMatchesArabic(old_span, new_span)) {
      continue;
    }

    // 4d. Local contextual CJK homophone / typo fix ("权现" -> "权限", "测式" -> "测试", "全线" -> "权限")
    const auto clean_old = Trim(old_span);
    const auto clean_new = Trim(new_span);
    // Require sentence context (>= 6 non-punct chars) so bare fragments like "全线不足" are not guessed.
    size_t content_len = 0;
    for (wchar_t c : original) if (!IsPunctOrSpace(c)) ++content_len;
    if (content_len >= 6 && AllHan(clean_old) && AllHan(clean_new) &&
        clean_old.size() == clean_new.size() && clean_old.size() <= 3) {
      // Never mutate numbers, weekdays, or negation characters via homophone substitution!
      bool touches_sensitive = false;
      for (wchar_t c : clean_old) if (IsDigitOrSensitive(c)) touches_sensitive = true;
      for (wchar_t c : clean_new) if (IsDigitOrSensitive(c)) touches_sensitive = true;
      if (touches_sensitive) return false;
      // Never merge or swap distinct co-occurring entities (e.g. 沈嘉祺 / 沈佳琪).
      if (DuplicatesExistingEntity(original, proposed, h, hints)) return false;
      total_local_sub += clean_old.size();
      continue;
    }

    // Anything else (ungrounded rewrite, hallucination, foreign language reply) is rejected!
    return false;
  }

  // Global Invariant 3: Bound total local CJK homophone substitutions
  if (total_local_sub > std::max<size_t>(2, original.size() / 6)) return false;

  // Global Invariant 4: Negations must never be dropped.
  if (CountNegations(proposed) < CountNegations(original)) return false;

  // Global Invariant 5: Every pre-existing Arabic number / ASCII identifier in original
  // (outside verified self-correction deletions or explicit hotword fixes) must survive verbatim.
  const auto orig_ascii = ExtractAsciiWords(original);
  if (!orig_ascii.empty()) {
    const auto prop_ascii = ExtractAsciiWords(proposed);
    for (const auto& token : orig_ascii) {
      const bool allowed_removed =
          std::find(allowed_removed_ascii.begin(), allowed_removed_ascii.end(), token) != allowed_removed_ascii.end();
      if (!allowed_removed &&
          std::find(prop_ascii.begin(), prop_ascii.end(), token) == prop_ascii.end()) {
        return false;
      }
    }
  }

  // Global Invariant 6: Never allow unprompted text expansion.
  if (proposed.size() > original.size() + 12 + hints.size() * 4) return false;
  return true;
}

std::string DictationPrompt(const std::string& text, const std::string& hints) {
  std::string prompt = "<|im_start|>system\n请将听写稿整理为通顺的文字，忠实保留用户的意图、专名、数字和否定表达。"
                       "只返回整理好的正文。<|im_end|>\n<|im_start|>user\n<scene>general</scene>\n";
  if (!hints.empty()) prompt += "<hotwords>" + Escape(hints) + "</hotwords>\n";
  return prompt + "<target_lang>英文</target_lang>\n<text>" + Escape(text) +
         "</text><|im_end|>\n<|im_start|>assistant\n<think>\n\n</think>\n<dictate>";
}
