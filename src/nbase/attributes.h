// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// 印（attribute）：コンパイラーと読む人に、値の寿命・null の可否・鍵の持ち方を伝えるだけの物。
// Abseil の absl/base/attributes.h・nullability.h・thread_annotations.h・optimization.h に当たる。
//
// ここが引き受ける理由：mozc の source は、これらの印を **コードの意味を変えずに** 使っている
// （最適化の助けと、読む人への注意だけ）。だから Nocturne の移植では、C++23 の標準の印
// （[[...]]）と、何もしない空の印に写せる。振る舞いは変わらない。
//
// 名前は上流の物を使わない。大文字の ABSL_ は NBASE_ に、小文字の absl_nonnull などは
// nb_nonnull などに写す（ports/mozc/rewrite.py が機械的に行う）。Abseil の名前を Nocturne が
// 引き受けるのは身代わり（shim）になるので、しない。
#pragma once

// ---- null の可否 ----
// null の可否の印は **空** にする。理由：mozc は `std::string* absl_nonnull p` のように
// ポインタの後に書く。clang の _Nonnull はその位置では型の一部として読まれず、宣言が壊れる
// （`expected ')'` になる）。印は読む人と解析器への注意だけで、組みの意味を変えないので、
// ここでは何も出さない。null の可否を機械に確かめさせたい時は、この見出しの中で
// [[clang::nonnull]] の付く形に作り直す（呼ぶ側の書き方を変えずに済む）。
#define NBASE_NONNULL
#define NBASE_NULLABLE
// 小文字の印の綴り。mozc の source は absl_nonnull と書いているが、その名前を nbase が
// 引き受けるのは Abseil の身代わりをする事になり、禁じている shim になる。だから名前は
// nb_nonnull / nb_nullable / nb_offset にして、source の側を書き換える
// （ports/mozc/rewrite.py が機械的に写す）。
#ifndef nb_nonnull
#define nb_nonnull NBASE_NONNULL
#endif
#ifndef nb_nullable
#define nb_nullable NBASE_NULLABLE
#endif
#ifndef nb_offset
#define nb_offset
#endif

// ---- 寿命 ----
// 「返す参照は引数の寿命を超えない」を読む人と解析器に伝える。clang の lifetimebound。
#if defined(__clang__) && __has_cpp_attribute(clang::lifetimebound)
#define NBASE_ATTRIBUTE_LIFETIME_BOUND [[clang::lifetimebound]]
#else
#define NBASE_ATTRIBUTE_LIFETIME_BOUND
#endif

// ---- 鍵 ----
// 排他の鍵（mutex）と、それに守られる欄・排他の範囲を言う。中身は空：意味は読む人と解析器の物で、
// 組みには影響しない。Abseil と同じく空にしてある（thread safety analysis を使う時だけ効く）。
#define NBASE_GUARDED_BY(x)
#define NBASE_LOCKS_EXCLUDED(...)
#define NBASE_EXCLUSIVE_LOCKS_REQUIRED(...)
#define NBASE_SHARED_LOCKS_REQUIRED(...)
#define NBASE_EXCLUSIVE_LOCK_FUNCTION(...)
#define NBASE_SHARED_LOCK_FUNCTION(...)
#define NBASE_UNLOCK_FUNCTION(...)
#define NBASE_LOCKABLE
#define NBASE_SCOPED_LOCKABLE
#define NBASE_NO_THREAD_SAFETY_ANALYSIS

// ---- その他の印 ----
#define NBASE_ATTRIBUTE_PACKED __attribute__((packed))
#define NBASE_DEPRECATED(message) [[deprecated(message)]]
#define NBASE_UNREACHABLE() __builtin_unreachable()
#define NBASE_ANNOTATE_MEMORY_IS_INITIALIZED(p, n)
#define NBASE_PREDICT_TRUE(x) (__builtin_expect(!!(x), 1))
#define NBASE_PREDICT_FALSE(x) (__builtin_expect(!!(x), 0))
#define NBASE_CACHELINE_ALIGNED alignas(64)
#define NBASE_HAVE_BUILTIN(x) __has_builtin(x)

// 定数の初期化（静的の寿命の前に組める）。C++20 の constinit がそのまま使える。
#define NBASE_CONST_INIT constinit

namespace nbase {
// kConstInit は「この値は constinit で組める」の印として、Abseil では値として渡される。
// nbase では何もしない型にして、`Mutex m(k_const_init)` の形をそのまま受ける。
struct const_init_token {
  explicit constexpr const_init_token() = default;
};
inline constexpr const_init_token k_const_init{};
}  // namespace nbase
