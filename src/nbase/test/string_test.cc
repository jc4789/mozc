// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// string.h の試験。Abseil の実物を動かして確かめた値をそのまま期待値にしている。
// 期待値の出どころが分かるように、節ごとに「何と比べたか」を書く。
#include <string>
#include <utility>
#include <vector>

#include "nbase/string.h"
#include "nbase/test/harness.h"

namespace {

using nbase::string_view;

// str_cat：数の書き方と符号、float の 6 桁。
// 期待値は absl::StrCat の出力（無作為な bit 列 2 万個で std::to_chars(general,6) と一致を確認済み）。
NBASE_TEST(str_cat_basics) {
  NBASE_EXPECT_STREQ(nbase::str_cat(), "");
  NBASE_EXPECT_STREQ(nbase::str_cat("abc"), "abc");
  NBASE_EXPECT_STREQ(nbase::str_cat("a", "b", "c"), "abc");
  NBASE_EXPECT_STREQ(nbase::str_cat(1, 2, 3), "123");
  NBASE_EXPECT_STREQ(nbase::str_cat(-42), "-42");
  NBASE_EXPECT_STREQ(nbase::str_cat(0), "0");
  NBASE_EXPECT_STREQ(nbase::str_cat(static_cast<int64_t>(-9223372036854775807LL - 1)),
                     "-9223372036854775808");
  NBASE_EXPECT_STREQ(nbase::str_cat(UINT64_MAX), "18446744073709551615");
  // bool は "1"/"0"。Abseil と同じ。
  NBASE_EXPECT_STREQ(nbase::str_cat(true), "1");
  NBASE_EXPECT_STREQ(nbase::str_cat(false), "0");
  // char は文字。Abseil は char を受け取らないので、ここは nbase の拡張。
  NBASE_EXPECT_STREQ(nbase::str_cat('x'), "x");
  NBASE_EXPECT_STREQ(nbase::str_cat("a", 'b', 1), "ab1");
  // nullptr は空文字列（Abseil の NullSafeStringView と同じ）。
  NBASE_EXPECT_STREQ(nbase::str_cat(static_cast<const char*>(nullptr)), "");
  // std::string と string_view の混在。
  const std::string owned = "owned";
  NBASE_EXPECT_STREQ(nbase::str_cat(owned, string_view("view")), "ownedview");
}

NBASE_TEST(str_cat_floats) {
  // Abseil の SixDigitsToBuffer と同じ 6 桁有効数字の %g。
  NBASE_EXPECT_STREQ(nbase::str_cat(1.0 / 3.0), "0.333333");
  NBASE_EXPECT_STREQ(nbase::str_cat(0.1), "0.1");
  NBASE_EXPECT_STREQ(nbase::str_cat(1e6), "1e+06");
  NBASE_EXPECT_STREQ(nbase::str_cat(1e-5), "1e-05");
  NBASE_EXPECT_STREQ(nbase::str_cat(123456789.0), "1.23457e+08");
  NBASE_EXPECT_STREQ(nbase::str_cat(-0.0), "-0");
  NBASE_EXPECT_STREQ(nbase::str_cat(1e100), "1e+100");
  NBASE_EXPECT_STREQ(nbase::str_cat(1.5f), "1.5");
  NBASE_EXPECT_STREQ(nbase::str_cat(1e-7), "1e-07");
}

NBASE_TEST(str_append_grows) {
  std::string s = "head";
  nbase::str_append(&s, ":", 1, 'x');
  NBASE_EXPECT_STREQ(s, "head:1x");
  nbase::str_append(&s);
  NBASE_EXPECT_STREQ(s, "head:1x");
  // 予約が足りていても中身が正しい事（大きさを数え直している為）。
  std::string big(100, 'a');
  nbase::str_append(&big, "b", 12);
  NBASE_EXPECT_EQ(big.size(), static_cast<size_t>(103));
  NBASE_EXPECT_TRUE(big.ends_with("b12"));
}

NBASE_TEST(str_join_basics) {
  NBASE_EXPECT_STREQ(nbase::str_join(std::vector<int>{1, 2, 3}, "-"), "1-2-3");
  NBASE_EXPECT_STREQ(nbase::str_join(std::vector<int>{}, "-"), "");
  NBASE_EXPECT_STREQ(nbase::str_join(std::vector<int>{7}, "-"), "7");
  // 空の要素も繋がる（Abseil と同じ）。
  NBASE_EXPECT_STREQ(nbase::str_join(std::vector<std::string>{"a", "", "b"}, "-"),
                     "a--b");
  NBASE_EXPECT_STREQ(nbase::str_join(std::vector<std::string>{"a", "b"}, ""), "ab");
  // 初期化子リスト。
  NBASE_EXPECT_STREQ(nbase::str_join({"a", "b", "c"}, ", "), "a, b, c");
  NBASE_EXPECT_STREQ(nbase::str_join({1, 2, 3}, "-"), "1-2-3");
}

NBASE_TEST(str_join_formatter) {
  // formatter は void(std::string*, const T&)。
  const auto bracketed = [](std::string* out, const std::string& s) {
    out->append("<");
    out->append(s);
    out->append(">");
  };
  NBASE_EXPECT_STREQ(
      nbase::str_join(std::vector<std::string>{"a", "b"}, ",", bracketed), "<a>,<b>");
  // 空の範囲では区切りも書かない。
  NBASE_EXPECT_STREQ(nbase::str_join(std::vector<std::string>{}, ",", bracketed), "");
  // stream_formatter は operator<< を使う。Abseil の StreamFormatter に当たる。
  NBASE_EXPECT_STREQ(
      nbase::str_join(std::vector<int>{1, 2}, ", ", nbase::stream_formatter()), "1, 2");
}

NBASE_TEST(str_contains_and_affixes) {
  NBASE_EXPECT_TRUE(nbase::str_contains("abc", "bc"));
  NBASE_EXPECT_FALSE(nbase::str_contains("abc", "d"));
  NBASE_EXPECT_TRUE(nbase::str_contains("abc", 'a'));
  NBASE_EXPECT_FALSE(nbase::str_contains("abc", 'z'));
  // 空の needle は常に一致する（string_view::find と同じ）。
  NBASE_EXPECT_TRUE(nbase::str_contains("abc", ""));
  NBASE_EXPECT_TRUE(nbase::str_contains("", ""));

  NBASE_EXPECT_TRUE(nbase::starts_with("abc", "ab"));
  NBASE_EXPECT_TRUE(nbase::starts_with("abc", ""));
  NBASE_EXPECT_TRUE(nbase::starts_with("", ""));
  NBASE_EXPECT_FALSE(nbase::starts_with("abc", "abcd"));
  NBASE_EXPECT_TRUE(nbase::ends_with("abc", "bc"));
  NBASE_EXPECT_TRUE(nbase::ends_with("abc", ""));
  NBASE_EXPECT_FALSE(nbase::ends_with("abc", "zbc"));
  NBASE_EXPECT_TRUE(nbase::equals_ignore_case("AbC", "aBc"));
  NBASE_EXPECT_FALSE(nbase::equals_ignore_case("AbC", "aBcd"));
}

NBASE_TEST(str_replace_all_semantics) {
  // 一度だけ走査する。置き換えた結果を置き換え直さない（"ab" → "bc"。 "cc" ではない）。
  NBASE_EXPECT_STREQ(nbase::str_replace_all("ab", {{"a", "b"}, {"b", "c"}}), "bc");
  // 同じ位置では先に見付かった物を使う（"aaa" に "aa"→"b" を当てると "ba"）。
  NBASE_EXPECT_STREQ(nbase::str_replace_all("aaa", {{"aa", "b"}}), "ba");
  // 空の左辺は無視する。
  NBASE_EXPECT_STREQ(nbase::str_replace_all("abc", {{"", "X"}}), "abc");
  // 表に無い文字はそのまま。
  NBASE_EXPECT_STREQ(nbase::str_replace_all("xyz", {{"a", "b"}}), "xyz");
  // 空の入力。
  NBASE_EXPECT_STREQ(nbase::str_replace_all("", {{"a", "b"}}), "");
  // 長さの違う置き換え。
  NBASE_EXPECT_STREQ(nbase::str_replace_all("a-b-c", {{"-", "--"}}), "a--b--c");
}

NBASE_TEST(strip_family) {
  NBASE_EXPECT_STREQ(nbase::strip_ascii_whitespace("  a b \t\n"), "a b");
  NBASE_EXPECT_STREQ(nbase::strip_ascii_whitespace("   "), "");
  NBASE_EXPECT_STREQ(nbase::strip_ascii_whitespace(""), "");
  NBASE_EXPECT_STREQ(nbase::strip_leading_ascii_whitespace("  ab  "), "ab  ");
  NBASE_EXPECT_STREQ(nbase::strip_trailing_ascii_whitespace("  ab  "), "  ab");
  // ASCII の空白だけ。全角の空白（U+3000）は落とさない。
  NBASE_EXPECT_EQ(nbase::strip_ascii_whitespace("\xE3\x80\x80").size(),
                  static_cast<size_t>(3));

  // cutset 版。
  NBASE_EXPECT_STREQ(nbase::strip("xxabcxx", "x"), "abc");
  NBASE_EXPECT_STREQ(nbase::strip("xyabcxy", "xy"), "abc");
  NBASE_EXPECT_STREQ(nbase::strip("abc", "x"), "abc");
  NBASE_EXPECT_STREQ(nbase::strip("xxx", "x"), "");

  NBASE_EXPECT_STREQ(nbase::strip_prefix("abcdef", "abc"), "def");
  NBASE_EXPECT_STREQ(nbase::strip_prefix("abcdef", "xyz"), "abcdef");
  NBASE_EXPECT_STREQ(nbase::strip_suffix("abcdef", "def"), "abc");
  NBASE_EXPECT_STREQ(nbase::strip_suffix("abcdef", "xyz"), "abcdef");

  string_view s = "abcdef";
  NBASE_EXPECT_TRUE(nbase::consume_prefix(&s, "abc"));
  NBASE_EXPECT_STREQ(s, "def");
  NBASE_EXPECT_FALSE(nbase::consume_prefix(&s, "abc"));
  NBASE_EXPECT_STREQ(s, "def");
  NBASE_EXPECT_TRUE(nbase::consume_suffix(&s, "ef"));
  NBASE_EXPECT_STREQ(s, "d");
  NBASE_EXPECT_FALSE(nbase::consume_suffix(&s, "ef"));
  NBASE_EXPECT_STREQ(s, "d");
}

NBASE_TEST(clipped_substr_clamps) {
  const string_view s = "abcdef";
  NBASE_EXPECT_STREQ(nbase::clipped_substr(s, 2), "cdef");
  NBASE_EXPECT_STREQ(nbase::clipped_substr(s, 2, 3), "cde");
  NBASE_EXPECT_STREQ(nbase::clipped_substr(s, 2, 100), "cdef");
  // 範囲外は空。substr と違って落ちない。
  NBASE_EXPECT_STREQ(nbase::clipped_substr(s, 6), "");
  NBASE_EXPECT_STREQ(nbase::clipped_substr(s, 100, 5), "");
  NBASE_EXPECT_STREQ(nbase::clipped_substr(s, 0, 0), "");
  NBASE_EXPECT_STREQ(nbase::clipped_substr("", 0), "");
}

NBASE_TEST(simple_atoi_matches_absl) {
  int v = -1;
  NBASE_EXPECT_TRUE(nbase::simple_atoi("123", &v));
  NBASE_EXPECT_EQ(v, 123);
  // 前後の空白と符号を受ける。
  NBASE_EXPECT_TRUE(nbase::simple_atoi("  -42  ", &v));
  NBASE_EXPECT_EQ(v, -42);
  NBASE_EXPECT_TRUE(nbase::simple_atoi("+7", &v));
  NBASE_EXPECT_EQ(v, 7);
  // 十進では 0x を読まない（読めた所までが入る）。
  NBASE_EXPECT_FALSE(nbase::simple_atoi("0x10", &v));
  NBASE_EXPECT_EQ(v, 0);
  // 後ろに残りがあれば false。但し読めた所までは入る。
  v = -1;
  NBASE_EXPECT_FALSE(nbase::simple_atoi("12x", &v));
  NBASE_EXPECT_EQ(v, 12);
  // 空と空白だけ。
  NBASE_EXPECT_FALSE(nbase::simple_atoi("", &v));
  NBASE_EXPECT_FALSE(nbase::simple_atoi("   ", &v));
  NBASE_EXPECT_FALSE(nbase::simple_atoi("+", &v));
  // 溢れは false で、端が入る。
  NBASE_EXPECT_FALSE(nbase::simple_atoi("99999999999999999999", &v));
  NBASE_EXPECT_EQ(v, 2147483647);
  NBASE_EXPECT_FALSE(nbase::simple_atoi("-99999999999999999999", &v));
  NBASE_EXPECT_EQ(v, -2147483647 - 1);
  // int64 の端。
  int64_t v64 = 0;
  NBASE_EXPECT_TRUE(nbase::simple_atoi("-9223372036854775808", &v64));
  NBASE_EXPECT_EQ(v64, INT64_MIN);
  NBASE_EXPECT_TRUE(nbase::simple_atoi("9223372036854775807", &v64));
  NBASE_EXPECT_EQ(v64, INT64_MAX);
}

NBASE_TEST(simple_hex_atoi_matches_absl) {
  int v = -1;
  NBASE_EXPECT_TRUE(nbase::simple_hex_atoi("ff", &v));
  NBASE_EXPECT_EQ(v, 255);
  // 0x の接頭辞を受ける。
  NBASE_EXPECT_TRUE(nbase::simple_hex_atoi("0xff", &v));
  NBASE_EXPECT_EQ(v, 255);
  NBASE_EXPECT_TRUE(nbase::simple_hex_atoi(" ff ", &v));
  NBASE_EXPECT_EQ(v, 255);
  NBASE_EXPECT_TRUE(nbase::simple_hex_atoi("FF", &v));
  NBASE_EXPECT_EQ(v, 255);
  // 十六進でない字が残れば false。
  NBASE_EXPECT_FALSE(nbase::simple_hex_atoi("ffg", &v));
  NBASE_EXPECT_EQ(v, 255);
  // 符号なしの型は '-' を受け取らない。
  uint32_t u = 0;
  NBASE_EXPECT_FALSE(nbase::simple_hex_atoi("-1", &u));
  NBASE_EXPECT_TRUE(nbase::simple_hex_atoi("+1", &u));
  NBASE_EXPECT_EQ(u, static_cast<uint32_t>(1));
}

NBASE_TEST(simple_atod_matches_absl) {
  double d = -1;
  NBASE_EXPECT_TRUE(nbase::simple_atod("1.5", &d));
  NBASE_EXPECT_EQ(d, 1.5);
  NBASE_EXPECT_TRUE(nbase::simple_atod("  -2.25 ", &d));
  NBASE_EXPECT_EQ(d, -2.25);
  NBASE_EXPECT_TRUE(nbase::simple_atod("+3", &d));
  NBASE_EXPECT_EQ(d, 3.0);
  // 十六進浮動小数（Abseil と同じく読む）。
  NBASE_EXPECT_TRUE(nbase::simple_atod("0x10", &d));
  NBASE_EXPECT_EQ(d, 16.0);
  NBASE_EXPECT_TRUE(nbase::simple_atod("0x1p3", &d));
  NBASE_EXPECT_EQ(d, 8.0);
  // 後ろに残りがあれば false。
  d = -1;
  NBASE_EXPECT_FALSE(nbase::simple_atod("12x", &d));
  NBASE_EXPECT_EQ(d, 12.0);
  // "+-" は受けない。
  NBASE_EXPECT_FALSE(nbase::simple_atod("+-0", &d));
  NBASE_EXPECT_FALSE(nbase::simple_atod("", &d));
  NBASE_EXPECT_FALSE(nbase::simple_atod("  ", &d));
  // 溢れは「読めた」で無限大（Abseil の SimpleAtod と同じ。from_chars とは違う）。
  NBASE_EXPECT_TRUE(nbase::simple_atod("1e400", &d));
  NBASE_EXPECT_TRUE(std::isinf(d) && d > 0);
  NBASE_EXPECT_TRUE(nbase::simple_atod("-1e400", &d));
  NBASE_EXPECT_TRUE(std::isinf(d) && d < 0);
  // 零への丸め落ちも「読めた」で 0（符号は残る）。
  NBASE_EXPECT_TRUE(nbase::simple_atod("1e-400", &d));
  NBASE_EXPECT_EQ(d, 0.0);
  NBASE_EXPECT_TRUE(nbase::simple_atod("-1e-400", &d));
  NBASE_EXPECT_TRUE(std::signbit(d));
}

NBASE_TEST(ascii_predicates_are_ascii_only) {
  NBASE_EXPECT_TRUE(nbase::ascii_isdigit('5'));
  NBASE_EXPECT_FALSE(nbase::ascii_isdigit('a'));
  NBASE_EXPECT_FALSE(nbase::ascii_isdigit(0x80));
  NBASE_EXPECT_TRUE(nbase::ascii_isspace(' '));
  NBASE_EXPECT_TRUE(nbase::ascii_isspace('\v'));
  NBASE_EXPECT_FALSE(nbase::ascii_isspace('\0'));
  NBASE_EXPECT_TRUE(nbase::ascii_isalpha('Z'));
  NBASE_EXPECT_FALSE(nbase::ascii_isalpha(0xE3));
  NBASE_EXPECT_TRUE(nbase::ascii_isxdigit('f'));
  NBASE_EXPECT_TRUE(nbase::ascii_isxdigit('F'));
  NBASE_EXPECT_FALSE(nbase::ascii_isxdigit('g'));
  NBASE_EXPECT_TRUE(nbase::ascii_isprint(' '));
  NBASE_EXPECT_FALSE(nbase::ascii_isprint(0x01));
  NBASE_EXPECT_EQ(nbase::ascii_tolower('A'), 'a');
  NBASE_EXPECT_EQ(nbase::ascii_toupper('z'), 'Z');
  // ASCII の外はそのまま返す（char として符号が残る）。
  NBASE_EXPECT_EQ(static_cast<unsigned char>(nbase::ascii_tolower(0xE3)), 0xE3);

  NBASE_EXPECT_STREQ(nbase::ascii_str_to_lower("AbC1"), "abc1");
  NBASE_EXPECT_STREQ(nbase::ascii_str_to_upper("AbC1"), "ABC1");
}

NBASE_TEST(bytes_and_escapes) {
  // Abseil の BytesToHexString と同じ（小文字、区切り無し）。
  NBASE_EXPECT_STREQ(
      nbase::bytes_to_hex_string(string_view("\x00\x01\xab\xff", 4)), "0001abff");
  NBASE_EXPECT_STREQ(nbase::bytes_to_hex_string(""), "");

  // Abseil の CHexEscape と同じ。印字できない byte は \xNN。
  NBASE_EXPECT_STREQ(nbase::chex_escape(string_view("a\x01\xff~", 4)), "a\\x01\\xff~");
  NBASE_EXPECT_STREQ(nbase::chex_escape("plain"), "plain");
  NBASE_EXPECT_STREQ(nbase::chex_escape("\n\r\t"), "\\n\\r\\t");
  NBASE_EXPECT_STREQ(nbase::chex_escape("a\"b'c\\d"), "a\\\"b\\'c\\\\d");
  // \xNN の直後に十六進の数字が来たら、その数字も escape する（C の読み方に合わせる）。
  NBASE_EXPECT_STREQ(nbase::chex_escape(string_view("\x01" "1", 2)), "\\x01\\x31");
  // utf8_safe は 0x80 以上を通す。
  NBASE_EXPECT_STREQ(nbase::utf8_safe_chex_escape(string_view("\xff", 1)), "\xff");

  // Abseil の CUnescape と同じ範囲を戻せる。
  std::string out;
  NBASE_EXPECT_TRUE(nbase::c_unescape("a\\x41\\n\\t\\\\", &out));
  NBASE_EXPECT_STREQ(out, "aA\n\t\\");
  NBASE_EXPECT_TRUE(nbase::c_unescape("\\101\\102", &out));  // 八進
  NBASE_EXPECT_STREQ(out, "AB");
  NBASE_EXPECT_TRUE(nbase::c_unescape("plain", &out));
  NBASE_EXPECT_STREQ(out, "plain");
  // 戻せない escape は false。
  NBASE_EXPECT_FALSE(nbase::c_unescape("\\q", &out));
  NBASE_EXPECT_FALSE(nbase::c_unescape("\\", &out));
  NBASE_EXPECT_FALSE(nbase::c_unescape("\\x", &out));
}

// str_split：mozc が使う組み合わせを全部通す。
NBASE_TEST(str_split_default_keeps_empty) {
  // 既定は AllowEmpty。"," を "," で分けると {"", ""}。
  std::vector<std::string> v = nbase::str_split(",", ',');
  NBASE_EXPECT_EQ(v.size(), static_cast<size_t>(2));
  NBASE_EXPECT_STREQ(v[0], "");
  NBASE_EXPECT_STREQ(v[1], "");

  // 空の入力は {""}（一つの空）。
  std::vector<std::string> e = nbase::str_split("", ',');
  NBASE_EXPECT_EQ(e.size(), static_cast<size_t>(1));
  NBASE_EXPECT_STREQ(e[0], "");

  // 空でない入力。
  std::vector<std::string> a = nbase::str_split("a,b,c", ',');
  NBASE_EXPECT_EQ(a.size(), static_cast<size_t>(3));
  NBASE_EXPECT_STREQ(a[2], "c");

  // 先頭と末尾の区切りも空の断片を作る。
  std::vector<std::string> b = nbase::str_split(",a,", ',');
  NBASE_EXPECT_EQ(b.size(), static_cast<size_t>(3));
  NBASE_EXPECT_STREQ(b[0], "");
  NBASE_EXPECT_STREQ(b[1], "a");
  NBASE_EXPECT_STREQ(b[2], "");
}

NBASE_TEST(str_split_skip_empty) {
  // SkipEmpty は空だけを落とす。" " は残す。
  std::vector<std::string> v = nbase::str_split(" a , ,,b,", ',', nbase::skip_empty());
  NBASE_EXPECT_EQ(v.size(), static_cast<size_t>(3));
  NBASE_EXPECT_STREQ(v[0], " a ");
  NBASE_EXPECT_STREQ(v[1], " ");
  NBASE_EXPECT_STREQ(v[2], "b");

  // AllowEmpty を明示しても同じ（既定と同じ）。
  std::vector<std::string> a =
      nbase::str_split(" a , ,,b,", ',', nbase::allow_empty());
  NBASE_EXPECT_EQ(a.size(), static_cast<size_t>(5));

  // 全部空なら空の範囲。
  std::vector<std::string> z = nbase::str_split(",,,", ',', nbase::skip_empty());
  NBASE_EXPECT_EQ(z.size(), static_cast<size_t>(0));
}

NBASE_TEST(str_split_skip_whitespace) {
  // SkipWhitespace は「前の空白を落として空になる断片」を落とす。残した断片は削らない。
  std::vector<std::string> v = nbase::str_split(" a , ,,b,", ',', nbase::skip_whitespace());
  NBASE_EXPECT_EQ(v.size(), static_cast<size_t>(2));
  NBASE_EXPECT_STREQ(v[0], " a ");
  NBASE_EXPECT_STREQ(v[1], "b");
  // 空白だけの入力は落ちる。
  std::vector<std::string> w = nbase::str_split("  ,  ", ',', nbase::skip_whitespace());
  NBASE_EXPECT_EQ(w.size(), static_cast<size_t>(0));
}

NBASE_TEST(str_split_delimiters) {
  // ByAnyChar。
  std::vector<std::string> v =
      nbase::str_split("a,b=c", nbase::by_any_char(",="), nbase::skip_empty());
  NBASE_EXPECT_EQ(v.size(), static_cast<size_t>(3));
  NBASE_EXPECT_STREQ(v[2], "c");

  // 文字列の区切り（長い物）。
  std::vector<std::string> s = nbase::str_split("a::b", "::");
  NBASE_EXPECT_EQ(s.size(), static_cast<size_t>(2));
  NBASE_EXPECT_STREQ(s[0], "a");
  NBASE_EXPECT_STREQ(s[1], "b");

  // 一文字の区切りは文字と同じ結果（長さ 1 の文字列でも）。
  std::vector<std::string> c = nbase::str_split("a::b", ":");
  NBASE_EXPECT_EQ(c.size(), static_cast<size_t>(3));
  NBASE_EXPECT_STREQ(c[1], "");

  // 空の文字列の区切りと by_any_char("") は一文字ずつ。
  std::vector<std::string> p = nbase::str_split("abc", nbase::by_any_char(""));
  NBASE_EXPECT_EQ(p.size(), static_cast<size_t>(3));
  NBASE_EXPECT_STREQ(p[0], "a");
  NBASE_EXPECT_STREQ(p[2], "c");
  std::vector<std::string> q = nbase::str_split("abc", "");
  NBASE_EXPECT_EQ(q.size(), static_cast<size_t>(3));
  NBASE_EXPECT_STREQ(q[1], "b");

  // 区切りが無ければ全体で一つ。
  std::vector<std::string> n = nbase::str_split("abc", ',');
  NBASE_EXPECT_EQ(n.size(), static_cast<size_t>(1));
  NBASE_EXPECT_STREQ(n[0], "abc");
}

NBASE_TEST(str_split_max_splits) {
  // MaxSplits(',', 0) は分けない。
  std::vector<std::string> v0 = nbase::str_split("a,b,c", nbase::max_splits(',', 0));
  NBASE_EXPECT_EQ(v0.size(), static_cast<size_t>(1));
  NBASE_EXPECT_STREQ(v0[0], "a,b,c");
  // MaxSplits(',', 1) は一度だけ。
  std::vector<std::string> v1 = nbase::str_split("a,b,c", nbase::max_splits(',', 1));
  NBASE_EXPECT_EQ(v1.size(), static_cast<size_t>(2));
  NBASE_EXPECT_STREQ(v1[1], "b,c");
  // SkipEmpty と組み合わせると、判定は残りの断片（",b" ではなく "b,c"）に当たる。
  std::vector<std::string> v2 =
      nbase::str_split("a,,b", nbase::max_splits(',', 1), nbase::skip_empty());
  NBASE_EXPECT_EQ(v2.size(), static_cast<size_t>(2));
  NBASE_EXPECT_STREQ(v2[1], ",b");
  // 修飾として単独で渡す形。
  std::vector<std::string> v3 = nbase::str_split("a,b,c", ',', nbase::max_splits(1));
  NBASE_EXPECT_EQ(v3.size(), static_cast<size_t>(2));
  NBASE_EXPECT_STREQ(v3[1], "b,c");
}

NBASE_TEST(str_split_lazy_range_and_pair) {
  const std::string text = "line1\nline2\nline3";
  int lines = 0;
  for (string_view line : nbase::str_split(text, '\n')) {
    NBASE_EXPECT_FALSE(line.empty());
    ++lines;
  }
  NBASE_EXPECT_EQ(lines, 3);

  // vector<string_view> への変換。元の文字列を指すので、text より長生きさせない。
  std::vector<string_view> views = nbase::str_split(text, '\n');
  NBASE_EXPECT_EQ(views.size(), static_cast<size_t>(3));
  NBASE_EXPECT_STREQ(views[1], "line2");

  // pair への変換。mozc の SplitPosAndLocale がこの形。
  std::pair<string_view, string_view> p =
      nbase::str_split("noun:名詞:other", nbase::max_splits(':', 1));
  NBASE_EXPECT_STREQ(p.first, "noun");
  NBASE_EXPECT_STREQ(p.second, "名詞:other");
  // 断片が足りない時は空で埋める（Abseil と同じ）。
  std::pair<string_view, string_view> one = nbase::str_split("only", ',');
  NBASE_EXPECT_STREQ(one.first, "only");
  NBASE_EXPECT_STREQ(one.second, "");
}

NBASE_TEST(str_split_nul_delimiter) {
  // mozc の pos_id_map.cc は '\0' で分ける。断片に '\0' が残らない事。
  const std::string data("a\0b\0c", 5);
  std::vector<std::string> v = nbase::str_split(data, '\0');
  NBASE_EXPECT_EQ(v.size(), static_cast<size_t>(3));
  NBASE_EXPECT_STREQ(v[0], "a");
  NBASE_EXPECT_STREQ(v[2], "c");
}

// str_format：mozc が実際に使う書式を網羅する。
NBASE_TEST(str_format_integers) {
  NBASE_EXPECT_STREQ(nbase::str_format("%d", 5), "5");
  NBASE_EXPECT_STREQ(nbase::str_format("%d", -5), "-5");
  NBASE_EXPECT_STREQ(nbase::str_format("%d", 0), "0");
  // 幅と 0 詰め。
  NBASE_EXPECT_STREQ(nbase::str_format("%2.2d", 5), "05");
  NBASE_EXPECT_STREQ(nbase::str_format("%02d", 5), "05");
  NBASE_EXPECT_STREQ(nbase::str_format("%05d", -42), "-0042");
  NBASE_EXPECT_STREQ(nbase::str_format("%+05d", 42), "+0042");
  NBASE_EXPECT_STREQ(nbase::str_format("% d", 5), " 5");
  NBASE_EXPECT_STREQ(nbase::str_format("%+d", 5), "+5");
  NBASE_EXPECT_STREQ(nbase::str_format("%-5d", 5), "5    ");
  NBASE_EXPECT_STREQ(nbase::str_format("%5d", 5), "    5");
  // 十六進と八進。
  NBASE_EXPECT_STREQ(nbase::str_format("%x", 255), "ff");
  NBASE_EXPECT_STREQ(nbase::str_format("%X", 40000), "9C40");
  NBASE_EXPECT_STREQ(nbase::str_format("%08x", 255), "000000ff");
  NBASE_EXPECT_STREQ(nbase::str_format("%#x", 255), "0xff");
  NBASE_EXPECT_STREQ(nbase::str_format("0x%x", 255), "0xff");
  NBASE_EXPECT_STREQ(nbase::str_format("0%o", 8), "010");
  NBASE_EXPECT_STREQ(nbase::str_format("%o", 8), "10");
  // U+%04X は mozc が符号位置の表示に使う。
  NBASE_EXPECT_STREQ(nbase::str_format("U+%04X", 0x3042), "U+3042");
  NBASE_EXPECT_STREQ(nbase::str_format("U+00%02X", 0x41), "U+0041");
  // 負の数を十六進で書くと、型の幅で回り込む（printf と同じ）。
  NBASE_EXPECT_STREQ(nbase::str_format("%x", -1), "ffffffff");
}

NBASE_TEST(str_format_strings_and_chars) {
  NBASE_EXPECT_STREQ(nbase::str_format("%s", "abc"), "abc");
  NBASE_EXPECT_STREQ(nbase::str_format("%s", std::string("abc")), "abc");
  NBASE_EXPECT_STREQ(nbase::str_format("[%10s]", "abc"), "[       abc]");
  NBASE_EXPECT_STREQ(nbase::str_format("[%-10s]", "abc"), "[abc       ]");
  NBASE_EXPECT_STREQ(nbase::str_format("%.3s", "abcdef"), "abc");
  NBASE_EXPECT_STREQ(nbase::str_format("%c", 'A'), "A");
  NBASE_EXPECT_STREQ(nbase::str_format("%c", 65), "A");
  // mozc の "%c%c月%c%c日" のような形（UTF-8 の byte をそのまま並べる）。
  NBASE_EXPECT_STREQ(nbase::str_format("%c%c/%c%c", '0', '1', '0', '2'), "01/02");
  NBASE_EXPECT_STREQ(nbase::str_format("%s to %s", "a", "b"), "a to b");
  NBASE_EXPECT_STREQ(nbase::str_format("%s (%d)", "name", 3), "name (3)");
  // %% はそのまま %。
  NBASE_EXPECT_STREQ(nbase::str_format("100%%"), "100%");
  NBASE_EXPECT_STREQ(nbase::str_format("%d%%", 50), "50%");
  // 引数が無い書式も通る。
  NBASE_EXPECT_STREQ(nbase::str_format("plain"), "plain");
}

NBASE_TEST(str_format_floats) {
  NBASE_EXPECT_STREQ(nbase::str_format("%g", 1.0), "1");
  NBASE_EXPECT_STREQ(nbase::str_format("%.8g", 3.14159265358979), "3.1415927");
  NBASE_EXPECT_STREQ(nbase::str_format("%g", 0.0001), "0.0001");
  NBASE_EXPECT_STREQ(nbase::str_format("%f", 1.5), "1.500000");
  NBASE_EXPECT_STREQ(nbase::str_format("%5.2f", 1.5), " 1.50");
  NBASE_EXPECT_STREQ(nbase::str_format("%.0f", 2.5), "2");
  NBASE_EXPECT_STREQ(nbase::str_format("%e", 1.5), "1.500000e+00");
  NBASE_EXPECT_STREQ(nbase::str_format("%.3e", 1234.5), "1.234e+03");
  // %v は float も str_cat と同じ 6 桁で書く。
  NBASE_EXPECT_STREQ(nbase::str_format("%v", 1.0 / 3.0), "0.333333");
}

NBASE_TEST(str_format_v_and_pointer) {
  // %v は bool を true/false にする（Abseil と同じ）。
  NBASE_EXPECT_STREQ(nbase::str_format("%v", true), "true");
  NBASE_EXPECT_STREQ(nbase::str_format("%v", false), "false");
  // enum は下の整数。
  enum color { k_red = 3 };
  NBASE_EXPECT_STREQ(nbase::str_format("%v", k_red), "3");
  // string_view は中身。
  NBASE_EXPECT_STREQ(nbase::str_format("%v", string_view("abc")), "abc");
  // %p は 0x 付き。nullptr は (nil)。
  NBASE_EXPECT_STREQ(nbase::str_format("%p", nullptr), "(nil)");
  int x = 0;
  const std::string p = nbase::str_format("%p", static_cast<void*>(&x));
  NBASE_EXPECT_TRUE(p.starts_with("0x"));
}

// stringify_hook：mozc の AbslStringify に当たる物。
namespace {

struct point {
  int x = 1;
  int y = 2;

  template <typename Sink>
  friend void Stringify(Sink& sink, const point& p) {
    nbase::format(&sink, "(%d,%d)", p.x, p.y);
  }
};

struct named_value {
  std::string value = "v";

  template <typename Sink>
  friend void Stringify(Sink& sink, const named_value& n) {
    sink.Append(n.value);
  }
};

}  // namespace

NBASE_TEST(stringify_hook_works) {
  NBASE_EXPECT_TRUE(nbase::stringify_hook<point>);
  NBASE_EXPECT_FALSE(nbase::stringify_hook<int>);
  NBASE_EXPECT_STREQ(nbase::str_format("%v", point{}), "(1,2)");
  NBASE_EXPECT_STREQ(nbase::str_cat(point{}), "(1,2)");
  NBASE_EXPECT_STREQ(nbase::str_cat("p=", point{}), "p=(1,2)");
  NBASE_EXPECT_STREQ(nbase::str_format("%v", named_value{}), "v");
  // %s では無く %v を使うのが mozc の書き方（%s は string_view に変換できる型だけ）。
  NBASE_EXPECT_STREQ(nbase::str_format("[%v]", point{}), "[(1,2)]");
  // str_join も hook を通す。
  NBASE_EXPECT_STREQ(nbase::str_join(std::vector<point>{{}, {}}, ";"), "(1,2);(1,2)");
}

NBASE_TEST(str_format_rejects_bad_format) {
  // 書式の誤りは落ちずに、それと分かる文字列になる。
  NBASE_EXPECT_TRUE(nbase::str_format("%d").starts_with("[nbase::str_format"));
  NBASE_EXPECT_TRUE(nbase::str_format("%d", 1, 2).starts_with("[nbase::str_format"));
  NBASE_EXPECT_TRUE(nbase::str_format("%q", 1).starts_with("[nbase::str_format"));
  NBASE_EXPECT_TRUE(nbase::str_format("%s", 1).starts_with("[nbase::str_format"));
  NBASE_EXPECT_TRUE(nbase::str_format("abc%").starts_with("[nbase::str_format"));
}

NBASE_TEST(str_format_multi_argument_order) {
  // 引数は書式の順に消費される。
  NBASE_EXPECT_STREQ(nbase::str_format("%d-%s-%d", 1, "x", 2), "1-x-2");
  // 同じ値を二度使う事はできない（位置指定は扱わない）。
  NBASE_EXPECT_STREQ(nbase::str_format("%d%d", 1, 2), "12");
  // mozc の長い書式。
  NBASE_EXPECT_STREQ(
      nbase::str_format("{key:%s, val:%s, cost:%d, lid:%d, rid:%d, attr:%d}", "k", "v", 1,
                        2, 3, 4),
      "{key:k, val:v, cost:1, lid:2, rid:3, attr:4}");
}

}  // namespace
