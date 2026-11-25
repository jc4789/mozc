// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// log.h の試験。
//
// CHECK が落ちる事は試験できない（abort するので）。だから確かめるのは
// ・成り立つ CHECK が素通りする事
// ・LOG / LOG_IF / VLOG の出し分け（sink に何が届いたかで見る）
// ・sink の着脱
// ・log_entry の組み立て
// 落ちる側は、別の実行で確かめる（test/main.cc の引数で走らせる）。
#include <string>
#include <vector>

#include "nbase/log.h"
#include "nbase/test/harness.h"

namespace {

// sink に届いた物を溜める。
struct recording_sink : nbase::log_sink {
  std::vector<nbase::log_entry> entries;
  int flush_count = 0;

  void Send(const nbase::log_entry& entry) override { entries.push_back(entry); }
  void Flush() override { ++flush_count; }

  std::vector<std::string> messages() const {
    std::vector<std::string> out;
    out.reserve(entries.size());
    for (const auto& e : entries) out.push_back(e.message());
    return out;
  }
};

NBASE_TEST(log_reaches_registered_sink) {
  recording_sink sink;
  nbase::add_log_sink(&sink);
  LOG(INFO, "hello %d %s", 42, "world");
  nbase::remove_log_sink(&sink);

  NBASE_EXPECT_EQ(sink.entries.size(), static_cast<size_t>(1));
  NBASE_EXPECT_STREQ(sink.entries[0].message(), "hello 42 world");
  NBASE_EXPECT_EQ(static_cast<int>(sink.entries[0].severity()), 0);  // k_info
}

NBASE_TEST(log_severities) {
  recording_sink sink;
  nbase::add_log_sink(&sink);
  LOG(INFO, "i");
  LOG(WARNING, "w");
  LOG(ERROR, "e");
  nbase::remove_log_sink(&sink);

  NBASE_EXPECT_EQ(sink.entries.size(), static_cast<size_t>(3));
  NBASE_EXPECT_EQ(static_cast<int>(sink.entries[0].severity()), 0);
  NBASE_EXPECT_EQ(static_cast<int>(sink.entries[1].severity()), 1);
  NBASE_EXPECT_EQ(static_cast<int>(sink.entries[2].severity()), 2);
  NBASE_EXPECT_STREQ(nbase::log_severity_name(nbase::log_severity::k_warning), "WARNING");
}

NBASE_TEST(log_if_gates) {
  recording_sink sink;
  nbase::add_log_sink(&sink);
  LOG_IF(INFO, true, "shown");
  LOG_IF(INFO, false, "hidden");
  LOG_IF(ERROR, 1 + 1 == 2, "shown %d", 7);
  nbase::remove_log_sink(&sink);

  NBASE_EXPECT_EQ(sink.entries.size(), static_cast<size_t>(2));
  NBASE_EXPECT_STREQ(sink.entries[0].message(), "shown");
  NBASE_EXPECT_STREQ(sink.entries[1].message(), "shown 7");
}

NBASE_TEST(vlog_respects_level) {
  recording_sink sink;
  nbase::add_log_sink(&sink);

  nbase::set_vlog_level(0);
  NBASE_EXPECT_EQ(nbase::vlog_level(), 0);
  VLOG(0, "level0");
  VLOG(1, "level1 hidden");

  nbase::set_vlog_level(2);
  VLOG(1, "level1");
  VLOG(2, "level2");
  VLOG(3, "level3 hidden");

  nbase::remove_log_sink(&sink);
  nbase::set_vlog_level(0);  // 後続の試験に影響しないように戻す

  NBASE_EXPECT_EQ(sink.entries.size(), static_cast<size_t>(3));
  NBASE_EXPECT_STREQ(sink.entries[0].message(), "level0");
  NBASE_EXPECT_STREQ(sink.entries[1].message(), "level1");
  NBASE_EXPECT_STREQ(sink.entries[2].message(), "level2");
}

NBASE_TEST(log_sink_add_and_remove) {
  recording_sink a;
  recording_sink b;
  nbase::add_log_sink(&a);
  nbase::add_log_sink(&b);
  LOG(INFO, "both");
  nbase::remove_log_sink(&a);
  LOG(INFO, "only b");
  nbase::remove_log_sink(&b);

  NBASE_EXPECT_EQ(a.entries.size(), static_cast<size_t>(1));
  NBASE_EXPECT_STREQ(a.entries[0].message(), "both");
  NBASE_EXPECT_EQ(b.entries.size(), static_cast<size_t>(2));
  NBASE_EXPECT_STREQ(b.entries[1].message(), "only b");

  // 外した後は届かない。
  LOG(INFO, "nobody");
  NBASE_EXPECT_EQ(a.entries.size(), static_cast<size_t>(1));
  NBASE_EXPECT_EQ(b.entries.size(), static_cast<size_t>(2));
}

NBASE_TEST(log_flush_reaches_sinks) {
  recording_sink sink;
  nbase::add_log_sink(&sink);
  nbase::flush_log_sinks();
  nbase::remove_log_sink(&sink);
  NBASE_EXPECT_EQ(sink.flush_count, 1);
}

NBASE_TEST(log_entry_prefix) {
  // mozc の base/log_file.cc が使う形。
  const nbase::log_entry entry(nbase::log_severity::k_warning, "file.cc", 12, "body");
  NBASE_EXPECT_STREQ(entry.text_message_with_prefix_and_newline(), "W file.cc:12] body\n");
  NBASE_EXPECT_STREQ(entry.text_message_with_newline(), "body\n");
  NBASE_EXPECT_STREQ(entry.message(), "body");
  NBASE_EXPECT_EQ(static_cast<int>(entry.severity()), 1);
}

// 成り立つ CHECK は素通りし、値の比較も正しく通る。
NBASE_TEST(check_passes) {
  CHECK(true);
  CHECK(1 + 1 == 2, "math works");
  CHECK_EQ(3, 3);
  CHECK_NE(3, 4);
  CHECK_LT(1, 2);
  CHECK_LE(2, 2);
  CHECK_GT(2, 1);
  CHECK_GE(2, 2);
  CHECK_EQ(std::string("abc"), std::string("abc"));

  int value = 5;
  int* p = CHECK_NOTNULL(&value);
  NBASE_EXPECT_EQ(*p, 5);

  CHECK_OK(nbase::ok_status());
  CHECK_OK(nbase::make_status_or(1));

  DCHECK(true);
  DCHECK_EQ(1, 1);
  DCHECK_NOTNULL(&value);
  DCHECK_OK(nbase::ok_status());
}

// 文字列を渡しても、数と同じように扱える（str_cat の規則）。
NBASE_TEST(check_and_log_accept_any_value) {
  recording_sink sink;
  nbase::add_log_sink(&sink);
  const std::string s = "str";
  const nbase::string_view sv = "view";
  LOG(INFO, "[%s][%s][%d][%v]", s, sv, 3, true);
  nbase::remove_log_sink(&sink);
  NBASE_EXPECT_EQ(sink.entries.size(), static_cast<size_t>(1));
  NBASE_EXPECT_STREQ(sink.entries[0].message(), "[str][view][3][true]");
}

// NDEBUG の時に DCHECK が式を評価しない事。
// 副作用のある式を入れて、リリースでは増えない事を見る。
NBASE_TEST(dcheck_is_free_in_ndebug) {
  int counter = 0;
#ifdef NDEBUG
  DCHECK_EQ(++counter, 99);
  NBASE_EXPECT_EQ(counter, 0);
#else
  // デバッグでは評価され、成り立つので通る。
  DCHECK_EQ(++counter, 1);
  NBASE_EXPECT_EQ(counter, 1);
#endif
}

}  // namespace