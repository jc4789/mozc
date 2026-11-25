// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// 記録（ログ）と、前提をその場で確かめる仕組み。
// Abseil の absl/log/log.h・check.h・vlog_is_on.h に当たる。
//
// この見出しが引き受けるのは、CHECK 系（前提が崩れたら止める）と、
// LOG(INFO|WARNING|ERROR|FATAL) と VLOG（開発中の詳細）。
//
// 決めた事：
//  - 失敗は stderr に書いてから abort する。例外を投げない（-fno-exceptions）。
//  - DCHECK 系は NDEBUG の時に丸ごと消える（引数も評価しない）。Abseil と同じ。
//    但し「消える」とは「その式を書かない」と言う事なので、副作用のある式を入れてはいけない。
//  - 書式は nbase の str_cat と同じ規則（数も string_view も hook も受ける）。
//    つまり LOG(INFO) << "x=" << x の形は使えない。nbase の記録は
//    LOG(INFO, "x=%d", x) の形にする。理由：<< の連鎖を支えるには一時オブジェクトの
//    寿命を操る仕掛けが要り、-fno-exceptions と相性の悪い所がある。
//    mozc の移植では LOG(INFO) << a << b を LOG(INFO, "%s%s", a, b) へ直す。
//    README に書いた（これが一番大きな書き換え）。
//  - sink を登録できる。base/log_file.cc が「stderr に加えてファイルにも書く」為に使う。
//    Abseil の absl::LogSink に当たる物は log_sink で、Send(const log_entry&) を実装する。
//  - VLOG(n) は n が大きい程詳しい。既定の詳しさは 0（VLOG(0) は常に出る）。
//    Abseil の FLAGS_v に当たる物は nbase::vlog_level() / set_vlog_level(int)。
#pragma once

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "nbase/status.h"
#include "nbase/string.h"

namespace nbase {

// 記録の重さ。Abseil と同じ並び。
enum class log_severity : int {
  k_info = 0,
  k_warning = 1,
  k_error = 2,
  k_fatal = 3,
};

inline std::string_view log_severity_name(log_severity severity) {
  switch (severity) {
    case log_severity::k_info: return "INFO";
    case log_severity::k_warning: return "WARNING";
    case log_severity::k_error: return "ERROR";
    case log_severity::k_fatal: return "FATAL";
  }
  return "UNKNOWN";
}

// 一行分の記録。sink がこれを受ける。
//
// message は「接頭辞を付けない本文」。text_message_with_prefix_and_newline() は
// "I2026 01 01 00:00:00 file.cc:12] 本文\n" の形（Abseil の LogEntry と同じ形）を返す。
// mozc の base/log_file.cc はこの関数を使っているので、名前を合わせてある。
class log_entry {
 public:
  log_entry(log_severity severity, const char* file, int line, std::string message)
      : severity_(severity), file_(file == nullptr ? "" : file), line_(line),
        message_(std::move(message)) {}

  log_severity severity() const { return severity_; }
  const std::string& message() const { return message_; }

  // 接頭辞（重大度の頭文字・日時・file:line）と改行を付けた物。
  // 日時は Nocturne の時計を使う。ここでは C の localtime を使わない（TZ を持たないので）。
  // なので接頭辞の日時は UTC。Abseil は地域の時刻で書くので、そこだけ違う。
  std::string text_message_with_prefix_and_newline() const {
    std::string out;
    out.reserve(message_.size() + 48);
    out.push_back(static_cast<char>(log_severity_name(severity_)[0]));
    out.append(" ");
    out.append(file_);
    out.push_back(':');
    out.append(str_cat(line_));
    out.append("] ");
    out.append(message_);
    out.push_back('\n');
    return out;
  }

  // 接頭辞の無い本文（改行付き）。
  std::string text_message_with_newline() const {
    std::string out(message_);
    out.push_back('\n');
    return out;
  }

 private:
  log_severity severity_;
  std::string file_;
  int line_;
  std::string message_;
};

// sink の口。mozc の base/log_file.cc がこれを継承する。
// Abseil の absl::LogSink に当たる。
class log_sink {
 public:
  virtual ~log_sink() = default;
  virtual void Send(const log_entry& entry) = 0;
  virtual void Flush() {}
};

namespace internal {

// sink の登録。登録した sink は落とさない（プロセスの寿命と同じ）。
// 番号で覚えておき、外す時はその番号を使う。
inline std::vector<log_sink*>& log_sinks() {
  static std::vector<log_sink*> sinks;
  return sinks;
}

inline std::atomic<int>& vlog_level_storage() {
  static std::atomic<int> level{0};
  return level;
}

// ログの出力。stderr と、登録された sink の全部へ書く。
inline void emit_log(log_severity severity, const char* file, int line,
                     const std::string& message) {
  const log_entry entry(severity, file, line, message);
  // stderr へ。Abseil と同じく、止まる物（FATAL）は必ず書く。
  const std::string text = entry.text_message_with_prefix_and_newline();
  std::fwrite(text.data(), 1, text.size(), stderr);
  std::fflush(stderr);
  for (log_sink* sink : log_sinks()) {
    if (sink != nullptr) sink->Send(entry);
  }
}

// CHECK の失敗。書いてから止める。
[[noreturn]] inline void fail_check(const char* file, int line, const char* expression,
                                    const std::string& message) {
  std::string text = "CHECK failed: ";
  text.append(expression);
  text.append(" ");
  text.append(message);
  emit_log(log_severity::k_fatal, file, line, text);
  std::abort();
}

}  // namespace internal

// sink を足す。Abseil の AddLogSink に当たる。
inline void add_log_sink(log_sink* sink) {
  if (sink != nullptr) internal::log_sinks().push_back(sink);
}

// sink を外す。Abseil の RemoveLogSink に当たる。
inline void remove_log_sink(log_sink* sink) {
  auto& sinks = internal::log_sinks();
  for (size_t i = 0; i < sinks.size(); ++i) {
    if (sinks[i] == sink) {
      sinks.erase(sinks.begin() + static_cast<std::ptrdiff_t>(i));
      return;
    }
  }
}

// 登録した sink を全部 flush する。Abseil の FlushLogSinks に当たる。
inline void flush_log_sinks() {
  for (log_sink* sink : internal::log_sinks()) {
    if (sink != nullptr) sink->Flush();
  }
}

// VLOG の詳しさ。Abseil の FLAGS_v に当たる。
inline int vlog_level() { return internal::vlog_level_storage().load(); }
inline void set_vlog_level(int level) { internal::vlog_level_storage().store(level); }

// 記録を書く。LOG(INFO, "x=%d", x) の形で使う。
template <typename... Args>
inline void log_message(log_severity severity, const char* file, int line,
                        string_view format, const Args&... args) {
  internal::emit_log(severity, file, line, str_format(format, args...));
}

// 条件付きで書く。LOG_IF(INFO, cond, "x=%d", x)。
template <typename... Args>
inline void log_if(bool condition, log_severity severity, const char* file, int line,
                   string_view format, const Args&... args) {
  if (!condition) return;
  internal::emit_log(severity, file, line, str_format(format, args...));
}

// VLOG。level が詳しさ以下なら書く。
template <typename... Args>
inline void log_v(int level, const char* file, int line, string_view format,
                  const Args&... args) {
  if (level > vlog_level()) return;
  internal::emit_log(log_severity::k_info, file, line, str_format(format, args...));
}

// CHECK の本体（説明なし）。CHECK(cond) の形。
inline void check_impl(bool condition, const char* expression, const char* file,
                       int line) {
  if (condition) return;
  internal::fail_check(file, line, expression, std::string());
}

// CHECK の本体（説明つき）。CHECK(cond, "why %d", n) の形。
template <typename... Args>
inline void check_impl(bool condition, const char* expression, const char* file, int line,
                       string_view format, const Args&... args) {
  if (condition) return;
  std::string detail;
  if constexpr (sizeof...(Args) == 0) {
    detail = std::string(format);
  } else {
    detail = str_format(format, args...);
  }
  internal::fail_check(file, line, expression, detail);
}

// 値を伴う CHECK（CHECK_EQ など）の本体。
template <typename A, typename B>
inline void check_op_impl(bool condition, const char* expression, const char* file,
                          int line, const A& a, const B& b) {
  if (condition) return;
  std::string detail = str_cat("(", a, ") vs (", b, ")");
  internal::fail_check(file, line, expression, detail);
}

// CHECK_NOTNULL の本体。nullptr なら止まり、そうでなければ同じポインタを返す。
template <typename T>
inline T* check_not_null_impl(T* value, const char* expression, const char* file,
                              int line) {
  if (value == nullptr) internal::fail_check(file, line, expression, "is null");
  return value;
}

// CHECK_OK の本体。status が失敗なら止まる。
// status と status_or の両方を受ける（status_or は status() を持つ）。
inline void check_ok_impl(const status& s, const char* expression, const char* file,
                          int line) {
  if (s.ok()) return;
  internal::fail_check(file, line, expression, s.to_string());
}

template <typename T>
inline void check_ok_impl(const status_or<T>& value, const char* expression,
                          const char* file, int line) {
  check_ok_impl(value.status(), expression, file, line);
}

}  // namespace nbase

// ---------------------------------------------------------------------------
// マクロ
// ---------------------------------------------------------------------------
// マクロにするのは、失敗した時に「その式」と「その場所」を出す為。
// 式を文字列にするには # が要るので、関数では代われない。

// LOG(INFO, "x=%d", x) の形。重大度は INFO / WARNING / ERROR / FATAL の四つ。
// NBASE_LOG_SEVERITY_* を経由するのは、k_##severity と書くと小文字の k_info では
// k_k_info になってしまう為（呼ぶ側の綴りを大文字に固定する）。
#define NBASE_LOG_SEVERITY_INFO ::nbase::log_severity::k_info
#define NBASE_LOG_SEVERITY_WARNING ::nbase::log_severity::k_warning
#define NBASE_LOG_SEVERITY_ERROR ::nbase::log_severity::k_error
#define NBASE_LOG_SEVERITY_FATAL ::nbase::log_severity::k_fatal

#define LOG(severity, ...)                                                   \
  ::nbase::log_message(NBASE_LOG_SEVERITY_##severity, __FILE__, __LINE__,    \
                       __VA_ARGS__)

// LOG_IF(INFO, cond, "x=%d", x)。
#define LOG_IF(severity, condition, ...)                                     \
  ::nbase::log_if((condition), NBASE_LOG_SEVERITY_##severity, __FILE__,      \
                  __LINE__, __VA_ARGS__)

// VLOG(n)。n は数でなければならない（式でもよい）。
#define VLOG(level, ...)                                                        \
  ::nbase::log_v((level), __FILE__, __LINE__, __VA_ARGS__)

// mozc の MOZC_VLOG(n) と同じ物。mozc はこれで「詳しさ n 以上なら書く」を表す。
// VLOG と同じ意味だが、mozc の書き方をそのまま受ける為に別名を置く。
#define MOZC_VLOG(level, ...) VLOG(level, __VA_ARGS__)

// CHECK。条件が成り立たなければ止まる。説明を付けられる。
#define CHECK(condition, ...)                                              \
  ::nbase::check_impl(static_cast<bool>(condition), #condition, __FILE__,   \
                      __LINE__ __VA_OPT__(, ) __VA_ARGS__)

// CHECK の比較版。失敗した時に両方の値を出す。
#define NBASE_CHECK_OP(op, a, b)                                              \
  do {                                                                        \
    const auto& nbase_check_a = (a);                                          \
    const auto& nbase_check_b = (b);                                          \
    ::nbase::check_op_impl(static_cast<bool>(nbase_check_a op nbase_check_b), \
                           #a " " #op " " #b, __FILE__, __LINE__,             \
                           nbase_check_a, nbase_check_b);                     \
  } while (false)

#define CHECK_EQ(a, b) NBASE_CHECK_OP(==, a, b)
#define CHECK_NE(a, b) NBASE_CHECK_OP(!=, a, b)
#define CHECK_LT(a, b) NBASE_CHECK_OP(<, a, b)
#define CHECK_LE(a, b) NBASE_CHECK_OP(<=, a, b)
#define CHECK_GT(a, b) NBASE_CHECK_OP(>, a, b)
#define CHECK_GE(a, b) NBASE_CHECK_OP(>=, a, b)

// CHECK_NOTNULL。nullptr なら止まり、そうでなければそのポインタを返す。
// CHECK_NOTNULL(p)->field のように書ける。
#define CHECK_NOTNULL(value) \
  ::nbase::check_not_null_impl((value), #value, __FILE__, __LINE__)

// CHECK_OK。status か status_or が失敗なら止まる。式の値は捨てる。
#define CHECK_OK(value)                                                    \
  ::nbase::check_ok_impl((value), #value, __FILE__, __LINE__)

// DCHECK 系。NDEBUG の時に丸ごと消える。
// 引数を評価しないので、副作用のある式を入れてはいけない（Abseil と同じ約束）。
#ifdef NDEBUG
#define DCHECK(condition, ...) ((void)0)
#define DCHECK_EQ(a, b) ((void)0)
#define DCHECK_NE(a, b) ((void)0)
#define DCHECK_LT(a, b) ((void)0)
#define DCHECK_LE(a, b) ((void)0)
#define DCHECK_GT(a, b) ((void)0)
#define DCHECK_GE(a, b) ((void)0)
#define DCHECK_NOTNULL(value) (value)
#define DCHECK_OK(value) ((void)0)
#else
#define DCHECK(condition, ...) CHECK(condition __VA_OPT__(, ) __VA_ARGS__)
#define DCHECK_EQ(a, b) CHECK_EQ(a, b)
#define DCHECK_NE(a, b) CHECK_NE(a, b)
#define DCHECK_LT(a, b) CHECK_LT(a, b)
#define DCHECK_LE(a, b) CHECK_LE(a, b)
#define DCHECK_GT(a, b) CHECK_GT(a, b)
#define DCHECK_GE(a, b) CHECK_GE(a, b)
#define DCHECK_NOTNULL(value) CHECK_NOTNULL(value)
#define DCHECK_OK(value) CHECK_OK(value)
#endif