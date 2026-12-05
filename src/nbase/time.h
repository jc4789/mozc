// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// 時間。Abseil の absl/time/time.h・civil_time.h・clock.h・format.h に当たる。
//
// この見出しが引き受けるのは四つ：
//  1. duration  — 長さ（int64 のナノ秒）
//  2. time      — 瞬間（1970-01-01 UTC からの int64 のナノ秒）
//  3. civil_*   — 暦の日付と時刻（時間帯を持たない「2026 年 9 月 16 日 12 時 34 分」）
//  4. time_zone — 瞬間と暦の間の変換、および format_time / parse_time
//
// 決めた事：
//  - duration と time は int64 のナノ秒一つで持つ。Abseil は 128 bit（秒と 4 分の 1 秒）で
//    持つが、nbase は 64 bit にする。理由：Nocturne の時計（n_clock_wall）が int64 の
//    ナノ秒を返す事と、mozc が扱う範囲（1970 から数百年）が 64 bit に収まる事。
//    範囲は 1678 年から 2262 年まで。mozc の用途には十分。
//    この為、Abseil と違って「秒の 4 分の 1 まで表現できる」細かさは無い。
//  - 溢れたら飽和する（Abseil と同じ）。落ちない。
//  - civil_* は Abseil と同じく「範囲外の値を正規化する」
//    （CivilDay(2026, 2, 30) は 3 月 2 日になる）。これは mozc が当てにしている。
//  - weekday は monday=0 ... sunday=6（Abseil と同じ）。この順序は mozc の
//    base/date_util.cc が「月火水木金土日」の配列を引くのに使っている。変えてはいけない。
//  - time_zone は三つ：utc_time_zone() / fixed_time_zone(秒) / local_time_zone()。
//    local_time_zone() は今の所 UTC を返す。理由と、将来の置き換え先は下に書いた。
//  - format_time は strftime の形の内、mozc が使う物だけを扱う。
//  - parse_time は RFC3339 だけを扱う（mozc が使うのはこれだけ）。
#pragma once

#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <ostream>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <type_traits>

#include "nbase/string.h"

// Nocturne の上で組む時は、時計と時間帯を OS から取る。
// ホストで組む時（移植の途中の試験）は、C の時計を使う。
#if defined(__nocturne__)
#include <nocturne/core.h>
#endif

namespace nbase {

// ---------------------------------------------------------------------------
// 飽和する整数の足し算・掛け算
// ---------------------------------------------------------------------------
// duration と time は int64 のナノ秒なので、足すと溢れうる。
// Abseil は溢れを飽和させる（無限大へ寄せる）。nbase も同じにする。
namespace internal {

constexpr int64_t sat_add(int64_t a, int64_t b) {
  if (b > 0 && a > std::numeric_limits<int64_t>::max() - b) {
    return std::numeric_limits<int64_t>::max();
  }
  if (b < 0 && a < std::numeric_limits<int64_t>::min() - b) {
    return std::numeric_limits<int64_t>::min();
  }
  return a + b;
}

constexpr int64_t sat_mul(int64_t a, int64_t b) {
  if (a == 0 || b == 0) return 0;
  // 符号を分けてから、絶対値で溢れを見る。
  const bool negative = (a < 0) != (b < 0);
  const uint64_t ua = a < 0 ? (~static_cast<uint64_t>(a) + 1ULL) : static_cast<uint64_t>(a);
  const uint64_t ub = b < 0 ? (~static_cast<uint64_t>(b) + 1ULL) : static_cast<uint64_t>(b);
  const uint64_t limit = negative ? (1ULL << 63) : ((1ULL << 63) - 1ULL);
  if (ub != 0 && ua > limit / ub) {
    return negative ? std::numeric_limits<int64_t>::min()
                    : std::numeric_limits<int64_t>::max();
  }
  const uint64_t product = ua * ub;
  if (negative) {
    return product == (1ULL << 63) ? std::numeric_limits<int64_t>::min()
                                   : -static_cast<int64_t>(product);
  }
  return static_cast<int64_t>(product);
}

}  // namespace internal

// ---------------------------------------------------------------------------
// duration
// ---------------------------------------------------------------------------
// 長さ。中身は int64 のナノ秒。
//
// 無限大は、int64 の端で表す（Abseil と同じ考え方）。
//   k_infinite_positive = INT64_MAX
//   k_infinite_negative = INT64_MIN
// この二つは「無限」として扱い、足しても飽和する。
class duration {
 public:
  // 零。
  constexpr duration() = default;

  // ナノ秒から作る。普通は下の seconds() などを使う。
  static constexpr duration from_nanoseconds(int64_t ns) {
    duration d;
    d.ns_ = ns;
    return d;
  }

  // ここで作る単位。Abseil の Seconds() / Milliseconds() などに当たる。
  // テンプレートにしてあるのは、mozc が int も int64 も渡す為。
  template <typename T>
  static constexpr duration seconds(T n) {
    return from_nanoseconds(internal::sat_mul(static_cast<int64_t>(n), 1000000000LL));
  }
  template <typename T>
  static constexpr duration milliseconds(T n) {
    return from_nanoseconds(internal::sat_mul(static_cast<int64_t>(n), 1000000LL));
  }
  template <typename T>
  static constexpr duration microseconds(T n) {
    return from_nanoseconds(internal::sat_mul(static_cast<int64_t>(n), 1000LL));
  }
  template <typename T>
  static constexpr duration nanoseconds(T n) {
    return from_nanoseconds(static_cast<int64_t>(n));
  }
  template <typename T>
  static constexpr duration minutes(T n) {
    return from_nanoseconds(internal::sat_mul(static_cast<int64_t>(n), 60000000000LL));
  }
  template <typename T>
  static constexpr duration hours(T n) {
    return from_nanoseconds(internal::sat_mul(static_cast<int64_t>(n), 3600000000000LL));
  }

  static constexpr duration zero() { return duration(); }
  static constexpr duration infinite() {
    return from_nanoseconds(std::numeric_limits<int64_t>::max());
  }

  constexpr int64_t nanoseconds_value() const { return ns_; }

  constexpr bool is_zero() const { return ns_ == 0; }
  constexpr bool is_infinite() const {
    return ns_ == std::numeric_limits<int64_t>::max() ||
           ns_ == std::numeric_limits<int64_t>::min();
  }
  constexpr bool is_positive_infinity() const {
    return ns_ == std::numeric_limits<int64_t>::max();
  }
  constexpr bool is_negative_infinity() const {
    return ns_ == std::numeric_limits<int64_t>::min();
  }

  // 単位へ落とす。端数は零へ向かって切り捨てる（Abseil と同じ）。
  //
  // 注意：Abseil の ToInt64Seconds は「負で端数がある時は +1 する」ので、
  // -1.5 秒は -1 になる。nbase も同じにしてある（下の to_int64_seconds を見よ）。
  constexpr int64_t to_int64_nanoseconds() const { return ns_; }
  constexpr int64_t to_int64_microseconds() const { return ns_ / 1000; }
  constexpr int64_t to_int64_milliseconds() const { return ns_ / 1000000; }
  constexpr int64_t to_int64_seconds() const {
    // 端数は切り捨て（零へ向かって）。
    if (ns_ == std::numeric_limits<int64_t>::min()) {
      return std::numeric_limits<int64_t>::min();
    }
    return ns_ / 1000000000LL;
  }
  constexpr int64_t to_int64_minutes() const {
    if (ns_ == std::numeric_limits<int64_t>::min()) {
      return std::numeric_limits<int64_t>::min();
    }
    return ns_ / 60000000000LL;
  }
  constexpr int64_t to_int64_hours() const {
    if (ns_ == std::numeric_limits<int64_t>::min()) {
      return std::numeric_limits<int64_t>::min();
    }
    return ns_ / 3600000000000LL;
  }

  constexpr double to_double_seconds() const {
    return static_cast<double>(ns_) / 1e9;
  }

  // 符号を残した絶対値。
  constexpr duration abs() const {
    return ns_ < 0 ? from_nanoseconds(ns_ == std::numeric_limits<int64_t>::min()
                                          ? std::numeric_limits<int64_t>::max()
                                          : -ns_)
                   : *this;
  }
  constexpr duration operator-() const {
    if (ns_ == std::numeric_limits<int64_t>::min()) {
      return from_nanoseconds(std::numeric_limits<int64_t>::max());
    }
    return from_nanoseconds(-ns_);
  }

  // 足し算・引き算。飽和する。
  friend constexpr duration operator+(duration a, duration b) {
    return from_nanoseconds(internal::sat_add(a.ns_, b.ns_));
  }

  // 足し込む。mozc の stopwatch と clock_mock が `elapsed_ += GetElapsed()` と書く。
  // 飽和は operator+ と同じ（Abseil も += を持つ）。
  constexpr duration& operator+=(duration other) {
    ns_ = internal::sat_add(ns_, other.ns_);
    return *this;
  }
  constexpr duration& operator-=(duration other) {
    ns_ = internal::sat_add(
        ns_, other.ns_ == std::numeric_limits<int64_t>::min()
                 ? std::numeric_limits<int64_t>::max()
                 : -other.ns_);
    return *this;
  }
  friend constexpr duration operator-(duration a, duration b) {
    return from_nanoseconds(internal::sat_add(a.ns_,
                                              b.ns_ == std::numeric_limits<int64_t>::min()
                                                  ? std::numeric_limits<int64_t>::max()
                                                  : -b.ns_));
  }

  // 単位での割り算。duration / unit は「その単位でいくつ」を返す。
  // mozc は Milliseconds(1500) / Seconds(1) のような書き方をする。
  constexpr int64_t operator/(duration unit) const {
    if (unit.ns_ == 0) return 0;  // 零で割らない（Abseil は落ちる）
    return ns_ / unit.ns_;
  }
  constexpr duration operator*(int64_t n) const {
    return from_nanoseconds(internal::sat_mul(ns_, n));
  }
  // 数が先に来る形（2 * interval()）。Abseil の Duration も両方を受ける。
  friend constexpr duration operator*(int64_t n, duration d) { return d * n; }
  constexpr duration operator/(int64_t n) const {
    return from_nanoseconds(n == 0 ? 0 : ns_ / n);
  }

  friend constexpr bool operator==(duration a, duration b) { return a.ns_ == b.ns_; }
  friend constexpr bool operator!=(duration a, duration b) { return a.ns_ != b.ns_; }
  friend constexpr bool operator<(duration a, duration b) { return a.ns_ < b.ns_; }
  friend constexpr bool operator<=(duration a, duration b) { return a.ns_ <= b.ns_; }
  friend constexpr bool operator>(duration a, duration b) { return a.ns_ > b.ns_; }
  friend constexpr bool operator>=(duration a, duration b) { return a.ns_ >= b.ns_; }

 private:
  int64_t ns_ = 0;
};

// 綴りを短くする別名。Abseil の absl::Duration に当たる。
using duration_t = duration;

// std::ostream への書き出し。Abseil の Duration は operator<< を持ち、mozc は
// LOG の中で長さをそのまま流す（session/session_handler.cc）。
// 形は Abseil に似せて「1.5s」「300ms」のような単位付きにする。人が読む為だけの物。
inline std::ostream& operator<<(std::ostream& os, duration d) {
  const int64_t ns = d.nanoseconds_value();
  if (d.is_infinite()) return os << (ns < 0 ? "-inf" : "inf");
  const bool negative = ns < 0;
  const uint64_t abs_ns = negative ? static_cast<uint64_t>(-(ns + 1)) + 1
                                   : static_cast<uint64_t>(ns);
  if (negative) os << '-';
  // 大きい単位から選ぶ。端数は次の単位へ送る。
  if (abs_ns >= 3600000000000ULL) {
    os << (abs_ns / 3600000000000ULL) << 'h';
    const uint64_t rest = (abs_ns % 3600000000000ULL) / 60000000000ULL;
    if (rest != 0) os << rest << 'm';
  } else if (abs_ns >= 60000000000ULL) {
    os << (abs_ns / 60000000000ULL) << 'm';
    const uint64_t rest = (abs_ns % 60000000000ULL) / 1000000000ULL;
    if (rest != 0) os << rest << 's';
  } else if (abs_ns >= 1000000000ULL) {
    os << (abs_ns / 1000000000ULL) << 's';
    const uint64_t rest = (abs_ns % 1000000000ULL) / 1000000ULL;
    if (rest != 0) os << rest << "ms";
  } else if (abs_ns >= 1000000ULL) {
    os << (abs_ns / 1000000ULL) << "ms";
  } else if (abs_ns >= 1000ULL) {
    os << (abs_ns / 1000ULL) << "us";
  } else {
    os << abs_ns << "ns";
  }
  return os;
}

// 単位を作る関数。Abseil の absl::Seconds(1) の形。
// mozc はあちこちでこれを書くので、名前をそのままにしてある。
template <typename T>
constexpr duration seconds(T n) {
  return duration::seconds(n);
}
template <typename T>
constexpr duration milliseconds(T n) {
  return duration::milliseconds(n);
}
template <typename T>
constexpr duration microseconds(T n) {
  return duration::microseconds(n);
}
template <typename T>
constexpr duration nanoseconds(T n) {
  return duration::nanoseconds(n);
}
template <typename T>
constexpr duration minutes(T n) {
  return duration::minutes(n);
}
template <typename T>
constexpr duration hours(T n) {
  return duration::hours(n);
}

inline constexpr duration zero_duration() { return duration(); }
inline constexpr duration infinite_duration() { return duration::infinite(); }

inline constexpr int64_t to_int64_seconds(duration d) { return d.to_int64_seconds(); }
inline constexpr int64_t to_int64_milliseconds(duration d) {
  return d.to_int64_milliseconds();
}
inline constexpr int64_t to_int64_microseconds(duration d) {
  return d.to_int64_microseconds();
}
inline constexpr int64_t to_int64_nanoseconds(duration d) {
  return d.to_int64_nanoseconds();
}
inline constexpr double to_double_seconds(duration d) { return d.to_double_seconds(); }

// ---------------------------------------------------------------------------
// time
// ---------------------------------------------------------------------------
// 瞬間。中身は 1970-01-01 00:00:00 UTC からの int64 のナノ秒。
//
// 表現できる範囲は 1678 年から 2262 年まで（int64 のナノ秒の限界）。
// mozc は 1970 から数百年しか扱わないので足りる。
// 無限大は int64 の端（duration と同じ）。
class time {
 public:
  constexpr time() = default;

  static constexpr time from_nanoseconds(int64_t ns) {
    time t;
    t.ns_ = ns;
    return t;
  }

  // 1970-01-01 00:00:00 UTC。
  static constexpr time unix_epoch() { return from_nanoseconds(0); }
  static constexpr time infinite_past() {
    return from_nanoseconds(std::numeric_limits<int64_t>::min());
  }
  static constexpr time infinite_future() {
    return from_nanoseconds(std::numeric_limits<int64_t>::max());
  }

  static constexpr time from_unix_seconds(int64_t s) {
    return from_nanoseconds(internal::sat_mul(s, 1000000000LL));
  }
  static constexpr time from_unix_milliseconds(int64_t ms) {
    return from_nanoseconds(internal::sat_mul(ms, 1000000LL));
  }

  // Unix の秒へ。端数は床へ落とす（Abseil の ToUnixSeconds と同じ）。
  // 注意：切り捨てではなく床なので、-1.5 秒は -2 になる（Abseil と同じ）。
  constexpr int64_t to_unix_seconds() const {
    if (ns_ == std::numeric_limits<int64_t>::min()) {
      return std::numeric_limits<int64_t>::min();
    }
    if (ns_ >= 0) return ns_ / 1000000000LL;
    // 負の時は床。端数があれば 1 引く。
    return (ns_ - 999999999LL) / 1000000000LL;
  }
  constexpr int64_t to_unix_milliseconds() const {
    if (ns_ == std::numeric_limits<int64_t>::min()) {
      return std::numeric_limits<int64_t>::min();
    }
    if (ns_ >= 0) return ns_ / 1000000LL;
    return (ns_ - 999999LL) / 1000000LL;
  }
  constexpr int64_t to_unix_nanoseconds() const { return ns_; }

  constexpr bool is_infinite() const {
    return ns_ == std::numeric_limits<int64_t>::max() ||
           ns_ == std::numeric_limits<int64_t>::min();
  }
  constexpr bool is_infinite_future() const {
    return ns_ == std::numeric_limits<int64_t>::max();
  }
  constexpr bool is_infinite_past() const {
    return ns_ == std::numeric_limits<int64_t>::min();
  }

  friend constexpr bool operator==(time a, time b) { return a.ns_ == b.ns_; }
  friend constexpr bool operator!=(time a, time b) { return a.ns_ != b.ns_; }
  friend constexpr bool operator<(time a, time b) { return a.ns_ < b.ns_; }
  friend constexpr bool operator<=(time a, time b) { return a.ns_ <= b.ns_; }
  friend constexpr bool operator>(time a, time b) { return a.ns_ > b.ns_; }
  friend constexpr bool operator>=(time a, time b) { return a.ns_ >= b.ns_; }

  friend constexpr time operator+(time t, duration d) {
    return from_nanoseconds(internal::sat_add(t.ns_, d.nanoseconds_value()));
  }

  // 時を進める。mozc の clock_mock が `time_ += delta` と書く（Abseil の Time も += を持つ）。
  constexpr time& operator+=(duration d) {
    ns_ = internal::sat_add(ns_, d.nanoseconds_value());
    return *this;
  }
  constexpr time& operator-=(duration d) {
    const int64_t dns = d.nanoseconds_value();
    ns_ = internal::sat_add(
        ns_, dns == std::numeric_limits<int64_t>::min() ? std::numeric_limits<int64_t>::max()
                                                        : -dns);
    return *this;
  }
  friend constexpr time operator-(time t, duration d) {
    const int64_t dns = d.nanoseconds_value();
    return from_nanoseconds(internal::sat_add(
        t.ns_, dns == std::numeric_limits<int64_t>::min() ? std::numeric_limits<int64_t>::max()
                                                          : -dns));
  }
  friend constexpr duration operator-(time a, time b) {
    if (a.ns_ >= 0 && b.ns_ < 0 && a.ns_ > std::numeric_limits<int64_t>::max() + b.ns_) {
      return duration::infinite();
    }
    if (a.ns_ < 0 && b.ns_ >= 0 && a.ns_ < std::numeric_limits<int64_t>::min() + b.ns_) {
      return duration::from_nanoseconds(std::numeric_limits<int64_t>::min());
    }
    return duration::from_nanoseconds(a.ns_ - b.ns_);
  }

 private:
  int64_t ns_ = 0;
};

inline constexpr time unix_epoch() { return time::unix_epoch(); }
inline constexpr time infinite_past() { return time::infinite_past(); }
inline constexpr time infinite_future() { return time::infinite_future(); }
inline constexpr time from_unix_seconds(int64_t s) { return time::from_unix_seconds(s); }
inline constexpr time from_unix_milliseconds(int64_t ms) {
  return time::from_unix_milliseconds(ms);
}
inline constexpr int64_t to_unix_seconds(time t) { return t.to_unix_seconds(); }
inline constexpr int64_t to_unix_milliseconds(time t) { return t.to_unix_milliseconds(); }

// Abseil の綴り（to_unix_millis / from_unix_millis）。mozc は短い方で書く
// （composer/composer.cc）。同じ物の別名で、別の実装ではない。
inline constexpr int64_t to_unix_millis(time t) { return t.to_unix_milliseconds(); }
inline constexpr time from_unix_millis(int64_t ms) {
  return time::from_unix_milliseconds(ms);
}
inline constexpr int64_t to_unix_nanoseconds(time t) { return t.to_unix_nanoseconds(); }

// ---------------------------------------------------------------------------
// weekday
// ---------------------------------------------------------------------------
// 曜日。monday=0 ... sunday=6。Abseil と同じ順序。
//
// この順序を変えてはいけない：mozc の base/date_util.cc が
//   static_cast<int>(absl::GetWeekday(day)) で {"月","火","水","木","金","土","日"} を引く。
// 順序が変わると曜日の表示が全部ずれる。
enum class weekday : int {
  monday = 0,
  tuesday = 1,
  wednesday = 2,
  thursday = 3,
  friday = 4,
  saturday = 5,
  sunday = 6,
};

inline std::string_view weekday_name(weekday w) {
  switch (w) {
    case weekday::monday: return "Monday";
    case weekday::tuesday: return "Tuesday";
    case weekday::wednesday: return "Wednesday";
    case weekday::thursday: return "Thursday";
    case weekday::friday: return "Friday";
    case weekday::saturday: return "Saturday";
    case weekday::sunday: return "Sunday";
  }
  return "";
}

inline std::string_view weekday_abbreviation(weekday w) {
  switch (w) {
    case weekday::monday: return "Mon";
    case weekday::tuesday: return "Tue";
    case weekday::wednesday: return "Wed";
    case weekday::thursday: return "Thu";
    case weekday::friday: return "Fri";
    case weekday::saturday: return "Sat";
    case weekday::sunday: return "Sun";
  }
  return "";
}

// ---------------------------------------------------------------------------
// 暦（civil time）
// ---------------------------------------------------------------------------
// 「2026 年 9 月 16 日 12 時 34 分 56 秒」のように、時間帯を持たない日付と時刻。
//
// Abseil と同じく、範囲外の値は正規化する：
//   CivilDay(2026, 2, 30) → 2026-03-02
//   CivilDay(2026, 13, 1) → 2027-01-01
//   CivilDay(2026, 1, 31) + 1 日 → 2026-02-01
// mozc はこれを当てにしている（rewriter の日付の計算）。
//
// 内部では「1970-01-01 からの通日」と「その日の秒」で持つ。
// こうすると足し算と引き算が単純になり、正規化も一箇所で済む。

namespace internal {

// 閏年か。グレゴリオ暦の規則。
constexpr bool is_leap_year(int64_t y) {
  return y % 4 == 0 && (y % 100 != 0 || y % 400 == 0);
}

// その月の日数。
constexpr int days_in_month(int64_t y, int m) {
  constexpr int k_days[] = {0,  31, 28, 31, 30, 31, 30,
                            31, 31, 30, 31, 30, 31};
  if (m < 1 || m > 12) return 30;  // 正規化の途中でだけ通る
  return k_days[m] + ((m == 2 && is_leap_year(y)) ? 1 : 0);
}

// 1970-01-01 からの通日。Howard Hinnant の days_from_civil と同じ算法。
// 年を 400 年周期に分けて、その中での日を数える。負の年でも正しく動く。
constexpr int64_t days_from_civil(int64_t y, int m, int d) {
  y -= (m <= 2) ? 1 : 0;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const int64_t yoe = y - era * 400;                                  // [0, 399]
  const int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;  // [0, 365]
  const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;           // [0, 146096]
  return era * 146097 + doe - 719468;
}

// 通日から年・月・日へ。
constexpr void civil_from_days(int64_t z, int64_t* y, int* m, int* d) {
  z += 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const int64_t doe = z - era * 146097;                                        // [0, 146096]
  const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;    // [0, 399]
  const int64_t yy = yoe + era * 400;
  const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);                  // [0, 365]
  const int64_t mp = (5 * doy + 2) / 153;                                       // [0, 11]
  *d = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);                          // [1, 31]
  *m = static_cast<int>(mp + (mp < 10 ? 3 : -9));                               // [1, 12]
  *y = yy + ((*m <= 2) ? 1 : 0);
}

// 通日から曜日。1970-01-01 は木曜日（monday=0 なので 3）。
constexpr weekday weekday_from_days(int64_t z) {
  // C++ の % は負で負を返すので、床の剰余にする。
  int64_t r = (z + 3) % 7;
  if (r < 0) r += 7;
  return static_cast<weekday>(r);
}

// 年月日と一日の秒を、正規化された形にまとめる。
// 範囲外の値（2 月 30 日、13 月、25 時など）をここで全部畳む。
struct civil_fields {
  int64_t days = 0;  // 1970-01-01 からの通日
  int64_t sod = 0;   // その日の最初からの秒 [0, 86400)
  int64_t sub = 0;   // 秒の下（ナノ秒）。format_time は使わないが、将来の為に持つ
};

constexpr civil_fields normalize_civil(int64_t y, int64_t mon, int64_t d, int64_t h,
                                       int64_t mi, int64_t s) {
  civil_fields out;
  // 先ず月を年へ畳む。月は 1 始まりなので、0 始まりに直してから割る。
  int64_t m0 = mon - 1;
  int64_t carry_years = m0 / 12;
  int64_t m = m0 % 12;
  if (m < 0) {
    m += 12;
    --carry_years;
  }
  const int64_t year = y + carry_years;
  const int month = static_cast<int>(m) + 1;  // [1, 12]
  // 日は、その月の 1 日からの通日として足す（範囲外の日もここで畳まれる）。
  const int64_t days = days_from_civil(year, month, 1) + (d - 1);
  // 時・分・秒を一日の秒へ。
  const int64_t total_seconds = h * 3600 + mi * 60 + s;
  int64_t extra_days = total_seconds / 86400;
  int64_t sod = total_seconds % 86400;
  if (sod < 0) {
    sod += 86400;
    --extra_days;
  }
  out.days = days + extra_days;
  out.sod = sod;
  return out;
}

}  // namespace internal

// 暦の「日」。年月日を持つ。
//
// 中身は通日一つなので、足し算・引き算・比較が速い。
// mozc は CivilDay + 日数、CivilDay - CivilDay（日数の差）をよく書く。
class civil_day {
 public:
  civil_day() = default;

  // 年月日から作る。範囲外は正規化する。
  civil_day(int64_t y, int mon, int d) {
    const internal::civil_fields f = internal::normalize_civil(y, mon, d, 0, 0, 0);
    days_ = f.days;
  }

  // 通日から作る（内部用）。
  static constexpr civil_day from_days(int64_t days) {
    civil_day c;
    c.days_ = days;
    return c;
  }

  constexpr int64_t year() const {
    int64_t y;
    int m, d;
    internal::civil_from_days(days_, &y, &m, &d);
    return y;
  }
  constexpr int month() const {
    int64_t y;
    int m, d;
    internal::civil_from_days(days_, &y, &m, &d);
    return m;
  }
  constexpr int day() const {
    int64_t y;
    int m, d;
    internal::civil_from_days(days_, &y, &m, &d);
    return d;
  }
  constexpr int64_t days_since_epoch() const { return days_; }

  // 日を足す。Abseil と同じく、月を跨いでも正しく動く。
  constexpr civil_day operator+(int64_t n) const { return from_days(days_ + n); }
  constexpr civil_day operator-(int64_t n) const { return from_days(days_ - n); }
  // 二つの日の差（日数）。
  constexpr int64_t operator-(civil_day other) const { return days_ - other.days_; }

  constexpr civil_day& operator++() { return *this = *this + 1; }
  constexpr civil_day& operator--() { return *this = *this - 1; }

  friend constexpr bool operator==(civil_day a, civil_day b) { return a.days_ == b.days_; }
  friend constexpr bool operator!=(civil_day a, civil_day b) { return a.days_ != b.days_; }
  friend constexpr bool operator<(civil_day a, civil_day b) { return a.days_ < b.days_; }
  friend constexpr bool operator<=(civil_day a, civil_day b) { return a.days_ <= b.days_; }
  friend constexpr bool operator>(civil_day a, civil_day b) { return a.days_ > b.days_; }
  friend constexpr bool operator>=(civil_day a, civil_day b) { return a.days_ >= b.days_; }

 private:
  int64_t days_ = 0;
};

// 曜日。Abseil の GetWeekday。
constexpr weekday get_weekday(civil_day day) {
  return internal::weekday_from_days(day.days_since_epoch());
}

// 暦の「月」。年と月を持つ。
class civil_month {
 public:
  civil_month() = default;

  civil_month(int64_t y, int mon) {
    // 月を 0 始まりにして畳む。
    int64_t m0 = mon - 1;
    int64_t carry = m0 / 12;
    int64_t m = m0 % 12;
    if (m < 0) {
      m += 12;
      --carry;
    }
    year_ = y + carry;
    month_ = static_cast<int>(m) + 1;
  }

  constexpr int64_t year() const { return year_; }
  constexpr int month() const { return month_; }

  constexpr civil_month operator+(int64_t n) const {
    return civil_month(year_, static_cast<int>(month_ + n));
  }
  constexpr civil_month operator-(int64_t n) const { return *this + (-n); }
  constexpr int64_t operator-(civil_month other) const {
    return (year_ - other.year_) * 12 + (month_ - other.month_);
  }

  friend constexpr bool operator==(civil_month a, civil_month b) {
    return a.year_ == b.year_ && a.month_ == b.month_;
  }
  friend constexpr bool operator!=(civil_month a, civil_month b) { return !(a == b); }
  friend constexpr bool operator<(civil_month a, civil_month b) {
    return a.year_ != b.year_ ? a.year_ < b.year_ : a.month_ < b.month_;
  }

 private:
  int64_t year_ = 1970;
  int month_ = 1;
};

// 暦の「年」。
class civil_year {
 public:
  civil_year() = default;
  explicit civil_year(int64_t y) : year_(y) {}

  constexpr int64_t year() const { return year_; }

  constexpr civil_year operator+(int64_t n) const { return civil_year(year_ + n); }
  constexpr civil_year operator-(int64_t n) const { return civil_year(year_ - n); }
  constexpr int64_t operator-(civil_year other) const { return year_ - other.year_; }

  friend constexpr bool operator==(civil_year a, civil_year b) {
    return a.year_ == b.year_;
  }
  friend constexpr bool operator!=(civil_year a, civil_year b) { return !(a == b); }
  friend constexpr bool operator<(civil_year a, civil_year b) {
    return a.year_ < b.year_;
  }

 private:
  int64_t year_ = 1970;
};

// 暦の「秒」。年月日と時分秒を持つ。
// これが一番細かい暦の型で、mozc はこれと civil_day を主に使う。
class civil_second {
 public:
  civil_second() = default;

  civil_second(int64_t y, int mon, int d, int h = 0, int mi = 0, int s = 0) {
    const internal::civil_fields f = internal::normalize_civil(y, mon, d, h, mi, s);
    days_ = f.days;
    sod_ = f.sod;
  }

  static constexpr civil_second from_days_and_second(int64_t days, int64_t sod) {
    civil_second c;
    c.days_ = days;
    c.sod_ = sod;
    return c;
  }

  constexpr int64_t year() const {
    int64_t y;
    int m, d;
    internal::civil_from_days(days_, &y, &m, &d);
    return y;
  }
  constexpr int month() const {
    int64_t y;
    int m, d;
    internal::civil_from_days(days_, &y, &m, &d);
    return m;
  }
  constexpr int day() const {
    int64_t y;
    int m, d;
    internal::civil_from_days(days_, &y, &m, &d);
    return d;
  }
  constexpr int hour() const { return static_cast<int>(sod_ / 3600); }
  constexpr int minute() const { return static_cast<int>((sod_ % 3600) / 60); }
  constexpr int second() const { return static_cast<int>(sod_ % 60); }

  constexpr int64_t days_since_epoch() const { return days_; }
  constexpr int64_t second_of_day() const { return sod_; }
  // 1970-01-01 00:00:00 からの秒（時間帯を考えない「暦の秒」）。
  constexpr int64_t unix_seconds_as_civil() const { return days_ * 86400 + sod_; }

  constexpr civil_second operator+(int64_t n) const {
    return from_unix_seconds_as_civil(unix_seconds_as_civil() + n);
  }
  constexpr civil_second operator-(int64_t n) const { return *this + (-n); }
  constexpr int64_t operator-(civil_second other) const {
    return unix_seconds_as_civil() - other.unix_seconds_as_civil();
  }

  static constexpr civil_second from_unix_seconds_as_civil(int64_t s) {
    int64_t days = s / 86400;
    int64_t sod = s % 86400;
    if (sod < 0) {
      sod += 86400;
      --days;
    }
    return from_days_and_second(days, sod);
  }

  civil_day day_part() const { return civil_day::from_days(days_); }

  friend constexpr bool operator==(civil_second a, civil_second b) {
    return a.days_ == b.days_ && a.sod_ == b.sod_;
  }
  friend constexpr bool operator!=(civil_second a, civil_second b) { return !(a == b); }
  friend constexpr bool operator<(civil_second a, civil_second b) {
    return a.days_ != b.days_ ? a.days_ < b.days_ : a.sod_ < b.sod_;
  }

 private:
  int64_t days_ = 0;
  int64_t sod_ = 0;
};

// 暦の「分」。秒を切り捨てた物。
class civil_minute {
 public:
  civil_minute() = default;
  civil_minute(int64_t y, int mon, int d, int h, int mi) : inner_(y, mon, d, h, mi, 0) {}

  // 日の・月の・年の単位から、その日の 0 時 0 分として作る。
  // Abseil の CivilMinute と同じ暗黙の変換（rewriter/date_rewriter.cc が使う）。
  civil_minute(civil_day d)  // NOLINT: 意図した暗黙変換
      : inner_(d.year(), d.month(), d.day(), 0, 0, 0) {}
  civil_minute(civil_month m)  // NOLINT
      : inner_(m.year(), m.month(), 1, 0, 0, 0) {}
  civil_minute(civil_year y)  // NOLINT
      : inner_(y.year(), 1, 1, 0, 0, 0) {}
  explicit civil_minute(civil_second s)
      : inner_(s.year(), s.month(), s.day(), s.hour(), s.minute(), 0) {}

  constexpr int64_t year() const { return inner_.year(); }
  constexpr int month() const { return inner_.month(); }
  constexpr int day() const { return inner_.day(); }
  constexpr int hour() const { return inner_.hour(); }
  constexpr int minute() const { return inner_.minute(); }

  constexpr civil_minute operator+(int64_t n) const {
    return civil_minute(civil_second::from_days_and_second(
                            inner_.days_since_epoch(), inner_.second_of_day()) +
                        n * 60);
  }

  friend constexpr bool operator==(civil_minute a, civil_minute b) {
    return a.inner_ == b.inner_;
  }
  friend constexpr bool operator!=(civil_minute a, civil_minute b) { return !(a == b); }
  friend constexpr bool operator<(civil_minute a, civil_minute b) {
    return a.inner_ < b.inner_;
  }

 private:
  civil_second inner_;
};

// 暦の「時」。
class civil_hour {
 public:
  civil_hour() = default;
  civil_hour(int64_t y, int mon, int d, int h) : inner_(y, mon, d, h, 0, 0) {}

  constexpr int64_t year() const { return inner_.year(); }
  constexpr int month() const { return inner_.month(); }
  constexpr int day() const { return inner_.day(); }
  constexpr int hour() const { return inner_.hour(); }

  friend constexpr bool operator==(civil_hour a, civil_hour b) {
    return a.inner_ == b.inner_;
  }
  friend constexpr bool operator!=(civil_hour a, civil_hour b) { return !(a == b); }

 private:
  civil_second inner_;
};

// ---------------------------------------------------------------------------
// time_zone
// ---------------------------------------------------------------------------
// 時間帯。瞬間と暦の間の変換を引き受ける。
//
// 三つある：
//  - utc_time_zone()        … UTC
//  - fixed_time_zone(秒)    … UTC からの固定の差
//  - local_time_zone()      … 利用者の時間帯
//
// local_time_zone() は**利用者の時間帯**を返す：libc の n_time_zone_user()（設定 N_TIME_ZONE の
// tz の名か、空なら機械の地方時）。時間帯の表は libc が持つので、ここは「その瞬間の差」を
// n_time_zone_offset() に聞くだけである。夏時間も略称も libc が言う。
// ホストで組む時（辞書と表を作る道具）は、Nocturne の設定も時計も無いので UTC を返す。
class time_zone {
 public:
  // この瞬間の、UTC からの差（秒）と夏時間かどうか。
  struct offset_info {
    int seconds = 0;
    bool is_dst = false;
    std::string abbreviation = "UTC";
  };

  // UTC。
  static time_zone utc() { return time_zone(0, true); }

  // 固定の差。5 時間 30 分なら 19800。
  static time_zone fixed(int offset_seconds) { return time_zone(offset_seconds, true); }

  // 利用者の時間帯。差も夏時間も略称も、瞬間ごとに libc（n_time_zone_user）が決める。
  static time_zone local() { return time_zone(0, false); }

  bool is_utc() const { return fixed_ && offset_ == 0; }
  bool is_fixed() const { return fixed_; }

  // この瞬間の差を返す。
  offset_info offset_of(time t) const {
    offset_info info;
    if (!fixed_) return user_offset(t);
    info.seconds = offset_;
    info.is_dst = false;
    if (offset_ == 0) {
      info.abbreviation = "UTC";
    } else if (offset_ == 9 * 3600) {
      info.abbreviation = "+09";  // 日本。Nocturne の tz の略称と同じ形
    } else {
      // その他の固定の差は、ECMA-402 の形で書く。Abseil の FixedTimeZone と同じ。
      info.abbreviation = abbreviation_;
    }
    (void)t;
    return info;
  }

  // 内部用。固定の差の略称を覚えておく（" +09:00" の形）。
  void set_abbreviation(std::string_view a) { abbreviation_storage_ = a; }

 private:
  time_zone(int offset_seconds, bool fixed)
      : offset_(offset_seconds), fixed_(fixed) {}

  // 利用者の時間帯の、この瞬間の差。ホスト（辞書と表を作る道具）には Nocturne の時間帯が無いので UTC。
  static offset_info user_offset(time t) {
    offset_info info;
    info.seconds = 0;
    info.is_dst = false;
    info.abbreviation = "UTC";
#if defined(__nocturne__)
    const struct n_time_zone* zone = n_time_zone_user();
    if (zone == nullptr) return info;
    struct n_time_zone_offset off {};
    off.bytes = sizeof off;
    n_time_zone_offset(zone, to_unix_seconds(t), &off);
    info.seconds = static_cast<int>(off.seconds);
    info.is_dst = off.daylight != 0;
    if (off.abbreviation.utf8_ptr != nullptr && off.abbreviation.byte_len > 0) {
      info.abbreviation.assign(reinterpret_cast<const char*>(off.abbreviation.utf8_ptr),
                               static_cast<size_t>(off.abbreviation.byte_len));
    }
#else
    (void)t;
#endif
    return info;
  }

  int offset_ = 0;
  bool fixed_ = false;
  std::string abbreviation_storage_;
  std::string_view abbreviation_ = "UTC";
};

inline time_zone utc_time_zone() { return time_zone::utc(); }
inline time_zone fixed_time_zone(int offset_seconds) { return time_zone::fixed(offset_seconds); }
inline time_zone local_time_zone() { return time_zone::local(); }

// 暦から瞬間へ。日付と時刻を、その時間帯の地方時として読む。
//
// 夏時間の隙間（その時刻が存在しない）に当たった時は、Abseil と同じく
// 「その前の差」で読む。重なり（二度ある）に当たった時は、早い方を選ぶ。
inline time from_civil(civil_second c, time_zone tz) {
  const int64_t local_as_utc = c.unix_seconds_as_civil();
  const int offset = tz.offset_of(time::from_unix_seconds(local_as_utc)).seconds;
  return time::from_unix_seconds(local_as_utc - offset);
}
inline time from_civil(civil_day d, time_zone tz) {
  return from_civil(civil_second(d.year(), d.month(), d.day()), tz);
}
inline time from_civil(civil_minute m, time_zone tz) {
  return from_civil(civil_second(m.year(), m.month(), m.day(), m.hour(), m.minute(), 0),
                    tz);
}

// 瞬間から暦へ。
inline civil_second to_civil_second(time t, time_zone tz) {
  const int offset = tz.offset_of(t).seconds;
  return civil_second::from_unix_seconds_as_civil(t.to_unix_seconds() + offset);
}
inline civil_minute to_civil_minute(time t, time_zone tz) {
  return civil_minute(to_civil_second(t, tz));
}
inline civil_hour to_civil_hour(time t, time_zone tz) {
  const civil_second c = to_civil_second(t, tz);
  return civil_hour(c.year(), c.month(), c.day(), c.hour());
}
inline civil_day to_civil_day(time t, time_zone tz) {
  const civil_second c = to_civil_second(t, tz);
  return civil_day::from_days(c.days_since_epoch());
}
inline civil_month to_civil_month(time t, time_zone tz) {
  const civil_second c = to_civil_second(t, tz);
  return civil_month(c.year(), c.month());
}
inline civil_year to_civil_year(time t, time_zone tz) {
  return civil_year(to_civil_second(t, tz).year());
}

// ---------------------------------------------------------------------------
// 今と待つ
// ---------------------------------------------------------------------------
// OS の時計から今を読む。Nocturne では n_clock_wall()、ホストでは C の時計。
inline time now() {
#if defined(__nocturne__)
  return time::from_nanoseconds(n_clock_wall());
#else
  // ホストで組む時。移植の途中の試験の為だけにある。
  struct timespec ts {};
  clock_gettime(CLOCK_REALTIME, &ts);
  return time::from_nanoseconds(static_cast<int64_t>(ts.tv_sec) * 1000000000LL +
                                static_cast<int64_t>(ts.tv_nsec));
#endif
}

// 単調な時計（機械が眠っても進む。期限はこれで測る）。
inline int64_t monotonic_nanoseconds() {
#if defined(__nocturne__)
  return static_cast<int64_t>(n_clock_monotonic());
#else
  struct timespec ts {};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return static_cast<int64_t>(ts.tv_sec) * 1000000000LL +
         static_cast<int64_t>(ts.tv_nsec);
#endif
}

// 眠る。Abseil の absl::SleepFor に当たる。
inline void sleep_for(duration d) {
  if (d <= zero_duration()) return;
#if defined(__nocturne__)
  // n_sleep_until は単調な時計の期限を受ける。
  const uint64_t deadline = n_clock_after(static_cast<uint64_t>(d.to_int64_nanoseconds()));
  n_sleep_until(deadline);
#else
  struct timespec ts {};
  int64_t ns = d.to_int64_nanoseconds();
  ts.tv_sec = static_cast<time_t>(ns / 1000000000LL);
  ts.tv_nsec = static_cast<long>(ns % 1000000000LL);
  nanosleep(&ts, nullptr);
#endif
}

// 月の名前。format_time の %B と %b が使う。
inline std::string_view month_name(int m) {
  constexpr std::string_view k_names[] = {"",       "January", "February", "March",
                                          "April",  "May",     "June",     "July",
                                          "August", "September", "October", "November",
                                          "December"};
  if (m < 1 || m > 12) return "";
  return k_names[m];
}

inline std::string_view month_abbreviation(int m) {
  constexpr std::string_view k_names[] = {"",    "Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                          "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  if (m < 1 || m > 12) return "";
  return k_names[m];
}

// ---------------------------------------------------------------------------
// format_time / parse_time
// ---------------------------------------------------------------------------
// strftime の形で書く。扱う物は mozc が使う物だけ：
//   %Y 年（4 桁）      %m 月（2 桁）      %d 日（2 桁）      %e 日（空白詰め）
//   %H 時（2 桁）      %M 分（2 桁）      %S 秒（2 桁）
//   %A 曜日（英語）    %a 曜日（短縮）    %B 月の名（英語）  %b 月の名（短縮）
//   %j 年初からの日（3 桁）                %p AM/PM
//   %-m %-d %-H %-M %-S  … 0 詰めしない
//   %% は %
// 扱わない物（Abseil は扱う）：%z %Z %c %x %X %U %W %w %y %C %D %F %G %g %h %k %l %n %r
// %R %s %t %u %V。これらが来たら、そのまま（% と文字を）書く。Abseil は空にする。
// この違いは README に書いた。
//
// 無限大の time は "infinite-future" / "infinite-past" になる（Abseil と同じ）。
inline std::string format_time(string_view format, time t, time_zone tz) {
  if (t.is_infinite_future()) return "infinite-future";
  if (t.is_infinite_past()) return "infinite-past";

  const civil_second c = to_civil_second(t, tz);
  const weekday wd = get_weekday(civil_day::from_days(c.days_since_epoch()));
  // 年初からの日（1 始まり）。
  const int64_t day_of_year =
      c.days_since_epoch() - internal::days_from_civil(c.year(), 1, 1) + 1;

  std::string out;
  out.reserve(format.size() + 16);
  for (size_t i = 0; i < format.size(); ++i) {
    if (format[i] != '%') {
      out.push_back(format[i]);
      continue;
    }
    ++i;
    if (i >= format.size()) {
      out.push_back('%');
      break;
    }
    // '-' の修飾（0 詰めしない）。
    bool no_pad = false;
    if (format[i] == '-') {
      no_pad = true;
      ++i;
      if (i >= format.size()) {
        out.append("%-");
        break;
      }
    }
    // 0 詰め。幅より桁が多ければそのまま（strftime と同じ）。
    auto append_padded = [&](int64_t value, int width) {
      if (no_pad) {
        out.append(str_cat(value));
        return;
      }
      std::string digits = str_cat(value);
      const bool negative = !digits.empty() && digits[0] == '-';
      const size_t body = digits.size() - (negative ? 1 : 0);
      if (body < static_cast<size_t>(width)) {
        std::string padded;
        if (negative) padded.push_back('-');
        padded.append(static_cast<size_t>(width) - body, '0');
        padded.append(digits, negative ? 1 : 0, std::string::npos);
        digits = std::move(padded);
      }
      out.append(digits);
    };
    switch (format[i]) {
      case 'Y': append_padded(c.year(), 4); break;
      case 'm': append_padded(c.month(), 2); break;
      case 'd': append_padded(c.day(), 2); break;
      case 'e':
        if (no_pad) {
          out.append(str_cat(c.day()));
        } else {
          out.append(str_format("%2d", c.day()));
        }
        break;
      case 'H': append_padded(c.hour(), 2); break;
      case 'M': append_padded(c.minute(), 2); break;
      case 'S': append_padded(c.second(), 2); break;
      case 'A': out.append(weekday_name(wd)); break;
      case 'a': out.append(weekday_abbreviation(wd)); break;
      case 'B': out.append(month_name(c.month())); break;
      case 'b': out.append(month_abbreviation(c.month())); break;
      case 'j': append_padded(day_of_year, 3); break;
      case 'p': out.append(c.hour() < 12 ? "AM" : "PM"); break;
      case 'E': {
        // RFC3339 の拡張。%Ez は UTC からの差（+09:00）、%E*S は秒と小数部。
        // mozc は RFC3339 を ParseTime でしか使わないが、書けると往復を確かめられる。
        if (i + 1 >= format.size()) break;
        const char next = format[++i];
        if (next == 'z') {
          const int offset = tz.offset_of(t).seconds;
          const char sign = offset < 0 ? '-' : '+';
          const int absolute = offset < 0 ? -offset : offset;
          out.push_back(sign);
          append_padded(absolute / 3600, 2);
          out.push_back(':');
          append_padded((absolute % 3600) / 60, 2);
        } else if (next == '*' || next == '#') {
          // 秒と、小数点以下の桁。'*' は 0 を落とし、'#' は固定の桁数。
          if (i + 1 < format.size() && format[i + 1] == 'S') ++i;
          append_padded(c.second(), 2);
          // 小数部は time の剰余から取る（civil_second は秒までしか持たない）。
          int64_t nanos = t.to_unix_nanoseconds() % 1000000000LL;
          if (nanos < 0) nanos += 1000000000LL;
          if (nanos != 0) {
            std::string fraction = str_cat(nanos);
            // 9 桁に合わせる（str_cat は 0 詰めしないので、自分で詰める）。
            fraction.insert(0, 9 - fraction.size(), '0');
            if (next == '*') {
              // 後ろの 0 を落とす。
              while (!fraction.empty() && fraction.back() == '0') fraction.pop_back();
            }
            if (!fraction.empty()) {
              out.push_back('.');
              out.append(fraction);
            }
          }
        } else {
          out.append("%E");
          out.push_back(next);
        }
        break;
      }
      case '%': out.push_back('%'); break;
      default:
        // 扱わない物は、そのまま書く（Abseil は空にする）。
        out.push_back('%');
        if (no_pad) out.push_back('-');
        out.push_back(format[i]);
        break;
    }
  }
  return out;
}

// RFC3339 の形。Abseil の RFC3339_full と RFC3339_sec に当たる。
inline constexpr string_view rfc3339_full = "%Y-%m-%dT%H:%M:%E*S%Ez";
inline constexpr string_view rfc3339_sec = "%Y-%m-%dT%H:%M:%S%Ez";

// RFC3339 を読む。Abseil の ParseTime の内、RFC3339 だけを扱う（mozc が使うのはこれだけ）。
//
// 受ける形："2023-11-14T22:13:20Z"、"2023-11-14T22:13:20+09:00"、
//           "2023-11-14T22:13:20.123456789Z"、"2023-11-14T22:13:20.5-05:00"
// 失敗したら false を返し、error に理由を書く（Abseil と同じ）。
inline bool parse_time(string_view format, string_view input, time* out,
                       std::string* error) {
  (void)format;  // RFC3339 だけを扱うので、書式は使わない
  if (error != nullptr) error->clear();
  // 年-月-日
  if (input.size() < 20) {
    if (error != nullptr) *error = "Failed to parse input";
    return false;
  }
  auto read_digits = [&](size_t pos, size_t count, int64_t* value) {
    if (pos + count > input.size()) return false;
    int64_t v = 0;
    for (size_t i = 0; i < count; ++i) {
      if (!ascii_isdigit(static_cast<unsigned char>(input[pos + i]))) return false;
      v = v * 10 + (input[pos + i] - '0');
    }
    *value = v;
    return true;
  };
  int64_t year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
  if (!read_digits(0, 4, &year) || input[4] != '-' || !read_digits(5, 2, &month) ||
      input[7] != '-' || !read_digits(8, 2, &day)) {
    if (error != nullptr) *error = "Failed to parse input";
    return false;
  }
  if (input[10] != 'T' && input[10] != ' ') {
    if (error != nullptr) *error = "Failed to parse input";
    return false;
  }
  if (!read_digits(11, 2, &hour) || input[13] != ':' || !read_digits(14, 2, &minute)) {
    if (error != nullptr) *error = "Failed to parse input";
    return false;
  }
  size_t pos = 16;
  if (input[13] != ':') {
    if (error != nullptr) *error = "Failed to parse input";
    return false;
  }
  // 秒。"20" の形か、"20.123" の形。
  if (pos + 2 <= input.size()) {
    if (!read_digits(pos + 1, 2, &second) || input[pos] != ':') {
      if (error != nullptr) *error = "Failed to parse input";
      return false;
    }
    pos += 3;
  } else {
    if (error != nullptr) *error = "Failed to parse input";
    return false;
  }
  // 小数部。
  int64_t nanoseconds = 0;
  if (pos < input.size() && input[pos] == '.') {
    ++pos;
    int digits = 0;
    while (pos < input.size() && ascii_isdigit(static_cast<unsigned char>(input[pos])) &&
           digits < 9) {
      nanoseconds = nanoseconds * 10 + (input[pos] - '0');
      ++pos;
      ++digits;
    }
    while (digits < 9) {
      nanoseconds *= 10;
      ++digits;
    }
  }
  // 時間帯。"Z" か "+hh:mm" か "-hh:mm"。
  if (pos >= input.size()) {
    if (error != nullptr) *error = "Failed to parse input";
    return false;
  }
  int offset_seconds = 0;
  if (input[pos] == 'Z' || input[pos] == 'z') {
    ++pos;
  } else if (input[pos] == '+' || input[pos] == '-') {
    const bool negative = (input[pos] == '-');
    ++pos;
    int64_t oh = 0, om = 0;
    if (!read_digits(pos, 2, &oh) || pos + 2 >= input.size() ||
        input[pos + 2] != ':' || !read_digits(pos + 3, 2, &om)) {
      if (error != nullptr) *error = "Failed to parse input";
      return false;
    }
    pos += 5;
    offset_seconds = static_cast<int>(oh * 3600 + om * 60);
    if (negative) offset_seconds = -offset_seconds;
  } else {
    if (error != nullptr) *error = "Failed to parse input";
    return false;
  }
  if (pos != input.size()) {
    if (error != nullptr) *error = "Failed to parse input";
    return false;
  }
  // 暦を組み立てて、時間帯の差を引く。
  const civil_second c(year, static_cast<int>(month), static_cast<int>(day),
                       static_cast<int>(hour), static_cast<int>(minute),
                       static_cast<int>(second));
  time result =
      time::from_unix_seconds(c.unix_seconds_as_civil() - offset_seconds);
  if (nanoseconds != 0) result = result + duration::nanoseconds(nanoseconds);
  *out = result;
  return true;
}


// 曜日の、上の単位からの呼び方。Abseil の GetWeekday(CivilMinute) などに当たる。
// rewriter/date_rewriter.cc が civil_minute から直接引く。
inline constexpr weekday get_weekday(civil_minute m) {
  return get_weekday(civil_day(m.year(), m.month(), m.day()));
}
inline constexpr weekday get_weekday(civil_month mo) {
  return get_weekday(civil_day(mo.year(), mo.month(), 1));
}
inline constexpr weekday get_weekday(civil_year y) {
  return get_weekday(civil_day(y.year(), 1, 1));
}
}  // namespace nbase