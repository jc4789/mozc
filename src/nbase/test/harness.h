// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// nbase の試験の土台。gtest を使わない小さな assert。
//
// 理由：mozc の移植の途中では gtest をまだ組めない。nbase の正しさだけを見たいので、
// 依存の無いこれで足りる。mozc の試験が動くようになったら、そちらへ移す。
//
// 使い方：
//     NBASE_TEST(name) { NBASE_EXPECT_EQ(1 + 1, 2); }
//
// 失敗は stderr に出して数える。main が最後に数を返す（0 なら全部通った）。
#pragma once

#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace nbase_test {

struct case_entry {
  const char* name;
  void (*fn)();
};

inline std::vector<case_entry>& registry() {
  static std::vector<case_entry> r;
  return r;
}

inline int& failure_count() {
  static int n = 0;
  return n;
}

inline int& check_count() {
  static int n = 0;
  return n;
}

inline const char*& current_case() {
  static const char* name = "";
  return name;
}

struct registrar {
  registrar(const char* name, void (*fn)()) { registry().push_back({name, fn}); }
};

inline void report_failure(const char* file, int line, const std::string& message) {
  ++failure_count();
  std::fprintf(stderr, "FAIL %s (%s:%d): %s\n", current_case(), file, line,
               message.c_str());
}

// 値を文字にする。数を主に使うので、これで足りる。
template <typename T>
inline std::string show(const T& v) {
  if constexpr (std::is_convertible_v<const T&, std::string_view>) {
    return "'" + std::string(std::string_view(v)) + "'";
  } else if constexpr (std::is_same_v<T, bool>) {
    return v ? "true" : "false";
  } else if constexpr (std::is_integral_v<T>) {
    return std::to_string(static_cast<long long>(v));
  } else if constexpr (std::is_enum_v<T>) {
    return std::to_string(static_cast<long long>(v));
  } else {
    return "<value>";
  }
}

// 文字列に写す。string_view と std::string と const char* を同じに扱う。
// std::string は string_view から明示的にしか作れないので、ここで一度受ける。
inline std::string to_text(std::string_view s) { return std::string(s); }
inline std::string to_text(const std::string& s) { return s; }
inline std::string to_text(const char* s) { return s == nullptr ? std::string("(null)") : std::string(s); }

// 範囲を "[a,b,c]" の形にする。NBASE_EXPECT_RANGE_EQ が使う。
template <typename Range>
inline std::string join_range(const Range& range) {
  std::string out = "[";
  bool first = true;
  for (const auto& v : range) {
    if (!first) out += ",";
    first = false;
    out += show(v);
  }
  out += "]";
  return out;
}

}  // namespace nbase_test

#define NBASE_TEST(name)                                                  \
  static void nbase_test_fn_##name();                                     \
  static ::nbase_test::registrar nbase_test_reg_##name(#name,             \
                                                       &nbase_test_fn_##name); \
  static void nbase_test_fn_##name()

#define NBASE_EXPECT_TRUE(cond)                                           \
  do {                                                                    \
    ++::nbase_test::check_count();                                        \
    if (!(cond)) ::nbase_test::report_failure(__FILE__, __LINE__, "expected true: " #cond); \
  } while (false)

#define NBASE_EXPECT_FALSE(cond)                                          \
  do {                                                                    \
    ++::nbase_test::check_count();                                        \
    if ((cond)) ::nbase_test::report_failure(__FILE__, __LINE__, "expected false: " #cond); \
  } while (false)

#define NBASE_EXPECT_EQ(a, b)                                             \
  do {                                                                    \
    ++::nbase_test::check_count();                                        \
    const auto& nbase_test_a = (a);                                       \
    const auto& nbase_test_b = (b);                                       \
    if (!(nbase_test_a == nbase_test_b)) {                                \
      ::nbase_test::report_failure(                                       \
          __FILE__, __LINE__,                                             \
          std::string(#a " == " #b " : ") +                               \
              ::nbase_test::show(nbase_test_a) + " vs " +                 \
              ::nbase_test::show(nbase_test_b));                          \
    }                                                                     \
  } while (false)

#define NBASE_EXPECT_NE(a, b)                                             \
  do {                                                                    \
    ++::nbase_test::check_count();                                        \
    const auto& nbase_test_a = (a);                                       \
    const auto& nbase_test_b = (b);                                       \
    if ((nbase_test_a == nbase_test_b)) {                                 \
      ::nbase_test::report_failure(__FILE__, __LINE__,                    \
                                   #a " != " #b " : both " +              \
                                       ::nbase_test::show(nbase_test_a)); \
    }                                                                     \
  } while (false)

// 文字列の比較。std::string と const char* の混在をそのまま書けるようにする。
#define NBASE_EXPECT_STREQ(a, b)                                          \
  do {                                                                    \
    ++::nbase_test::check_count();                                        \
    const std::string nbase_test_a = ::nbase_test::to_text(a);            \
    const std::string nbase_test_b = ::nbase_test::to_text(b);            \
    if (nbase_test_a != nbase_test_b) {                                   \
      ::nbase_test::report_failure(                                       \
          __FILE__, __LINE__,                                             \
          std::string(#a " == " #b " : ") + "'" + nbase_test_a +          \
              "' vs '" + nbase_test_b + "'");                            \
    }                                                                     \
  } while (false)

// 範囲の中身を "[a,b,c]" の形にして比べる。
#define NBASE_EXPECT_RANGE_EQ(a, b)                                       \
  do {                                                                    \
    ++::nbase_test::check_count();                                        \
    const std::string nbase_test_a = ::nbase_test::join_range(a);          \
    const std::string nbase_test_b = ::nbase_test::join_range(b);          \
    if (nbase_test_a != nbase_test_b) {                                   \
      ::nbase_test::report_failure(__FILE__, __LINE__,                    \
                                   std::string(#a " == " #b " : ") +      \
                                       nbase_test_a + " vs " +            \
                                       nbase_test_b);                     \
    }                                                                     \
  } while (false)
