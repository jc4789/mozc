// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// 呼び出し可能な物の入れ物と、後始末。Abseil の functional/function_ref.h・
// cleanup.h・any_invocable.h・memory.h に当たる。
//
// この見出しが引き受けるのは四つ：
//  1. function_ref<R(Args...)> … 所有しない参照。確保しない。
//  2. any_invocable<R(Args...)> … 所有する。move だけの物も入る。
//  3. cleanup / make_cleanup … 範囲を抜ける時に一度だけ走る後始末。
//  4. implicit_cast<T> / wrap_unique … 小さな便宜。
//
// 決めた事：
//  - function_ref は所有しない。指す先の寿命は呼ぶ側の責任（Abseil と同じ）。
//    大きさはポインタ二つ分。確保しない。これは mozc が「関数を受ける引数」で
//    std::function の確保を避ける為に使っている物。
//  - any_invocable は std::move_only_function の別名。C++23 にあるので自前で書かない。
//  - cleanup は move だけ。move すると元は走らない（二重に走らせない為）。
//    cancel() で止められる。Abseil と同じ。
//  - implicit_cast<T>(x) は static_cast<T>(x) と同じだが、「暗黙に変換できる所だけ」
//    に限る（Abseil と同じ意図。危ない変換を書けないようにする）。
#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <type_traits>
#include <utility>

namespace nbase {

// ---------------------------------------------------------------------------
// function_ref
// ---------------------------------------------------------------------------
// 呼び出し可能な物を「所有せずに」指す。確保しない。
//
// 用途：関数の引数で「関数を受ける」時。std::function だと入れる物に依っては
// 確保が起きるが、function_ref はポインタ二つ（物へのポインタと、呼ぶ為の関数）で済む。
//
// 約束：指す先は、function_ref を使っている間、生きていること。
// 一時オブジェクトを渡すと、その文の終わりで消えるので、次の文では使えない。
template <typename Signature>
class function_ref;

template <typename R, typename... Args>
class function_ref<R(Args...)> {
 public:
  // 何も指さない物。呼ぶと落ちる（Abseil と同じ）。
  function_ref() = default;
  function_ref(std::nullptr_t) {}  // NOLINT

  // 呼び出し可能な物から作る。所有しない。
  template <typename F>
    requires(!std::is_same_v<std::decay_t<F>, function_ref> &&
             std::is_invocable_r_v<R, F&, Args...>)
  function_ref(F&& f)  // NOLINT: 意図した暗黙変換
      : object_(const_cast<void*>(static_cast<const void*>(std::addressof(f)))),
        callback_([](void* object, Args... args) -> R {
          // 元の型に戻して呼ぶ。object_ は const を外してあるが、
          // 元が const なら F が const になり、呼び方もそれに従う。
          return std::invoke(*static_cast<std::remove_reference_t<F>*>(object),
                             std::forward<Args>(args)...);
        }) {}

  R operator()(Args... args) const {
    return callback_(object_, std::forward<Args>(args)...);
  }

  explicit operator bool() const { return callback_ != nullptr; }

 private:
  using callback_type = R (*)(void*, Args...);

  void* object_ = nullptr;
  callback_type callback_ = nullptr;
};

// ---------------------------------------------------------------------------
// any_invocable
// ---------------------------------------------------------------------------
// 所有する呼び出し可能な物。move だけの物（unique_ptr を掴んだ lambda）も入る。
//
// 中身は std::move_only_function（C++23）。自前で書かない。
// 名前を any_invocable にしてあるのは、mozc の absl::AnyInvocable を機械的に置き換える為。
template <typename Signature>
using any_invocable = std::move_only_function<Signature>;

// ---------------------------------------------------------------------------
// cleanup
// ---------------------------------------------------------------------------
// 範囲を抜ける時に一度だけ走る後始末。
//
// 使い方：
//   auto cleanup = make_cleanup([&] { file.Close(); });
//   ... 範囲を抜けると Close が走る ...
//   cleanup.cancel();  // 走らせたくない時
//
// 決めたこと：
//  - move だけ。move すると元は走らない（二重に走らせない）。
//  - cancel() を呼ぶと走らない。
//  - 走らせる関数は、破棄の時に一度だけ。例外は使わないので、走らせる関数の中で
//    落ちない事が前提（Abseil も同じ）。
template <typename F>
class cleanup {
 public:
  explicit cleanup(F f) : f_(std::move(f)) {}
  ~cleanup() {
    if (active_) f_();
  }

  cleanup(const cleanup&) = delete;
  cleanup& operator=(const cleanup&) = delete;

  cleanup(cleanup&& other) noexcept : f_(std::move(other.f_)), active_(other.active_) {
    other.active_ = false;  // 移した先だけが走る
  }
  cleanup& operator=(cleanup&& other) noexcept {
    if (this == &other) return *this;
    // 先ず自分の後始末を走らせてから、相手の物を受ける。
    if (active_) f_();
    f_ = std::move(other.f_);
    active_ = other.active_;
    other.active_ = false;
    return *this;
  }

  // 走らせない。
  void cancel() { active_ = false; }

 private:
  F f_;
  bool active_ = true;
};

// 後始末を作る。cleanup の型を書かずに済む。
template <typename F>
inline cleanup<F> make_cleanup(F f) {
  return cleanup<F>(std::move(f));
}

// ---------------------------------------------------------------------------
// implicit_cast
// ---------------------------------------------------------------------------
// 暗黙に変換できる所だけを、明示的に書く。
//
// static_cast<T>(x) は危ない変換（int → char など）も通すが、implicit_cast は
// 「暗黙の変換が成り立つ」時だけ通す。Abseil と同じ意図で、同じ制約を置く。
template <typename To, typename From>
  requires(std::is_convertible_v<From&&, To>)
constexpr To implicit_cast(From&& from) {
  return std::forward<From>(from);
}

// ---------------------------------------------------------------------------
// wrap_unique
// ---------------------------------------------------------------------------
// 生のポインタを unique_ptr で包む。Abseil の absl::WrapUnique に当たる。
//
// 用途：new した物を、その場で unique_ptr にする（make_unique が使えない時）。
template <typename T>
inline std::unique_ptr<T> wrap_unique(T* ptr) {
  return std::unique_ptr<T>(ptr);
}

}  // namespace nbase