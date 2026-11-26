// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// 記録（ログ）と、前提をその場で確かめる仕組み。
// Abseil の absl/log/log.h・check.h・vlog_is_on.h に当たる。
//
// この見出しが引き受けるのは、CHECK 系（前提が崩れたら止める）と、
// LOG(INFO|WARNING|ERROR|FATAL) と VLOG（開発中の詳細）。
//
// 書き方は二つとも受ける。mozc は両方を使っている。
//   LOG(INFO) << "x=" << x;              ← 742 箇所。こちらが主。
//   LOG(INFO, "x=%d", x);                ← 書式で書く形。
// CHECK も同じで、CHECK(cond) << "why " << v; と CHECK(cond, "why %d", v) の両方。
//
// 決めた事：
//  - 失敗は stderr に書いてから abort する。例外を投げない（-fno-exceptions）。
//  - << の受け手は自前の小さな追記型（nbase::internal::log_builder）で、std::ostream ではない。
//    数の書式は Abseil の LOG と同じ（整数は十進、bool は 1/0、float は 6 桁有効数字）。
//    std::ostream を挟まないので、ロケールも仮想関数も要らず、速い。
//  - 但し、std::ostream の operator<< しか持たない型（protobuf の message など）は
//    そのまま渡せる。その時だけ、追記型の上に載せた薄い ostream を経由する。
//    <iostream> と <sstream> は使わない（<ostream> と <streambuf> だけ）。
//  - 出力は「その文が終わった時」に一度だけ。builder はコピーできず、move すると
//    元は出力しなくなる。だから LOG(INFO) << a << b; で二重に出る事はない。
//  - LOG_IF の条件が偽なら、何も書かない（<< の引数は評価される。Abseil と同じ）。
//  - sink を登録できる。base/log_file.cc が「stderr に加えてファイルにも書く」為に使う。
//  - VLOG(n) は n <= nbase::vlog_level() の時に書く。vlog_level は set_vlog_level() で
//    変える。mozc の base/vlog.cc は --v と設定の verbose_level の大きい方を
//    ここへ入れる（README に書いた）。
#pragma once

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ostream>
#include <streambuf>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "nbase/status.h"
#include "nbase/string.h"

// 印（nb_nonnull など）を使う source が、log.h だけを読んで済むようにする。
#include "nbase/attributes.h"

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
// "I file.cc:12] 本文\n" の形を返す。mozc の base/log_file.cc がこの名前を使うので、
// 名前を合わせてある。
//
// Abseil との違い：Abseil の接頭辞は "I20260101 00:00:00.000000 12345 file.cc:12] " の形で、
// 日時と thread id を含む。nbase は日時と thread id を入れない。
// 理由：日時を入れるには時計と地域の時刻が要り、thread id を入れるには thread の口が要る。
// どちらもこの層の持ち物ではない（時計は nbase/time.h、thread は利用側）。
// sink が自分で足せるように、log_entry は重大度と file と line と本文を持つ。
class log_entry {
 public:
  log_entry(log_severity severity, const char* file, int line, std::string message)
      : severity_(severity), file_(file == nullptr ? "" : file), line_(line),
        message_(std::move(message)) {}

  log_severity severity() const { return severity_; }
  const std::string& message() const { return message_; }
  const std::string& source_file() const { return file_; }
  int source_line() const { return line_; }

  // 接頭辞と改行を付けた物。重大度の頭文字・file:line・本文。
  std::string text_message_with_prefix_and_newline() const {
    std::string out;
    out.reserve(message_.size() + file_.size() + 24);
    out.push_back(static_cast<char>(log_severity_name(severity_)[0]));
    out.push_back(' ');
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
class log_sink {
 public:
  virtual ~log_sink() = default;
  virtual void Send(const log_entry& entry) = 0;
  virtual void Flush() {}
};

namespace internal {

// sink の登録。登録した sink は落とさない（プロセスの寿命と同じ）。
inline std::vector<log_sink*>& log_sinks() {
  static std::vector<log_sink*> sinks;
  return sinks;
}

inline std::atomic<int>& vlog_level_storage() {
  static std::atomic<int> level{0};
  return level;
}

// ログの出力。stderr と、登録された sink の全部へ書く。
// FATAL は sink にも渡すが、その後に呼ぶ側が abort する。
inline void emit_log(log_severity severity, const char* file, int line,
                     const std::string& message) {
  const log_entry entry(severity, file, line, message);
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
  if (!message.empty()) {
    text.push_back(' ');
    text.append(message);
  }
  emit_log(log_severity::k_fatal, file, line, text);
  std::abort();
}

// 追記型の上に載せる streambuf。std::ostream の operator<< しか持たない型を
// そのまま受け取る為だけにある。xsputn と overflow の二つで足りる。
class append_streambuf : public std::streambuf {
 public:
  explicit append_streambuf(std::string* out) : out_(out) {}

 protected:
  std::streamsize xsputn(const char* data, std::streamsize size) override {
    out_->append(data, static_cast<size_t>(size));
    return size;
  }
  int overflow(int c) override {
    if (c != EOF) out_->push_back(static_cast<char>(c));
    return c;
  }

 private:
  std::string* out_;
};

}  // namespace internal

namespace internal {

// 値一つを、LOG の規則で文字列へ足す。
//
// 規則（この順で選ぶ。順序に意味がある）：
//  1. bool は "1"/"0"。Abseil の LOG と同じ（str_cat の "1"/"0" と揃えてある）。
//  2. char はその文字。
//  3. stringify_hook を持つ型はその hook（Abseil の AbslStringify を優先するのと同じ）。
//  4. string_view に変換できる型はその中身。
//  5. enum は下の整数。
//  6. 浮動小数は 6 桁有効数字（Abseil の LOG と同じ）。
//  7. 整数は十進。
//  8. ポインタは "0x..."、nullptr は "(nil)"。
//  9. それ以外は std::ostream の operator<< に任せる（protobuf の message など）。
//
// 9 が要るのは、mozc が LOG(INFO) << *output のように、operator<<(std::ostream&) しか
// 持たない型をそのまま流しているから。この道だけ append_streambuf を経由する。
template <typename T>
inline void append_value(std::string* out, const T& value) {
  using U = std::decay_t<T>;
  if constexpr (std::is_same_v<U, bool>) {
    out->append(value ? "1" : "0");
  } else if constexpr (std::is_same_v<U, char>) {
    out->push_back(value);
  } else if constexpr (stringify_hook<U>) {
    stringify_sink<std::string> sink{out};
    // 二つの綴りのどちらでも呼ぶ（nbase/string.h の stringify_hook を見よ）。
    if constexpr (stringify_hook_own<U>) {
      Stringify(sink, value);
    } else {
      AbslStringify(sink, value);
    }
  } else if constexpr (std::is_convertible_v<const U&, string_view>) {
    const string_view s(value);
    out->append(s.data(), s.size());
  } else if constexpr (std::is_enum_v<U>) {
    out->append(str_cat(static_cast<long long>(
        static_cast<std::make_signed_t<std::underlying_type_t<U>>>(value))));
  } else if constexpr (std::is_floating_point_v<U>) {
    out->append(str_cat(static_cast<double>(value)));
  } else if constexpr (std::is_integral_v<U>) {
    out->append(str_cat(value));
  } else if constexpr (std::is_pointer_v<U>) {
    if (value == nullptr) {
      out->append("(nil)");
    } else {
      out->append(str_format("%p", static_cast<const void*>(value)));
    }
  } else {
    append_streambuf buf(out);
    std::ostream os(&buf);
    os << value;
  }
}

}  // namespace internal

// LOG(INFO) << a << b; の受け手。その文が終わった時に一度だけ出力する。
//
// コピーできない。move すると、move 元は出力しなくなる（二重に出さない為）。
class log_builder {
 public:
  // 引数が無い形（LOG(INFO) << a << b）。出力は文の終わり。
  log_builder(log_severity severity, const char* file, int line)
      : severity_(severity), file_(file), line_(line) {}

  // 書式が続く形（LOG(INFO, "x=%d", x)）。この場で書式を組み、出力もこの場で行う。
  // 文の終わりには何もしない（二重に出さない為）。
  template <typename... Args>
  log_builder(log_severity severity, const char* file, int line, string_view format,
              const Args&... args)
      : severity_(severity), file_(file), line_(line),
        text_(str_format(format, args...)), emitted_(true) {
    internal::emit_log(severity_, file_, line_, text_);
  }

  log_builder(const log_builder&) = delete;
  log_builder& operator=(const log_builder&) = delete;
  log_builder(log_builder&& other) noexcept
      : severity_(other.severity_), file_(other.file_), line_(other.line_),
        text_(std::move(other.text_)), emitted_(other.emitted_) {
    other.moved_from_ = true;
  }

  ~log_builder() {
    if (!moved_from_ && !emitted_) {
      internal::emit_log(severity_, file_, line_, text_);
    }
  }

  // 値を一つ繋ぐ。
  template <typename T>
  log_builder& operator<<(const T& value) {
    internal::append_value(&text_, value);
    return *this;
  }

  // std::endl などの操作子。改行だけを扱う（他は何もしない）。
  // mozc が LOG で使う操作子は std::endl だけなので、これで足りる。
  using manipulator = std::ostream& (*)(std::ostream&);
  log_builder& operator<<(manipulator m) {
    if (m == static_cast<manipulator>(std::endl)) text_.push_back('\n');
    return *this;
  }

  // CHECK(cond) << ... の為に、本文を外から読めるようにする。
  const std::string& text() const { return text_; }

 private:
  log_severity severity_;
  const char* file_;
  int line_;
  std::string text_;
  bool emitted_ = false;
  bool moved_from_ = false;
};

// 条件付きの builder。条件が偽なら、何も書かない。
class conditional_log_builder {
 public:
  conditional_log_builder(bool enabled, log_severity severity, const char* file, int line)
      : enabled_(enabled), severity_(severity), file_(file), line_(line) {}

  // 書式が続く形（LOG_IF(INFO, cond, "x=%d", x)、VLOG(1, "x=%d", x)）。
  // 条件が成り立つ時だけ、この場で組み立てて出力する。
  template <typename... Args>
  conditional_log_builder(bool enabled, log_severity severity, const char* file, int line,
                          string_view format, const Args&... args)
      : enabled_(enabled), severity_(severity), file_(file), line_(line),
        emitted_(true) {
    if (enabled_) internal::emit_log(severity_, file_, line_, str_format(format, args...));
  }

  conditional_log_builder(const conditional_log_builder&) = delete;
  conditional_log_builder& operator=(const conditional_log_builder&) = delete;
  conditional_log_builder(conditional_log_builder&& other) noexcept
      : enabled_(other.enabled_), severity_(other.severity_), file_(other.file_),
        line_(other.line_), text_(std::move(other.text_)), emitted_(other.emitted_) {
    other.enabled_ = false;
    other.moved_from_ = true;
  }

  ~conditional_log_builder() {
    if (enabled_ && !moved_from_ && !emitted_) {
      internal::emit_log(severity_, file_, line_, text_);
    }
  }

  template <typename T>
  conditional_log_builder& operator<<(const T& value) {
    // 条件が偽なら組み立てない。真なら log_builder と同じ規則で足す。
    if (enabled_) internal::append_value(&text_, value);
    return *this;
  }

  using manipulator = std::ostream& (*)(std::ostream&);
  conditional_log_builder& operator<<(manipulator m) {
    if (!enabled_) return *this;
    if (m == static_cast<manipulator>(std::endl)) text_.push_back('\n');
    return *this;
  }

 private:
  bool enabled_;
  log_severity severity_;
  const char* file_;
  int line_;
  std::string text_;
  bool emitted_ = false;
  bool moved_from_ = false;
};

// CHECK(cond) << "why " << v; の受け手。
// 条件が成り立てば何もせず、崩れたら本文を添えて止める。
//
// 条件が成り立っている間は本文を組み立てない（無駄な仕事をしない為）。
namespace internal {
// str_cat で文字にできる型かどうか（check_builder の比較の形が使う）。
//
// 「str_cat(a, b) が組めるか」だけを見ると足りない：mozc の反復子
// （Utf8CharIterator）は operator* で char32_t を返すので、文字列としてでは
// なく数として str_cat に成れてしまう。**その型自身が文字として扱えるか**を見る。
template <typename T>
concept str_cat_able = std::is_same_v<std::decay_t<T>, bool> ||
                       std::is_same_v<std::decay_t<T>, char> ||
                       std::is_enum_v<std::decay_t<T>> ||
                       std::is_arithmetic_v<std::decay_t<T>> ||
                       std::is_pointer_v<std::decay_t<T>> ||
                       stringify_hook<std::decay_t<T>> ||
                       std::is_convertible_v<const T&, string_view>;

template <typename A, typename B>
concept can_str_cat = str_cat_able<A> && str_cat_able<B>;
}  // namespace internal

class check_builder {
 public:
  check_builder(bool condition, const char* expression, const char* file, int line)
      : condition_(condition), expression_(expression), file_(file), line_(line) {}

  // 書式が続く形（CHECK(cond, "why %d", v)）。崩れていれば、この場で止める。
  //
  // 最初の引数を string_view に固定すると、比較の形（下の (a, b) を受ける控え）と
  // 区別が付かない（CHECK_EQ の両辺が文字列の時、どちらにも成れる）。
  // 書式は「文字列の形」でしか来ないので、そこだけ制約する。
  template <typename Format, typename... Args>
    requires(std::is_convertible_v<const Format&, string_view>)
  check_builder(bool condition, const char* expression, const char* file, int line,
                Format&& format, const Args&... args)
      : condition_(condition), expression_(expression), file_(file), line_(line),
        checked_(true) {
    if (condition_) return;
    std::string detail;
    if constexpr (sizeof...(Args) == 0) {
      detail = std::string(string_view(format));
    } else {
      detail = str_format(string_view(format), args...);
    }
    internal::fail_check(file_, line_, expression_, detail);
  }

  // 比較の形（CHECK_EQ など）。両辺の値を添えて、失敗したらその場で止める。
  // 成功していれば何もしない（後ろに << が続いても捨てる）。
  //
  // **値の文字化は失敗した時だけ行う。** 両辺の型が str_cat で文字にできるとは
  // 限らない（mozc は反復子を比べる：converter/immutable_converter.cc の
  // DCHECK_NE(it, end())）。Abseil も失敗するまで文字にしない。
  // 文字にできない型なら、式だけを出す（それでも止まる事は伝わる）。
  template <typename A, typename B>
    requires(!std::is_convertible_v<const A&, string_view>)
  check_builder(bool condition, const char* expression, const char* file, int line,
                const A& a, const B& b)
      : condition_(condition), expression_(expression), file_(file), line_(line),
        checked_(true) {
    if (condition_) return;
    std::string detail;
    if constexpr (internal::can_str_cat<A, B>) {
      detail = str_cat("(", a, ") vs (", b, ")");
    }
    internal::fail_check(file_, line_, expression_, detail);
  }

  check_builder(const check_builder&) = delete;
  check_builder& operator=(const check_builder&) = delete;
  check_builder(check_builder&& other) noexcept
      : condition_(other.condition_), expression_(other.expression_), file_(other.file_),
        line_(other.line_), text_(std::move(other.text_)), checked_(other.checked_) {
    other.condition_ = true;  // move 元は止めない
    other.moved_from_ = true;
  }

  ~check_builder() {
    if (!condition_ && !moved_from_ && !checked_) {
      internal::fail_check(file_, line_, expression_, text_);
    }
  }

  template <typename T>
  check_builder& operator<<(const T& value) {
    // 条件が成り立っている間は組み立てない（無駄な仕事をしない）。
    if (!condition_) internal::append_value(&text_, value);
    return *this;
  }

  using manipulator = std::ostream& (*)(std::ostream&);
  check_builder& operator<<(manipulator m) {
    if (condition_) return *this;
    if (m == static_cast<manipulator>(std::endl)) text_.push_back('\n');
    return *this;
  }

 private:
  bool condition_;
  const char* expression_;
  const char* file_;
  int line_;
  std::string text_;
  // 書式の形で既に判定したか。したなら、文の終わりには何もしない。
  bool checked_ = false;
  bool moved_from_ = false;
};

// 比較の CHECK の本体。check_builder を土台にする：値の組を添えてから、
// 失敗なら止める。成功していれば何もせず、後ろの << も捨てる。
template <typename A, typename B>
class check_op_builder : public check_builder {
 public:
  check_op_builder(bool condition, const char* expression, const char* file,
                   int line, const A& a, const B& b)
      : check_builder(condition, expression, file, line, a, b) {}
};

namespace internal {

// 値を使わない事を明示する。NDEBUG の DCHECK_NOTNULL がこれを使う。
template <typename T>
inline T* ignore_value(T* value) {
  (void)value;
  return value;
}

// NDEBUG の時の DCHECK の受け手。何もせず、何でも受ける。
// これが無いと DCHECK(x) << "why"; が組み立たない（(void)0 << x は書けない）。
class null_log_builder {
 public:
  template <typename T>
  null_log_builder& operator<<(const T&) {
    return *this;
  }
  using manipulator = std::ostream& (*)(std::ostream&);
  null_log_builder& operator<<(manipulator) { return *this; }
};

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

// VLOG の詳しさ。Abseil の FLAGS_v に当たる物。
//
// VLOG(n) は n <= vlog_level() の時に書く。mozc の base/vlog.cc は
// 「--v の値」と「設定の verbose_level」の大きい方をここへ入れる。
inline int vlog_level() { return internal::vlog_level_storage().load(); }
inline void set_vlog_level(int level) { internal::vlog_level_storage().store(level); }
inline bool vlog_is_on(int level) { return level <= vlog_level(); }

// 書式で書く形。LOG(INFO, "x=%d", x)。
template <typename... Args>
inline void log_message(log_severity severity, const char* file, int line,
                        string_view format, const Args&... args) {
  internal::emit_log(severity, file, line, str_format(format, args...));
}

// 条件付きの書式。LOG_IF(INFO, cond, "x=%d", x)。
template <typename... Args>
inline void log_if(bool condition, log_severity severity, const char* file, int line,
                   string_view format, const Args&... args) {
  if (!condition) return;
  internal::emit_log(severity, file, line, str_format(format, args...));
}

// VLOG の書式の形。
template <typename... Args>
inline void log_v(int level, const char* file, int line, string_view format,
                  const Args&... args) {
  if (!vlog_is_on(level)) return;
  internal::emit_log(log_severity::k_info, file, line, str_format(format, args...));
}

// CHECK の本体（説明なし）。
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

// CHECK_OK の本体。status か status_or が失敗なら止まる。
// CHECK_OK は `CHECK_OK(x) << "why";` の形で使われる（mozc が使う）。だから void ではなく
// check_builder を返す：成り立っていれば何もせず、崩れていればその場で止める。
inline check_builder check_ok_impl(const status& s, const char* expression,
                                   const char* file, int line) {
  if (!s.ok()) internal::fail_check(file, line, expression, s.to_string());
  // ここへ来るのは成り立った時だけ（崩れていれば fail_check が止める）。だから
  // 後の << は捨てられる builder を返す。
  return check_builder(true, expression, file, line);
}

template <typename T>
inline check_builder check_ok_impl(const status_or<T>& value, const char* expression,
                                   const char* file, int line) {
  return check_ok_impl(value.status(), expression, file, line);
}

}  // namespace nbase

// ---------------------------------------------------------------------------
// マクロ
// ---------------------------------------------------------------------------
// マクロにするのは、失敗した時に「その式」と「その場所」を出す為。
// 式を文字列にするには # が要るので、関数では代われない。
//
// 書き方が二つあるのは、どちらも mozc が使うから：
//   LOG(INFO) << a << b;      ← 引数が無い形。builder を返す。
//   LOG(INFO, "a=%d", a);      ← 書式が続く形。その場で書く。
// __VA_OPT__ で「書式が続いたか」を見て分ける。

// 重大度の綴りを型へ写す。LOG(INFO) と LOG(WARNING) の両方を受ける為。
#define NBASE_LOG_SEVERITY_INFO ::nbase::log_severity::k_info
#define NBASE_LOG_SEVERITY_WARNING ::nbase::log_severity::k_warning
#define NBASE_LOG_SEVERITY_ERROR ::nbase::log_severity::k_error
#define NBASE_LOG_SEVERITY_FATAL ::nbase::log_severity::k_fatal
// DFATAL は Abseil の疑似の重大度：組みが NDEBUG の時は ERROR、そうでなければ FATAL。
// mozc は「あってはならないが、製品では止めない」所に使う（composer の不変条件など）。
// 例外を使わない組みなので、ここでも同じ意味にしてある。
#ifdef NDEBUG
#define NBASE_LOG_SEVERITY_DFATAL ::nbase::log_severity::k_error
#else
#define NBASE_LOG_SEVERITY_DFATAL ::nbase::log_severity::k_fatal
#endif

#define LOG(severity, ...)                                                    \
  ::nbase::log_builder(NBASE_LOG_SEVERITY_##severity, __FILE__, __LINE__       \
                       __VA_OPT__(, ) __VA_ARGS__)

#define LOG_IF(severity, condition, ...)                                       \
  ::nbase::conditional_log_builder((condition), NBASE_LOG_SEVERITY_##severity, \
                                   __FILE__, __LINE__ __VA_OPT__(, ) __VA_ARGS__)

// VLOG(n) は n <= vlog_level() の時に書く。n は「詳しさ」で、大きい程細かい。
#define VLOG(level, ...)                                                      \
  ::nbase::conditional_log_builder(::nbase::vlog_is_on(level),                \
                                   ::nbase::log_severity::k_info, __FILE__,    \
                                   __LINE__ __VA_OPT__(, ) __VA_ARGS__)

// mozc の MOZC_VLOG(n) と同じ物。mozc の base/vlog.h の書き方を受ける。
#define MOZC_VLOG(level, ...) VLOG(level __VA_OPT__(, ) __VA_ARGS__)

// CHECK。条件が成り立たなければ止まる。
//   CHECK(cond);
//   CHECK(cond) << "why " << v;
//   CHECK(cond, "why %d", v);
#define CHECK(condition, ...)                                                  \
  ::nbase::check_builder(static_cast<bool>(condition), #condition, __FILE__,    \
                         __LINE__ __VA_OPT__(, ) __VA_ARGS__)

// CHECK の比較版。失敗した時に両方の値を出す。
// 比較の CHECK。**式として終われる形にする**（do/while にしない）。
// mozc は CHECK_LT(a, b) << "むり" と書く（12 箇所）。do/while で包むと、後ろの << が
// 文の外に出て組めない。だから check_builder を返し、失敗した時だけ値を添えて止める。
//
// 両辺を **一度だけ** 評価する。上の注釈は「参照で受けてから使う」と書いていたが、
// マクロの引数は式なので、そのまま三度書けば三度評価される（++counter が三度走った）。
// 一度だけにするには、受け取った値を実引数として渡す前に一度だけ評価する必要がある。
//
// ここは「値を受けて、比べて、崩れていれば止める」を一つの関数で行う形にしてある。
// 評価は関数の引数として一度だけ起き、比べるのは受け取った値。
namespace internal {
// 比較の演算子を型にする（マクロの引数に演算子そのものを書けない為）。
struct equal_op { template <typename A, typename B> bool operator()(const A& a, const B& b) const { return a == b; } };
struct not_equal_op { template <typename A, typename B> bool operator()(const A& a, const B& b) const { return a != b; } };
struct less_op { template <typename A, typename B> bool operator()(const A& a, const B& b) const { return a < b; } };
struct less_equal_op { template <typename A, typename B> bool operator()(const A& a, const B& b) const { return a <= b; } };
struct greater_op { template <typename A, typename B> bool operator()(const A& a, const B& b) const { return a > b; } };
struct greater_equal_op { template <typename A, typename B> bool operator()(const A& a, const B& b) const { return a >= b; } };
}  // namespace internal

namespace internal {
// 両辺を **一度だけ** 評価する。マクロの引数は式なので、`a` を複数回書けば複数回評価される
// （実際に CHECK_EQ(++counter, 99) の counter が二度増えた）。だから評価は関数の実引数で
// 一度だけ起こし、比べるのは受け取った値にする。
//
// 使い方（マクロの中）：nbase::internal::check_op(==, #a " == " #b, file, line, a, b)
// 引数はどれも一度しか現れない。
template <typename A, typename B, typename Op>
inline check_op_builder check_op(Op op, const char* expression, const char* file, int line,
                                 const A& a, const B& b) {
  return check_op_builder(op(a, b), expression, file, line, a, b);
}
}  // namespace internal

#define CHECK_EQ(a, b) \
  ::nbase::internal::check_op(::nbase::internal::equal_op{}, #a " == " #b, __FILE__, __LINE__, a, b)
#define CHECK_LT(a, b) \
  ::nbase::internal::check_op(::nbase::internal::less_op{}, #a " < " #b, __FILE__, __LINE__, a, b)
#define CHECK_LE(a, b) \
  ::nbase::internal::check_op(::nbase::internal::less_equal_op{}, #a " <= " #b, __FILE__, __LINE__, a, b)
#define CHECK_GT(a, b) \
  ::nbase::internal::check_op(::nbase::internal::greater_op{}, #a " > " #b, __FILE__, __LINE__, a, b)
#define CHECK_GE(a, b) \
  ::nbase::internal::check_op(::nbase::internal::greater_equal_op{}, #a " >= " #b, __FILE__, __LINE__, a, b)

#define CHECK_NE(a, b) \
  ::nbase::internal::check_op(::nbase::internal::not_equal_op{}, #a " != " #b, __FILE__, __LINE__, a, b)
#define CHECK_EQ(a, b) NBASE_CHECK_OP(==, a, b)
#define CHECK_LE(a, b) NBASE_CHECK_OP(<=, a, b)
#define CHECK_GT(a, b) NBASE_CHECK_OP(>, a, b)
#define CHECK_GE(a, b) NBASE_CHECK_OP(>=, a, b)

// CHECK_NOTNULL。nullptr なら止まり、そうでなければそのポインタを返す。
#define CHECK_NOTNULL(value) \
  ::nbase::check_not_null_impl((value), #value, __FILE__, __LINE__)

// CHECK_OK。status か status_or が失敗なら止まる。
#define CHECK_OK(value) ::nbase::check_ok_impl((value), #value, __FILE__, __LINE__)

// DCHECK 系。NDEBUG の時は while(false) の後ろへ丸ごと入れる。
//
// これは Abseil と同じ手掛かりで、二つの事を同時に満たす：
//  1. 中身が組み立つ（DCHECK(x) << a << b; の形が残せる）。
//  2. 実行されない（条件も引数も評価されない）ので、副作用のある式を入れても動かない。
// 三項演算子や (void)0 では、<< の連鎖が組み立たないのでこの形にしてある。
#ifdef NDEBUG
#define DCHECK(condition, ...) \
  while (false) CHECK(condition __VA_OPT__(, ) __VA_ARGS__)
#define DCHECK_EQ(a, b) while (false) CHECK_EQ(a, b)
#define DCHECK_NE(a, b) while (false) CHECK_NE(a, b)
#define DCHECK_LT(a, b) while (false) CHECK_LT(a, b)
#define DCHECK_LE(a, b) while (false) CHECK_LE(a, b)
#define DCHECK_GT(a, b) while (false) CHECK_GT(a, b)
#define DCHECK_GE(a, b) while (false) CHECK_GE(a, b)
// NDEBUG でも値は返す（CHECK_NOTNULL と同じ形で使えるように）。
// 但し使わないと警告が出るので、参照で受けて捨てる形にしてある。
#define DCHECK_NOTNULL(value) \
  (::nbase::internal::ignore_value((value)))
#define DCHECK_OK(value) while (false) CHECK_OK(value)
#define DLOG(severity) while (false) LOG(severity)
#define DLOG_IF(severity, condition) while (false) LOG_IF(severity, condition)
#define DVLOG(level) while (false) VLOG(level)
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
#define DLOG(severity) LOG(severity)
#define DLOG_IF(severity, condition) LOG_IF(severity, condition)
#define DVLOG(level) VLOG(level)
#endif
