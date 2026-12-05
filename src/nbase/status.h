// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// 処理の結果を表す status と、値か失敗かを運ぶ status_or。
// Abseil の absl/status/status.h と statusor.h に当たる。
//
// この見出しが引き受けるのは、mozc の関数が返す「成功か、失敗ならその種類と説明」。
// 例外を使わない（-fno-exceptions）ので、失敗は戻り値で伝える。
//
// 決めた事：
//  - status が持つのは code（種類）と message（人向けの説明）だけ。
//    Abseil の status は payload（型付きの追加情報）を持てるが、nbase は持たない。
//    mozc は payload を使っていない（SetPayload / GetPayload の呼び出しが無い）。
//    使う必要が出たら、その時に足す。
//  - raw_code() を持つ。mozc は ExtendedErrorCode（100 以上）を
//    static_cast<absl::StatusCode>(100) として status に入れている
//    （dictionary/user_dictionary_util.cc）。つまり enum の範囲外の値が来る。
//    code() は範囲外を k_unknown に丸め、raw_code() は入った値のまま返す。
//    Abseil の status::code() は範囲外を kUnknown に丸め、raw_code() は生の値を返す。
//    同じ振る舞いにしてある。
//  - status_or<T> は variant<T, status> の上に置く。T が move だけの型でも動く。
//    T が void と参照の時は使えない（mozc も使っていない）。
//  - to_string() は "CODE: message"（Abseil と同じ）。code の名前は大文字。
#pragma once

#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <ostream>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>

#if defined(__nocturne__)
#include <nocturne/core.h>
#endif

namespace nbase {

// 失敗の種類。Abseil の absl::StatusCode と同じ並びと同じ名前（小文字にした物）。
// 値を変えてはいけない：mozc は数値として扱う所がある（raw_code）。
enum class status_code : int {
  k_ok = 0,
  k_cancelled = 1,
  k_unknown = 2,
  k_invalid_argument = 3,
  k_deadline_exceeded = 4,
  k_not_found = 5,
  k_already_exists = 6,
  k_permission_denied = 7,
  k_resource_exhausted = 8,
  k_failed_precondition = 9,
  k_aborted = 10,
  k_out_of_range = 11,
  k_unimplemented = 12,
  k_internal = 13,
  k_unavailable = 14,
  k_data_loss = 15,
  k_unauthenticated = 16,
};

namespace internal {

// code の名前。to_string() と試験が使う。Abseil と同じ大文字。
inline constexpr const char* k_status_code_names[] = {
    "OK",
    "CANCELLED",
    "UNKNOWN",
    "INVALID_ARGUMENT",
    "DEADLINE_EXCEEDED",
    "NOT_FOUND",
    "ALREADY_EXISTS",
    "PERMISSION_DENIED",
    "RESOURCE_EXHAUSTED",
    "FAILED_PRECONDITION",
    "ABORTED",
    "OUT_OF_RANGE",
    "UNIMPLEMENTED",
    "INTERNAL",
    "UNAVAILABLE",
    "DATA_LOSS",
    "UNAUTHENTICATED",
};

inline constexpr int k_status_code_count = 17;

}  // namespace internal

// code を人が読める名前にする。範囲外は "UNKNOWN"（Abseil と同じ）。
inline std::string_view status_code_to_string(status_code code) {
  const int raw = static_cast<int>(code);
  if (raw < 0 || raw >= internal::k_status_code_count) return "UNKNOWN";
  return internal::k_status_code_names[raw];
}

class status;

// 成功した status。mozc の OkStatus() に当たる。
inline status ok_status();

// 処理の結果。code と message だけを持つ。
//
// 大きさは 40 byte 程度（std::string 一つと int）。mozc は status を値で返すので、
// 小さく保つ。message は短い事が多いが、SSO に収まらない事もあるので std::string を持つ。
class status {
 public:
  // 成功。
  status() = default;

  // code と message から作る。code が k_ok の時は message を捨てる（Abseil と同じ）。
  // message は string_view 一本で受ける。std::string も const char* も渡せる。
  // std::string の多重定義を置くと、const char* がどちらにも成れるので曖昧になる。
  status(status_code code, std::string_view message)  // NOLINT: 意図した暗黙変換
      : code_(code),
        message_(code == status_code::k_ok ? std::string() : std::string(message)) {}

  bool ok() const { return code_ == status_code::k_ok; }

  // 種類。範囲外の値が入っていたら k_unknown に丸める。
  status_code code() const {
    const int raw = static_cast<int>(code_);
    if (raw < 0 || raw >= internal::k_status_code_count) return status_code::k_unknown;
    return code_;
  }

  // 入っている値そのまま。mozc の ExtendedErrorCode（100 以上）を読むのに使う。
  status_code raw_code() const { return code_; }

  const std::string& message() const { return message_; }

  // "CODE: message"。Abseil と同じ（成功で message が空なら "OK: "）。
  std::string to_string() const {
    std::string out(status_code_to_string(code()));
    out.append(": ");
    out.append(message_);
    return out;
  }

  // to_string の Abseil の綴り。mozc は s.ToString() と書く（Abseil の Status が
  // ToString を持つ）。同じ物を返す別名で、別の実装ではない。
  std::string ToString() const { return to_string(); }

  // 同じ種類で、message を差し替えた物。Abseil の status::ToString に当たる物は
  // to_string なので、ここは「説明を後から足す」用途。
  status with_message(std::string_view message) const {
    return status(code_, message);
  }

  friend bool operator==(const status& a, const status& b) {
    // Abseil と同じく code と message の両方を見る。
    return a.code_ == b.code_ && a.message_ == b.message_;
  }
  friend bool operator!=(const status& a, const status& b) { return !(a == b); }

  // Abseil の Status::IgnoreError()：状態を捨てる事を明示する（何もしない）。
  void IgnoreError() const {}

 private:
  status_code code_ = status_code::k_ok;
  std::string message_;
};

// std::ostream への書き出し。Abseil の absl::Status は operator<< を持ち、mozc は
// LOG(ERROR) << status と書く（base/mmap.cc など）。無いとそこが組めない。
//
// nbase の log は、ostream の operator<< しか持たない型を ostream 経由で流すので、
// ここに一つ置けば LOG の両方の形（<< と書式）で使える。
inline std::ostream& operator<<(std::ostream& os, const status& s) {
  return os << s.to_string();
}


inline status ok_status() { return status(); }

// 失敗を作る関数。mozc が使う物を全部置く。
// Abseil と同じく、message は string_view でも std::string でも受ける。
// message は string_view 一本で受ける（上の status と同じ理由で多重定義を置かない）。
#define NBASE_DEFINE_STATUS_FACTORY(fn_name, code_value)                       \
  inline status fn_name(std::string_view message) {                            \
    return status(status_code::code_value, message);                           \
  }

NBASE_DEFINE_STATUS_FACTORY(cancelled_error, k_cancelled)
NBASE_DEFINE_STATUS_FACTORY(unknown_error, k_unknown)
NBASE_DEFINE_STATUS_FACTORY(invalid_argument_error, k_invalid_argument)
NBASE_DEFINE_STATUS_FACTORY(deadline_exceeded_error, k_deadline_exceeded)
NBASE_DEFINE_STATUS_FACTORY(not_found_error, k_not_found)
NBASE_DEFINE_STATUS_FACTORY(already_exists_error, k_already_exists)
NBASE_DEFINE_STATUS_FACTORY(permission_denied_error, k_permission_denied)
NBASE_DEFINE_STATUS_FACTORY(resource_exhausted_error, k_resource_exhausted)
NBASE_DEFINE_STATUS_FACTORY(failed_precondition_error, k_failed_precondition)
NBASE_DEFINE_STATUS_FACTORY(aborted_error, k_aborted)
NBASE_DEFINE_STATUS_FACTORY(out_of_range_error, k_out_of_range)
NBASE_DEFINE_STATUS_FACTORY(unimplemented_error, k_unimplemented)
NBASE_DEFINE_STATUS_FACTORY(internal_error, k_internal)
NBASE_DEFINE_STATUS_FACTORY(unavailable_error, k_unavailable)
NBASE_DEFINE_STATUS_FACTORY(data_loss_error, k_data_loss)
NBASE_DEFINE_STATUS_FACTORY(unauthenticated_error, k_unauthenticated)

#undef NBASE_DEFINE_STATUS_FACTORY

// 種類を訊く関数。mozc は IsNotFound などを 10 箇所以上で使う。
inline bool is_not_found(const status& s) { return s.code() == status_code::k_not_found; }
inline bool is_unimplemented(const status& s) {
  return s.code() == status_code::k_unimplemented;
}
inline bool is_already_exists(const status& s) {
  return s.code() == status_code::k_already_exists;
}
inline bool is_out_of_range(const status& s) {
  return s.code() == status_code::k_out_of_range;
}
inline bool is_unknown(const status& s) { return s.code() == status_code::k_unknown; }
inline bool is_invalid_argument(const status& s) {
  return s.code() == status_code::k_invalid_argument;
}
inline bool is_permission_denied(const status& s) {
  return s.code() == status_code::k_permission_denied;
}
inline bool is_cancelled(const status& s) { return s.code() == status_code::k_cancelled; }
inline bool is_internal(const status& s) { return s.code() == status_code::k_internal; }
inline bool is_unavailable(const status& s) { return s.code() == status_code::k_unavailable; }

// errno を status に写す。Abseil の ErrnoToStatus と同じ対応。
//
// 但し Nocturne には errno が無い（失敗は N_ERR_* で返る）。この関数は
// ホストで組む時（移植の途中の試験や道具）の為に置いてある。Nocturne の上では
// 使わない。N_ERR_* から status へ写す関数は、必要になった時に足す。
// この判断は README に書いた。
status errno_to_status(int error_number, std::string_view message);

namespace internal {

// errno の値から code を選ぶ。表は Abseil の status.cc と同じ。
// 値は環境で違うので、#ifdef で包む。無い物は k_unknown。
inline status_code errno_to_code(int e) {
  if (e == 0) return status_code::k_ok;
  // switch ではなく if の連なりにしてある。Nocturne の errno.h は、幾つかの POSIX の名前を
  // 同じ N_ERR_* の値に写す（EPERM と EACCES が同じ、など）ので、switch だと case の値が
  // 重複して組めない。if の連なりなら重複してよい。
#ifdef ECANCELED
  if (e == ECANCELED) return status_code::k_cancelled;
#endif
#ifdef EINVAL
  if (e == EINVAL) return status_code::k_invalid_argument;
#endif
#ifdef ETIMEDOUT
  if (e == ETIMEDOUT) return status_code::k_deadline_exceeded;
#endif
#ifdef ENOENT
  if (e == ENOENT) return status_code::k_not_found;
#endif
#ifdef EEXIST
  if (e == EEXIST) return status_code::k_already_exists;
#endif
#ifdef EACCES
  if (e == EACCES) return status_code::k_permission_denied;
#endif
#ifdef EPERM
  if (e == EPERM) return status_code::k_permission_denied;
#endif
#ifdef ENOSPC
  if (e == ENOSPC) return status_code::k_resource_exhausted;
#endif
#ifdef ENOMEM
  if (e == ENOMEM) return status_code::k_resource_exhausted;
#endif
#ifdef EMFILE
  if (e == EMFILE) return status_code::k_resource_exhausted;
#endif
#ifdef E2BIG
  if (e == E2BIG) return status_code::k_resource_exhausted;
#endif
#ifdef EFBIG
  if (e == EFBIG) return status_code::k_out_of_range;
#endif
#ifdef ERANGE
  if (e == ERANGE) return status_code::k_out_of_range;
#endif
#ifdef ENOSYS
  if (e == ENOSYS) return status_code::k_unimplemented;
#endif
#ifdef EOPNOTSUPP
  if (e == EOPNOTSUPP) return status_code::k_unimplemented;
#endif
#ifdef EDEADLK
  if (e == EDEADLK) return status_code::k_aborted;
#endif
#ifdef EAGAIN
  if (e == EAGAIN) return status_code::k_unavailable;
#endif
#ifdef EINTR
  if (e == EINTR) return status_code::k_unavailable;
#endif
#ifdef ECONNREFUSED
  if (e == ECONNREFUSED) return status_code::k_unavailable;
#endif
#ifdef EIO
  if (e == EIO) return status_code::k_data_loss;
#endif
  return status_code::k_unknown;
}

// 数の説明を付ける。Abseil の strerror に当たる物が Nocturne に無いので、
// ここでは errno の数だけを書く。ホストでは std::strerror を使えるが、
// Nocturne で組む時に要らない依存を持たないように、数を書くだけにしてある。
inline std::string errno_description(int e) {
  char buf[32];
  const auto r = std::to_chars(buf, buf + sizeof(buf), e);
  return std::string(buf, r.ptr);
}

}  // namespace internal

inline status errno_to_status(int error_number, std::string_view message) {
  const status_code code = internal::errno_to_code(error_number);
  if (code == status_code::k_ok) return status();
  std::string text(message);
  text.append(": ");
  text.append(internal::errno_description(error_number));
  return status(code, std::move(text));
}

// ---------------------------------------------------------------------------
// status_or<T>
// ---------------------------------------------------------------------------
// 値か失敗かを運ぶ。Abseil の absl::StatusOr<T> に当たる。
//
// 決めた事：
//  - T からの暗黙変換と status からの暗黙変換を受ける（Abseil と同じ）。
//    これで `return 42;` と `return not_found_error("x");` の両方が書ける。
//  - T が move だけの型でも動く（std::variant が move を運ぶ）。
//  - T が void と参照の時は使えない（static_assert で止める）。
//    mozc は StatusOr<void> も StatusOr<T&> も使っていない。
//  - value() は中身が無い時に落ちる（例外を投げない為）。落ちる前に stderr へ理由を書く。
//    Abseil は例外か落ちる。nbase は落ちるだけ（例外が使えないので）。
//    呼ぶ前に ok() を見るのが約束。

template <typename T>
class [[nodiscard]] status_or {
  static_assert(!std::is_void_v<T>, "status_or<void> は使えない");
  static_assert(!std::is_reference_v<T>, "status_or<T&> は使えない");

 public:
  using value_type = T;

  // 失敗。
  status_or(nbase::status s)  // NOLINT: 意図した暗黙変換
      : value_(std::in_place_index<1>, std::move(s)) {}

  // 成功。T から暗黙に作れる（Abseil と同じ）。
  template <typename U = T>
    requires(std::is_constructible_v<T, U&&> &&
             !std::is_same_v<std::decay_t<U>, nbase::status> &&
             !std::is_same_v<std::decay_t<U>, status_or>)
  status_or(U&& value)  // NOLINT
      : value_(std::in_place_index<0>, std::forward<U>(value)) {}

  // その場で作る。status_or<std::string> s(std::in_place, "abc") の形。
  template <typename... Args>
  explicit status_or(std::in_place_t, Args&&... args)
      : value_(std::in_place_index<0>, std::forward<Args>(args)...) {}

  bool ok() const { return value_.index() == 0; }
  bool has_value() const { return ok(); }

  // 失敗の内容。成功している時は OK の status を返す（Abseil と同じ）。
  // 戻り値の型を nbase::status と書くのは、メンバー関数の名前が型名を隠す為
  // （Abseil の StatusOr も同じ所で absl::Status と書いている）。
  nbase::status status() const {
    if (value_.index() == 0) return nbase::status();
    return std::get<1>(value_);
  }

  const T& value() const& {
    check_has_value();
    return std::get<0>(value_);
  }
  T& value() & {
    check_has_value();
    return std::get<0>(value_);
  }
  T&& value() && {
    check_has_value();
    return std::move(std::get<0>(value_));
  }

  const T& operator*() const& { return value(); }
  T& operator*() & { return value(); }
  T&& operator*() && { return std::move(*this).value(); }
  const T* operator->() const { return &value(); }
  T* operator->() { return &value(); }

  // 失敗の内容。成功している時に呼ぶと落ちる（Abseil と同じ）。
  const nbase::status& error() const& {
    check_has_value(false);
    return std::get<1>(value_);
  }
  nbase::status& error() & {
    check_has_value(false);
    return std::get<1>(value_);
  }

  // 中身を取り出す。無ければ fallback。
  template <typename U>
  T value_or(U&& fallback) const& {
    if (ok()) return std::get<0>(value_);
    return static_cast<T>(std::forward<U>(fallback));
  }
  template <typename U>
  T value_or(U&& fallback) && {
    if (ok()) return std::move(std::get<0>(value_));
    return static_cast<T>(std::forward<U>(fallback));
  }

 private:
  // 中身が無いのに value() を呼んだ時。例外が使えないので落とす。
  void check_has_value(bool expect_value = true) const {
    const bool good = expect_value ? ok() : !ok();
    if (!good) {
#if defined(__nocturne__)
      const char* msg = expect_value
                            ? "nbase::status_or: value() called on an error status"
                            : "nbase::status_or: error() called on an ok status_or";
      n_log(n_text{reinterpret_cast<const uint8_t*>(msg), static_cast<uint64_t>(std::strlen(msg))});
#else
      std::fprintf(stderr, "nbase::status_or: %s\n",
                   expect_value ? "value() called on an error status"
                                : "error() called on an ok status_or");
#endif
      std::abort();
    }
  }

  std::variant<T, nbase::status> value_;
};

// 成功の status_or を作る。Abseil の absl::StatusOr の形に合わせた物。
// make_status_or(42) の形で使う。
template <typename T>
inline status_or<std::decay_t<T>> make_status_or(T&& value) {
  return status_or<std::decay_t<T>>(std::forward<T>(value));
}


// status_or<T> の書き出し。Abseil の StatusOr は operator<< を持つ。
// 成功なら中身、失敗なら status を書く（人が読む為だけの物）。
// 中身の型が operator<< を持たない場合は、この控えが選ばれないようにしてある。
template <typename T>
  requires requires(std::ostream& os, const T& v) { os << v; }
inline std::ostream& operator<<(std::ostream& os, const status_or<T>& v) {
  if (v.ok()) return os << *v;
  return os << v.status();
}

}  // namespace nbase