// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// time.h の試験。
//
// 期待値は Abseil の実物を組んで動かして得た物をそのまま置いてある。
// 特に大事なのは：
//  - duration の切り捨ての向き（負でどうなるか）
//  - time の秒への落とし方（床か切り捨てか）
//  - civil の正規化（2 月 30 日、13 月、25 時）
//  - weekday の順序（monday=0。date_util.cc がこれで「月火水…」を引く）
//  - format_time の出力（Abseil と一文字まで同じか）
#include <string>

#include "nbase/test/harness.h"
#include "nbase/time.h"

namespace {

using nbase::civil_day;
using nbase::civil_month;
using nbase::civil_second;
using nbase::civil_year;
using nbase::duration;
using nbase::milliseconds;
using nbase::seconds;
using nbase::time;

NBASE_TEST(duration_units) {
  NBASE_EXPECT_EQ(seconds(1).to_int64_nanoseconds(), 1000000000LL);
  NBASE_EXPECT_EQ(milliseconds(1).to_int64_nanoseconds(), 1000000LL);
  NBASE_EXPECT_EQ(nbase::microseconds(1).to_int64_nanoseconds(), 1000LL);
  NBASE_EXPECT_EQ(nbase::nanoseconds(7).to_int64_nanoseconds(), 7LL);
  NBASE_EXPECT_EQ(nbase::minutes(1).to_int64_nanoseconds(), 60000000000LL);
  NBASE_EXPECT_EQ(nbase::hours(1).to_int64_nanoseconds(), 3600000000000LL);
  NBASE_EXPECT_TRUE(nbase::zero_duration().is_zero());
  NBASE_EXPECT_EQ(seconds(0).to_int64_nanoseconds(), 0LL);
}

// 切り捨ての向き。Abseil の ToInt64Seconds は「負で端数がある時は +1」する。
NBASE_TEST(duration_truncation_matches_absl) {
  // 1.5 秒 → 1
  NBASE_EXPECT_EQ(nbase::to_int64_seconds(milliseconds(1500)), 1LL);
  // -1.5 秒 → -1（-2 ではない）
  NBASE_EXPECT_EQ(nbase::to_int64_seconds(seconds(-1) + milliseconds(-500)), -1LL);
  NBASE_EXPECT_EQ(nbase::to_int64_milliseconds(seconds(-1) + milliseconds(-500)), -1500LL);
  NBASE_EXPECT_EQ(nbase::to_int64_milliseconds(seconds(-1) - nbase::microseconds(500)),
                  -1000LL);
  // duration / unit も同じ向き。
  NBASE_EXPECT_EQ(milliseconds(1500) / seconds(1), 1LL);
  NBASE_EXPECT_EQ((seconds(-1) + milliseconds(-500)) / milliseconds(1), -1500LL);
}

NBASE_TEST(duration_arithmetic) {
  NBASE_EXPECT_EQ((seconds(1) + seconds(2)).to_int64_nanoseconds(), 3000000000LL);
  NBASE_EXPECT_EQ((seconds(3) - seconds(1)).to_int64_nanoseconds(), 2000000000LL);
  NBASE_EXPECT_EQ((-seconds(1)).to_int64_nanoseconds(), -1000000000LL);
  NBASE_EXPECT_EQ(seconds(-2).abs().to_int64_nanoseconds(), 2000000000LL);
  NBASE_EXPECT_EQ((seconds(2) * 3).to_int64_nanoseconds(), 6000000000LL);
  NBASE_EXPECT_EQ((seconds(6) / 3).to_int64_nanoseconds(), 2000000000LL);
  NBASE_EXPECT_TRUE(seconds(1) < seconds(2));
  NBASE_EXPECT_TRUE(seconds(2) == seconds(2));
  NBASE_EXPECT_TRUE(seconds(1) != seconds(2));
  NBASE_EXPECT_EQ(nbase::to_double_seconds(milliseconds(1500)), 1.5);
}

// 溢れは飽和する（Abseil と同じ）。落ちない。
NBASE_TEST(duration_saturates) {
  const duration big = duration::from_nanoseconds(INT64_MAX);
  const duration small = duration::from_nanoseconds(INT64_MIN);
  NBASE_EXPECT_EQ((big + seconds(1)).to_int64_nanoseconds(), INT64_MAX);
  NBASE_EXPECT_EQ((small - seconds(1)).to_int64_nanoseconds(), INT64_MIN);
  NBASE_EXPECT_TRUE(big.is_positive_infinity());
  NBASE_EXPECT_TRUE(small.is_negative_infinity());
  NBASE_EXPECT_TRUE(big.is_infinite());
  // 単位の変換も飽和する。
  NBASE_EXPECT_EQ(seconds(INT64_MAX).to_int64_nanoseconds(), INT64_MAX);
}

NBASE_TEST(time_unix_conversions) {
  NBASE_EXPECT_EQ(time::from_unix_seconds(1700000000).to_unix_seconds(), 1700000000LL);
  NBASE_EXPECT_EQ(time::from_unix_milliseconds(1500).to_unix_milliseconds(), 1500LL);
  NBASE_EXPECT_EQ(nbase::unix_epoch().to_unix_seconds(), 0LL);
  NBASE_EXPECT_EQ(nbase::from_unix_seconds(5).to_unix_nanoseconds(), 5000000000LL);
}

// 秒への落とし方は「床」（負へ丸める）。Abseil の ToUnixSeconds と同じ。
NBASE_TEST(time_to_unix_seconds_floor_matches_absl) {
  NBASE_EXPECT_EQ(nbase::to_unix_seconds(nbase::from_unix_seconds(0) - milliseconds(1500)),
                  -2LL);
  NBASE_EXPECT_EQ(nbase::to_unix_milliseconds(nbase::unix_epoch() - nbase::microseconds(1500)),
                  -2LL);
  // -1 ナノ秒は -1 ミリ秒（床）。
  NBASE_EXPECT_EQ(nbase::to_unix_milliseconds(nbase::unix_epoch() -
                                              nbase::nanoseconds(1)),
                  -1LL);
  // -1 ナノ秒は -1 秒（床）。
  NBASE_EXPECT_EQ(nbase::to_unix_seconds(nbase::unix_epoch() - nbase::nanoseconds(1)), -1LL);
}

NBASE_TEST(time_arithmetic_and_comparison) {
  const time a = nbase::from_unix_seconds(100);
  const time b = nbase::from_unix_seconds(200);
  NBASE_EXPECT_EQ((a + seconds(50)).to_unix_seconds(), 150LL);
  NBASE_EXPECT_EQ((b - seconds(50)).to_unix_seconds(), 150LL);
  NBASE_EXPECT_EQ((b - a).to_int64_seconds(), 100LL);
  NBASE_EXPECT_TRUE(a < b);
  NBASE_EXPECT_TRUE(a != b);
  NBASE_EXPECT_TRUE(nbase::unix_epoch() == time::from_unix_seconds(0));
  NBASE_EXPECT_TRUE(nbase::infinite_past() < a);
  NBASE_EXPECT_TRUE(nbase::infinite_future() > b);
  NBASE_EXPECT_TRUE(nbase::infinite_future().is_infinite_future());
  NBASE_EXPECT_TRUE(nbase::infinite_past().is_infinite_past());
}

// civil の正規化。Abseil と同じ結果になる事を確かめた値。
NBASE_TEST(civil_day_normalizes) {
  const civil_day a(2026, 2, 30);
  NBASE_EXPECT_EQ(a.year(), 2026);
  NBASE_EXPECT_EQ(a.month(), 3);
  NBASE_EXPECT_EQ(a.day(), 2);

  const civil_day b(2026, 13, 1);
  NBASE_EXPECT_EQ(b.year(), 2027);
  NBASE_EXPECT_EQ(b.month(), 1);
  NBASE_EXPECT_EQ(b.day(), 1);

  // 月の始まりから前へ。
  const civil_day c(2026, 1, 0);
  NBASE_EXPECT_EQ(c.year(), 2025);
  NBASE_EXPECT_EQ(c.month(), 12);
  NBASE_EXPECT_EQ(c.day(), 31);

  // うるう年の 2 月 29 日。
  const civil_day leap(2024, 2, 29);
  NBASE_EXPECT_EQ(leap.month(), 2);
  NBASE_EXPECT_EQ(leap.day(), 29);
  // うるう年でない年の 2 月 29 日は 3 月 1 日。
  const civil_day not_leap(2026, 2, 29);
  NBASE_EXPECT_EQ(not_leap.month(), 3);
  NBASE_EXPECT_EQ(not_leap.day(), 1);
}

NBASE_TEST(civil_day_arithmetic) {
  // 月末を跨ぐ。
  const civil_day a(2026, 1, 31);
  const civil_day b = a + 1;
  NBASE_EXPECT_EQ(b.month(), 2);
  NBASE_EXPECT_EQ(b.day(), 1);
  // 年末を跨ぐ。
  const civil_day c(2026, 12, 31);
  const civil_day d = c + 1;
  NBASE_EXPECT_EQ(d.year(), 2027);
  NBASE_EXPECT_EQ(d.month(), 1);
  NBASE_EXPECT_EQ(d.day(), 1);
  // 差は日数。
  NBASE_EXPECT_EQ(civil_day(2026, 3, 1) - civil_day(2026, 2, 1), 28LL);
  NBASE_EXPECT_EQ(civil_day(2024, 3, 1) - civil_day(2024, 2, 1), 29LL);
  NBASE_EXPECT_EQ(civil_day(2026, 1, 1) - civil_day(2026, 1, 1), 0LL);
  // 戻る方向。
  NBASE_EXPECT_EQ((civil_day(2026, 1, 1) - 1).year(), 2025LL);
  NBASE_EXPECT_EQ((civil_day(2026, 1, 1) - 1).month(), 12);
}

// 曜日。monday=0 ... sunday=6（Abseil と同じ）。
// mozc の date_util.cc がこの順序で「月火水木金土日」を引く。
NBASE_TEST(weekday_order_matches_absl) {
  NBASE_EXPECT_EQ(static_cast<int>(nbase::get_weekday(civil_day(2026, 9, 16))), 2);
  NBASE_EXPECT_EQ(static_cast<int>(nbase::get_weekday(civil_day(2026, 9, 20))), 6);
  // 1970-01-01 は木曜日（monday=0 なので 3）。
  NBASE_EXPECT_EQ(static_cast<int>(nbase::get_weekday(civil_day(1970, 1, 1))), 3);
  // 月曜と日曜。
  NBASE_EXPECT_EQ(static_cast<int>(nbase::get_weekday(civil_day(2026, 9, 14))), 0);
  NBASE_EXPECT_EQ(static_cast<int>(nbase::get_weekday(civil_day(2026, 9, 13))), 6);
  // 名前。
  NBASE_EXPECT_STREQ(nbase::weekday_name(nbase::weekday::monday), "Monday");
  NBASE_EXPECT_STREQ(nbase::weekday_abbreviation(nbase::weekday::sunday), "Sun");
}

NBASE_TEST(civil_month_and_year) {
  const civil_month a(2026, 12);
  const civil_month b = a + 1;
  NBASE_EXPECT_EQ(b.year(), 2027);
  NBASE_EXPECT_EQ(b.month(), 1);
  // 負の方向。
  const civil_month c = civil_month(2026, 1) - 1;
  NBASE_EXPECT_EQ(c.year(), 2025);
  NBASE_EXPECT_EQ(c.month(), 12);
  // 月の差。
  NBASE_EXPECT_EQ(civil_month(2024, 3) - civil_month(2024, 2), 1LL);
  NBASE_EXPECT_EQ(civil_month(2026, 1) - civil_month(2025, 1), 12LL);
  // 13 月は翌年へ。
  const civil_month normalized(2026, 13);
  NBASE_EXPECT_EQ(normalized.year(), 2027);
  NBASE_EXPECT_EQ(normalized.month(), 1);

  NBASE_EXPECT_EQ((civil_year(2026) + 1).year(), 2027LL);
  NBASE_EXPECT_EQ((civil_year(2026) - 1).year(), 2025LL);
  NBASE_EXPECT_EQ(civil_year(2026) - civil_year(2020), 6LL);
}

NBASE_TEST(civil_second_and_minute) {
  const civil_second a(2026, 1, 1, 0, 0, 5);
  const civil_second b(2026, 1, 1, 0, 0, 0);
  NBASE_EXPECT_EQ(a - b, 5LL);
  // 時分秒の取り出し。
  const civil_second c(2026, 9, 16, 12, 34, 56);
  NBASE_EXPECT_EQ(c.year(), 2026);
  NBASE_EXPECT_EQ(c.month(), 9);
  NBASE_EXPECT_EQ(c.day(), 16);
  NBASE_EXPECT_EQ(c.hour(), 12);
  NBASE_EXPECT_EQ(c.minute(), 34);
  NBASE_EXPECT_EQ(c.second(), 56);
  // 範囲外の正規化（25 時は翌日の 1 時）。
  const civil_second d(2026, 1, 1, 25, 0, 0);
  NBASE_EXPECT_EQ(d.hour(), 1);
  NBASE_EXPECT_EQ(d.day(), 2);

  const nbase::civil_minute m(2026, 9, 16, 12, 34);
  NBASE_EXPECT_EQ(m.hour(), 12);
  NBASE_EXPECT_EQ(m.minute(), 34);
}

// 時間帯。UTC と固定の差。
NBASE_TEST(time_zone_utc_and_fixed) {
  NBASE_EXPECT_EQ(nbase::utc_time_zone().offset_of(nbase::unix_epoch()).seconds, 0);
  NBASE_EXPECT_EQ(nbase::fixed_time_zone(9 * 3600).offset_of(nbase::unix_epoch()).seconds,
                  32400);
  NBASE_EXPECT_EQ(nbase::fixed_time_zone(-5 * 3600).offset_of(nbase::unix_epoch()).seconds,
                  -18000);
  // 夏時間は持たない（固定の差なので）。
  NBASE_EXPECT_FALSE(
      nbase::fixed_time_zone(9 * 3600).offset_of(nbase::unix_epoch()).is_dst);
  // UTC の略称。
  NBASE_EXPECT_STREQ(nbase::utc_time_zone().offset_of(nbase::unix_epoch()).abbreviation,
                     "UTC");
}

NBASE_TEST(from_civil_and_to_civil) {
  // 1970-01-01 00:00:01 UTC は 1 秒。
  NBASE_EXPECT_EQ(
      nbase::from_civil(civil_second(1970, 1, 1, 0, 0, 1), nbase::utc_time_zone())
          .to_unix_seconds(),
      1LL);
  // -1 秒は 1969-12-31 23:59:59。
  const civil_second c =
      nbase::to_civil_second(nbase::from_unix_seconds(-1), nbase::utc_time_zone());
  NBASE_EXPECT_EQ(c.year(), 1969);
  NBASE_EXPECT_EQ(c.month(), 12);
  NBASE_EXPECT_EQ(c.day(), 31);
  NBASE_EXPECT_EQ(c.hour(), 23);
  NBASE_EXPECT_EQ(c.minute(), 59);
  NBASE_EXPECT_EQ(c.second(), 59);

  // civil_day からの変換と、戻し。
  const civil_day day(2026, 9, 16);
  const time t = nbase::from_civil(day, nbase::utc_time_zone());
  NBASE_EXPECT_EQ(nbase::to_civil_day(t, nbase::utc_time_zone()), day);
  NBASE_EXPECT_EQ(nbase::to_civil_month(t, nbase::utc_time_zone()).month(), 9);
  NBASE_EXPECT_EQ(nbase::to_civil_year(t, nbase::utc_time_zone()).year(), 2026LL);

  // 固定の差（+09:00）では、UTC より 9 時間進んでいる。
  const time utc_noon = nbase::from_unix_seconds(1700000000);  // 2023-11-14T22:13:20Z
  const nbase::time_zone tokyo = nbase::fixed_time_zone(9 * 3600);
  NBASE_EXPECT_EQ(nbase::to_civil_hour(utc_noon, tokyo).hour(), 7);
  NBASE_EXPECT_EQ(nbase::to_civil_day(utc_noon, tokyo).day(), 15);
}

// local_time_zone() は利用者の時間帯。この試験は**ホスト**で走る：Nocturne の設定も時計も無いので UTC。
// Nocturne の上では n_time_zone_user() の差を返す（nbase/time.h の user_offset）。
NBASE_TEST(local_time_zone_is_the_users_zone) {
  NBASE_EXPECT_EQ(nbase::local_time_zone().offset_of(nbase::unix_epoch()).seconds, 0);
  NBASE_EXPECT_FALSE(nbase::local_time_zone().is_fixed());
}

// format_time。Abseil の実物と同じ出力になる事を確かめた文字列。
NBASE_TEST(format_time_matches_absl) {
  const time t = nbase::from_unix_seconds(1700000000);  // 2023-11-14T22:13:20Z
  NBASE_EXPECT_STREQ(
      nbase::format_time("%Y %m %d %H %M %S %A %a %B %b %j %p %e %-m %-d", t,
                         nbase::utc_time_zone()),
      "2023 11 14 22 13 20 Tuesday Tue November Nov 318 PM 14 11 14");
  // 個別に。
  NBASE_EXPECT_STREQ(nbase::format_time("%Y", t, nbase::utc_time_zone()), "2023");
  NBASE_EXPECT_STREQ(nbase::format_time("%m", t, nbase::utc_time_zone()), "11");
  NBASE_EXPECT_STREQ(nbase::format_time("%d", t, nbase::utc_time_zone()), "14");
  NBASE_EXPECT_STREQ(nbase::format_time("%H", t, nbase::utc_time_zone()), "22");
  NBASE_EXPECT_STREQ(nbase::format_time("%A", t, nbase::utc_time_zone()), "Tuesday");
  NBASE_EXPECT_STREQ(nbase::format_time("%a", t, nbase::utc_time_zone()), "Tue");
  NBASE_EXPECT_STREQ(nbase::format_time("%B", t, nbase::utc_time_zone()), "November");
  NBASE_EXPECT_STREQ(nbase::format_time("%b", t, nbase::utc_time_zone()), "Nov");
  NBASE_EXPECT_STREQ(nbase::format_time("%j", t, nbase::utc_time_zone()), "318");
  NBASE_EXPECT_STREQ(nbase::format_time("%p", t, nbase::utc_time_zone()), "PM");
  // %% は %。
  NBASE_EXPECT_STREQ(nbase::format_time("100%%", t, nbase::utc_time_zone()), "100%");
  // 書式に無い文字はそのまま。
  NBASE_EXPECT_STREQ(nbase::format_time("abc", t, nbase::utc_time_zone()), "abc");
  // mozc の date_rewriter が使う形。
  NBASE_EXPECT_STREQ(nbase::format_time("%d/%2.2d/%2.2d", t, nbase::utc_time_zone()),
                     "14/%2.2d/%2.2d");
}

// 無限大は Abseil と同じ文字列になる。
NBASE_TEST(format_time_infinite) {
  NBASE_EXPECT_STREQ(
      nbase::format_time("%Y", nbase::infinite_future(), nbase::utc_time_zone()),
      "infinite-future");
  NBASE_EXPECT_STREQ(
      nbase::format_time("%Y", nbase::infinite_past(), nbase::utc_time_zone()),
      "infinite-past");
}

// RFC3339 の往復。
NBASE_TEST(parse_time_rfc3339) {
  time t;
  std::string error;
  NBASE_EXPECT_TRUE(
      nbase::parse_time(nbase::rfc3339_full, "2023-11-14T22:13:20Z", &t, &error));
  NBASE_EXPECT_EQ(t.to_unix_seconds(), 1700000000LL);
  NBASE_EXPECT_STREQ(error, "");
  // 書ける（往復する）。
  NBASE_EXPECT_STREQ(nbase::format_time(nbase::rfc3339_full, t, nbase::utc_time_zone()),
                     "2023-11-14T22:13:20+00:00");

  // 時間帯の差。
  NBASE_EXPECT_TRUE(nbase::parse_time(nbase::rfc3339_full, "2023-11-15T07:13:20+09:00", &t,
                                      &error));
  NBASE_EXPECT_EQ(t.to_unix_seconds(), 1700000000LL);

  // 小数部。
  NBASE_EXPECT_TRUE(nbase::parse_time(nbase::rfc3339_full, "2023-11-14T22:13:20.5Z", &t,
                                      &error));
  NBASE_EXPECT_EQ(nbase::to_unix_milliseconds(t), 1700000000500LL);
  NBASE_EXPECT_TRUE(nbase::parse_time(nbase::rfc3339_full, "2023-11-14T22:13:20.123456789Z",
                                      &t, &error));
  NBASE_EXPECT_EQ(t.to_unix_nanoseconds(), 1700000000123456789LL);

  // 読めない物は false で、error に理由。
  NBASE_EXPECT_FALSE(nbase::parse_time(nbase::rfc3339_full, "2023-11-14 22:13:20", &t,
                                       &error));
  NBASE_EXPECT_FALSE(error.empty());
  NBASE_EXPECT_FALSE(
      nbase::parse_time(nbase::rfc3339_full, "2023-11-14T22:13:20", &t, &error));
  NBASE_EXPECT_FALSE(nbase::parse_time(nbase::rfc3339_full, "not a time", &t, &error));
  NBASE_EXPECT_FALSE(nbase::parse_time(nbase::rfc3339_full, "", &t, &error));
}

// now() は妥当な所を返す（2020 年より後、2100 年より前）。
NBASE_TEST(now_is_sane) {
  const time t = nbase::now();
  NBASE_EXPECT_TRUE(t > nbase::from_unix_seconds(1577836800));   // 2020-01-01
  NBASE_EXPECT_TRUE(t < nbase::from_unix_seconds(4102444800));   // 2100-01-01
  // 単調な時計も読める。
  NBASE_EXPECT_TRUE(nbase::monotonic_nanoseconds() > 0);
  // 少し眠る。戻ってくる事だけを見る（時間は測らない）。
  nbase::sleep_for(milliseconds(1));
  NBASE_EXPECT_TRUE(nbase::monotonic_nanoseconds() > 0);
}

}  // namespace