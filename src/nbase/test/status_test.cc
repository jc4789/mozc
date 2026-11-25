// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// status.h の試験。
// 期待値は Abseil の実物を動かして確かめた物（to_string の形、raw_code の丸め、
// ErrnoToStatus の対応）。
#include <memory>
#include <string>
#include <utility>

#include "nbase/status.h"
#include "nbase/test/harness.h"

namespace {

NBASE_TEST(status_ok_and_failure) {
  const nbase::status ok;
  NBASE_EXPECT_TRUE(ok.ok());
  NBASE_EXPECT_EQ(static_cast<int>(ok.code()), 0);
  NBASE_EXPECT_STREQ(ok.message(), "");
  // Abseil と同じく "OK: "（message が空でも ": " は付く）。
  NBASE_EXPECT_STREQ(ok.to_string(), "OK: ");

  NBASE_EXPECT_TRUE(nbase::ok_status().ok());

  const nbase::status s = nbase::not_found_error("missing");
  NBASE_EXPECT_FALSE(s.ok());
  NBASE_EXPECT_EQ(static_cast<int>(s.code()), 5);
  NBASE_EXPECT_STREQ(s.message(), "missing");
  NBASE_EXPECT_STREQ(s.to_string(), "NOT_FOUND: missing");
}

NBASE_TEST(status_factories_map_to_right_codes) {
  NBASE_EXPECT_EQ(static_cast<int>(nbase::cancelled_error("x").code()), 1);
  NBASE_EXPECT_EQ(static_cast<int>(nbase::unknown_error("x").code()), 2);
  NBASE_EXPECT_EQ(static_cast<int>(nbase::invalid_argument_error("x").code()), 3);
  NBASE_EXPECT_EQ(static_cast<int>(nbase::deadline_exceeded_error("x").code()), 4);
  NBASE_EXPECT_EQ(static_cast<int>(nbase::not_found_error("x").code()), 5);
  NBASE_EXPECT_EQ(static_cast<int>(nbase::already_exists_error("x").code()), 6);
  NBASE_EXPECT_EQ(static_cast<int>(nbase::permission_denied_error("x").code()), 7);
  NBASE_EXPECT_EQ(static_cast<int>(nbase::resource_exhausted_error("x").code()), 8);
  NBASE_EXPECT_EQ(static_cast<int>(nbase::failed_precondition_error("x").code()), 9);
  NBASE_EXPECT_EQ(static_cast<int>(nbase::aborted_error("x").code()), 10);
  NBASE_EXPECT_EQ(static_cast<int>(nbase::out_of_range_error("x").code()), 11);
  NBASE_EXPECT_EQ(static_cast<int>(nbase::unimplemented_error("x").code()), 12);
  NBASE_EXPECT_EQ(static_cast<int>(nbase::internal_error("x").code()), 13);
  NBASE_EXPECT_EQ(static_cast<int>(nbase::unavailable_error("x").code()), 14);
  NBASE_EXPECT_EQ(static_cast<int>(nbase::data_loss_error("x").code()), 15);
  NBASE_EXPECT_EQ(static_cast<int>(nbase::unauthenticated_error("x").code()), 16);
}

NBASE_TEST(status_predicates) {
  NBASE_EXPECT_TRUE(nbase::is_not_found(nbase::not_found_error("x")));
  NBASE_EXPECT_FALSE(nbase::is_not_found(nbase::internal_error("x")));
  NBASE_EXPECT_TRUE(nbase::is_unimplemented(nbase::unimplemented_error("x")));
  NBASE_EXPECT_TRUE(nbase::is_already_exists(nbase::already_exists_error("x")));
  NBASE_EXPECT_TRUE(nbase::is_out_of_range(nbase::out_of_range_error("x")));
  NBASE_EXPECT_TRUE(nbase::is_unknown(nbase::unknown_error("x")));
  NBASE_EXPECT_TRUE(nbase::is_invalid_argument(nbase::invalid_argument_error("x")));
}

NBASE_TEST(status_equality_uses_code_and_message) {
  // Abseil と同じく code と message の両方を見る。
  NBASE_EXPECT_TRUE(nbase::not_found_error("a") == nbase::not_found_error("a"));
  NBASE_EXPECT_FALSE(nbase::not_found_error("a") == nbase::not_found_error("b"));
  NBASE_EXPECT_FALSE(nbase::not_found_error("a") == nbase::internal_error("a"));
  NBASE_EXPECT_TRUE(nbase::status() == nbase::ok_status());
  NBASE_EXPECT_NE(nbase::not_found_error("a"), nbase::not_found_error("b"));
}

// mozc は ExtendedErrorCode（100 以上）を static_cast で status に入れる。
// code() は k_unknown に丸め、raw_code() は生の値を返す（Abseil と同じ）。
NBASE_TEST(status_handles_out_of_range_codes) {
  const nbase::status extended(nbase::status_code(100), "Extended Error");
  NBASE_EXPECT_FALSE(extended.ok());
  NBASE_EXPECT_EQ(static_cast<int>(extended.code()), 2);  // k_unknown
  NBASE_EXPECT_EQ(static_cast<int>(extended.raw_code()), 100);
  NBASE_EXPECT_STREQ(extended.message(), "Extended Error");
  NBASE_EXPECT_STREQ(extended.to_string(), "UNKNOWN: Extended Error");

  // 負の値も丸める。
  const nbase::status negative(nbase::status_code(-1), "neg");
  NBASE_EXPECT_EQ(static_cast<int>(negative.code()), 2);
  NBASE_EXPECT_EQ(static_cast<int>(negative.raw_code()), -1);

  // 名前の範囲の端。
  NBASE_EXPECT_STREQ(nbase::status_code_to_string(nbase::status_code::k_ok), "OK");
  NBASE_EXPECT_STREQ(nbase::status_code_to_string(nbase::status_code::k_unauthenticated),
                     "UNAUTHENTICATED");
  NBASE_EXPECT_STREQ(nbase::status_code_to_string(nbase::status_code(99)), "UNKNOWN");
}

NBASE_TEST(status_with_message) {
  const nbase::status s = nbase::internal_error("first").with_message("second");
  NBASE_EXPECT_EQ(static_cast<int>(s.code()), 13);
  NBASE_EXPECT_STREQ(s.message(), "second");
}

NBASE_TEST(errno_to_status_mapping) {
  // 代表的な物だけ。値は環境で違うので、名前から引いて確かめる。
  NBASE_EXPECT_TRUE(nbase::errno_to_status(0, "x").ok());
  NBASE_EXPECT_TRUE(nbase::is_not_found(nbase::errno_to_status(ENOENT, "open")));
  NBASE_EXPECT_TRUE(nbase::is_already_exists(nbase::errno_to_status(EEXIST, "create")));
  NBASE_EXPECT_TRUE(
      nbase::is_permission_denied(nbase::errno_to_status(EACCES, "read")));
  NBASE_EXPECT_TRUE(nbase::is_invalid_argument(nbase::errno_to_status(EINVAL, "ioctl")));
  // message は "元の文: 数" の形（Abseil は "元の文: strerror の文"）。
  const nbase::status s = nbase::errno_to_status(ENOENT, "open");
  NBASE_EXPECT_TRUE(s.message().starts_with("open: "));
}

// status_or<T>。値の取り出しと、失敗の伝わり方。
NBASE_TEST(status_or_holds_value_or_status) {
  nbase::status_or<int> a = 42;
  NBASE_EXPECT_TRUE(a.ok());
  NBASE_EXPECT_TRUE(a.has_value());
  NBASE_EXPECT_EQ(*a, 42);
  NBASE_EXPECT_EQ(a.value(), 42);
  NBASE_EXPECT_TRUE(a.status().ok());

  nbase::status_or<int> b = nbase::not_found_error("missing");
  NBASE_EXPECT_FALSE(b.ok());
  NBASE_EXPECT_FALSE(b.has_value());
  NBASE_EXPECT_EQ(static_cast<int>(b.status().code()), 5);
  NBASE_EXPECT_STREQ(b.status().message(), "missing");
  NBASE_EXPECT_EQ(static_cast<int>(b.error().code()), 5);
  // 中身が無い時は fallback。
  NBASE_EXPECT_EQ(b.value_or(-1), -1);
  NBASE_EXPECT_EQ(a.value_or(-1), 42);
}

NBASE_TEST(status_or_works_with_strings) {
  nbase::status_or<std::string> s = std::string("hello");
  NBASE_EXPECT_TRUE(s.ok());
  NBASE_EXPECT_EQ(s->size(), static_cast<size_t>(5));
  NBASE_EXPECT_STREQ(*s, "hello");

  // const char* からも作れる（std::string に変換される）。
  nbase::status_or<std::string> t = "literal";
  NBASE_EXPECT_STREQ(t.value(), "literal");

  // その場で作る形。
  nbase::status_or<std::string> u(std::in_place, 3, 'x');
  NBASE_EXPECT_STREQ(u.value(), "xxx");
}

// move だけの型（unique_ptr）を運べる事。-fno-exceptions でも動く。
NBASE_TEST(status_or_works_with_move_only_type) {
  nbase::status_or<std::unique_ptr<int>> p = std::make_unique<int>(7);
  NBASE_EXPECT_TRUE(p.ok());
  NBASE_EXPECT_EQ(**p, 7);

  // 取り出す（move）。
  std::unique_ptr<int> taken = std::move(p).value();
  NBASE_EXPECT_TRUE(taken != nullptr);
  NBASE_EXPECT_EQ(*taken, 7);

  // 失敗も運べる。
  nbase::status_or<std::unique_ptr<int>> q = nbase::internal_error("no value");
  NBASE_EXPECT_FALSE(q.ok());
  NBASE_EXPECT_EQ(static_cast<int>(q.status().code()), 13);

  // 戻り値としての受け渡し（mozc の工場関数の形）。
  const auto make = [](bool good) -> nbase::status_or<std::unique_ptr<int>> {
    if (!good) return nbase::not_found_error("nothing");
    return std::make_unique<int>(9);
  };
  NBASE_EXPECT_TRUE(make(true).ok());
  // 一時オブジェクトの中身を参照で受けない（NBASE_EXPECT_EQ が参照で束縛する為）。
  // 一度名前に受けてから比べる。
  auto made = make(true);
  NBASE_EXPECT_EQ(*made.value(), 9);
  NBASE_EXPECT_FALSE(make(false).ok());
}

NBASE_TEST(status_or_move_only_in_vector) {
  // move だけの型を vector に入れて運べる（mozc の候補の列の形）。
  std::vector<nbase::status_or<std::unique_ptr<int>>> values;
  values.push_back(std::make_unique<int>(1));
  values.push_back(nbase::internal_error("bad"));
  values.push_back(std::make_unique<int>(3));
  NBASE_EXPECT_EQ(values.size(), static_cast<size_t>(3));
  NBASE_EXPECT_EQ(*values[0].value(), 1);
  NBASE_EXPECT_FALSE(values[1].ok());
  NBASE_EXPECT_EQ(*values[2].value(), 3);
}

NBASE_TEST(status_or_make_status_or) {
  const auto s = nbase::make_status_or(123);
  NBASE_EXPECT_TRUE(s.ok());
  NBASE_EXPECT_EQ(s.value(), 123);
  const auto t = nbase::make_status_or(std::string("abc"));
  NBASE_EXPECT_STREQ(t.value(), "abc");
}

NBASE_TEST(status_or_preserves_status_details) {
  // 失敗の status が欠けずに渡る事（code も message も）。
  const auto make = [](int kind) -> nbase::status_or<int> {
    if (kind == 1) return nbase::failed_precondition_error("pre");
    if (kind == 2) return nbase::data_loss_error("loss");
    return 0;
  };
  NBASE_EXPECT_EQ(static_cast<int>(make(1).status().code()), 9);
  NBASE_EXPECT_STREQ(make(1).status().message(), "pre");
  NBASE_EXPECT_EQ(static_cast<int>(make(2).status().code()), 15);
  NBASE_EXPECT_STREQ(make(2).status().message(), "loss");
  NBASE_EXPECT_TRUE(make(0).ok());
}

}  // namespace