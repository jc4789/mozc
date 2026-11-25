// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// 連続した範囲を見る為の span。Abseil の absl::Span に当たる。
//
// この見出しが足すのは型の別名と、範囲の端を切り出す関数だけ。中身は std::span。
// そうする理由：mozc の absl::Span は「見るだけ」の意味しか持たず、
// std::span と振る舞いが同じ（要素の型、大きさ、部分範囲、反復子）。別の型を作ると
// std::span を受ける関数（std の algorithms）へ渡す時に写しが要る。
//
// Abseil との違い：extent を持つ absl::Span<T, N> は std::span と同じ意味で使えるが、
// nbase では span<T>（動的）と span<T, N>（固定）の両方を std::span の別名にしている。
// make_span / make_const_span は Abseil と同じく、配列・std::vector・std::array・
// 生のポインタと大きさを受ける。
//
// 注意：first(s, n) / last(s, n) は実物の Abseil では absl::Span::first() / ::last()
// （メンバー関数）で、自由関数ではない。nbase ではメンバーを std::span から引き継ぎつつ、
// mozc の呼び方（.first(n) / .last(n)）もそのまま通る。自由関数 first / last は、
// std::span に無い「範囲の端を切り出す」を書き易くする為に足した物。
#pragma once

#include <cstddef>
#include <initializer_list>
#include <iterator>
#include <span>
#include <type_traits>
#include <vector>

namespace nbase {

// 動的な大きさの span。Abseil の absl::Span<T> と同じ位置に置く。
template <typename T, size_t Extent = std::dynamic_extent>
using span = std::span<T, Extent>;

// 範囲から span を作る。配列は大きさを型から取り、vector などは data() と size() を使う。
// Abseil の MakeSpan と同じで、一時オブジェクトを受けると寿命が切れるので、
// 呼ぶ側は「見る先が生きている間だけ」使う事。
template <typename T, size_t N>
constexpr span<T, N> make_span(T (&array)[N]) noexcept {
  return span<T, N>(array);
}

template <typename Container>
constexpr auto make_span(Container& c) {
  return span<typename Container::value_type>(c.data(), c.size());
}

template <typename T>
constexpr span<T> make_span(T* ptr, size_t size) noexcept {
  return span<T>(ptr, size);
}

template <typename T>
constexpr span<const T> make_span(const std::vector<T>& v) {
  return span<const T>(v.data(), v.size());
}

// 読むだけの span を作る。Abseil の MakeConstSpan に当たる。
template <typename T, size_t N>
constexpr span<const T, N> make_const_span(const T (&array)[N]) noexcept {
  return span<const T, N>(array);
}

template <typename Container>
constexpr auto make_const_span(const Container& c) {
  return span<const typename Container::value_type>(c.data(), c.size());
}

template <typename T>
constexpr span<const T> make_const_span(const T* ptr, size_t size) noexcept {
  return span<const T>(ptr, size);
}

// 範囲の先頭 n 個を見る。n が大きさを越えたら全体（std::span::first と同じで、
// 越えた時に落ちるのではなく丸める）。
//
// 注意：std::span::first(n) は範囲外で未定義の振る舞いになる（契約違反）。
// ここの自由関数 first は丸める。どちらを使うかは呼ぶ側が選ぶ。
template <typename T, size_t N>
constexpr span<T, std::dynamic_extent> first(span<T, N> s, size_t n) noexcept {
  return s.first(n > s.size() ? s.size() : n);
}

// 範囲の末尾 n 個を見る。n が大きさを越えたら全体。
template <typename T, size_t N>
constexpr span<T, std::dynamic_extent> last(span<T, N> s, size_t n) noexcept {
  return s.last(n > s.size() ? s.size() : n);
}

// 後ろから n 個を落とした残り（std::span::drop_back と同じ意味）。
template <typename T, size_t N>
constexpr span<T, std::dynamic_extent> drop_back(span<T, N> s, size_t n) noexcept {
  return s.first(n > s.size() ? 0 : s.size() - n);
}

// 前から n 個を落とした残り（std::span::subspan の言い換え）。
template <typename T, size_t N>
constexpr span<T, std::dynamic_extent> drop_front(span<T, N> s, size_t n) noexcept {
  return s.subspan(n > s.size() ? s.size() : n);
}


// mozc は JoinPath({path1, path2}) のように、波括弧の並びを span<const string_view> として渡す。
// std::span は波括弧の並びからの暗黙の変換を受けないので、その一つの形だけを受ける包みを置く。
// これは「span を別の型にする」のではなく、初期化の一つの道を足すだけ（operator() を持たない）。
template <typename T>
class initializer_span : public std::span<T> {
 public:
  using std::span<T>::span;
  initializer_span(std::initializer_list<std::remove_const_t<T>> init)
      : std::span<T>(init.begin(), init.size()) {}
};

}  // namespace nbase
