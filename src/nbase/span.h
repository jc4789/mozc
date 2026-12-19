// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// 連続した範囲を見る為の span。Abseil の absl::Span に当たる。
//
// 自前の型にしてある。std::span の別名にしない理由：
//  - 上流の mozc は absl::Span の**振る舞い**に寄りかかっている。とくに
//    `encoded_lengths_.remove_prefix(1)`（converter/inner_segment.h）と
//    `BuildTable({pattern}, ...)`（dictionary/pos_pattern_matcher.cc）は std::span に無い
//    （前者は C++26 で入る、後者は波括弧からの暗黙の変換）。
//  - `subspan(pos, len)` の端の丸め方が違う。Abseil は pos さえ収まっていれば len を丸める。
//    std::span は len が `npos` か `pos + len <= size()` の時だけ通す。
//  - `operator==` を持つ。std::span は持たない（base/file_util.cc が二つの写像を比べる）。
// 別名のままでは、これらを「呼ぶ側を全部書き換える」か「std::span を継承した包みを置く」かの
// どちらかになる。どちらも採らない：前者は上流の意味を移植の都合で変える事になり、
// 後者は std::span を土台にした別物になる。だから nbase の型として書き下す。
//
// 中身（番地と長さの二つ）と、要素への道は std::span と同じ。std::span を受ける関数へは
// 明示の `std::span<T>(s.data(), s.size())` で渡す（暗黙には渡さない。それは型を二つ持つ事になる）。
#pragma once

#include <cstddef>
#include <cstdlib>
#include <initializer_list>
#include <iterator>
#include <type_traits>
#include <utility>
#include <vector>

namespace nbase {

namespace span_internal {

// 容器かどうかの判定。Abseil と同じく data() と size() の両方がある物を容器と見る。
template <typename T, typename = void>
struct has_data : std::false_type {};
template <typename T>
struct has_data<T, std::void_t<decltype(std::declval<T&>().data())>>
    : std::true_type {};

template <typename T, typename = void>
struct has_size : std::false_type {};
template <typename T>
struct has_size<T, std::void_t<decltype(std::declval<const T&>().size())>>
    : std::true_type {};

// const T と U の間で、要素の型が合うか（CV の違いは許す）。
template <typename T, typename U>
inline constexpr bool element_compatible_v =
    std::is_convertible_v<U (*)[], T (*)[]>;

}  // namespace span_internal

// 連続した範囲。Abseil の absl::Span<T> と同じ位置に置く。
//
// Extent は受けるが使わない。Abseil の Span は大きさを型に持たない（常に動的）ので、
// 移植の時に `<T, N>` と書かれた所もそのまま通るようにしてある。mozc にこの書き方は無い。
template <typename T, size_t Extent = static_cast<size_t>(-1)>
class span {
 public:
  using element_type = T;
  using value_type = std::remove_cv_t<T>;
  using pointer = T*;
  using const_pointer = const T*;
  using reference = T&;
  using const_reference = const T&;
  using iterator = pointer;
  using const_iterator = const_pointer;
  using reverse_iterator = std::reverse_iterator<iterator>;
  using const_reverse_iterator = std::reverse_iterator<const_iterator>;
  using size_type = size_t;
  using difference_type = ptrdiff_t;

  // subspan / first / last の「端まで」を表す。
  static constexpr size_type npos = static_cast<size_type>(-1);

  // 空。
  constexpr span() noexcept = default;

  // 番地と長さ。
  constexpr span(pointer array, size_type length) noexcept
      : ptr_(array), len_(length) {}

  // 配列。大きさは型から取る。
  template <size_t N>
  constexpr span(T (&a)[N]) noexcept  // NOLINT: 意図した暗黙変換
      : ptr_(a), len_(N) {}

  // 変更できる容器から、変更できる span を作る。明示の時だけ。
  template <typename V, typename = std::enable_if_t<
                            !std::is_same_v<std::remove_cvref_t<V>, span> &&
                            span_internal::has_data<V>::value &&
                            span_internal::has_size<V>::value &&
                            !std::is_const_v<T> &&
                            span_internal::element_compatible_v<
                                T, std::remove_pointer_t<decltype(
                                       std::declval<V&>().data())>>>>
  explicit constexpr span(V& v) noexcept
      : ptr_(v.data()), len_(v.size()) {}

  // 読むだけの span は、容器から暗黙に作れる（`Span<const T> s = vec;`）。
  template <typename V, typename = std::enable_if_t<
                            !std::is_same_v<std::remove_cvref_t<V>, span> &&
                            span_internal::has_data<V>::value &&
                            span_internal::has_size<V>::value &&
                            std::is_const_v<T> &&
                            span_internal::element_compatible_v<
                                T, std::remove_pointer_t<decltype(
                                       std::declval<const V&>().data())>>>>
  constexpr span(const V& v) noexcept  // NOLINT: 意図した暗黙変換
      : ptr_(v.data()), len_(v.size()) {}

  // 波括弧の並びから。`Process({1, 2, 3})` と書けるのは読むだけの span だけ
  // （並びの配列は式の終わりで消えるので、書ける先を渡せない）。Abseil と同じ制限。
  //
  // この形があるので `BuildTable({pattern}, pos_id_map)` が通る。
  template <typename LazyT = T, typename = std::enable_if_t<std::is_const_v<LazyT>>>
  constexpr span(std::initializer_list<value_type> v) noexcept  // NOLINT
      : ptr_(v.begin()), len_(v.size()) {}

  // 番地。
  constexpr pointer data() const noexcept { return ptr_; }
  constexpr size_type size() const noexcept { return len_; }
  constexpr size_type length() const noexcept { return len_; }
  constexpr bool empty() const noexcept { return len_ == 0; }

  // 要素。境界は見ない（Abseil の operator[] と同じ）。見たい時は at()。
  constexpr reference operator[](size_type i) const noexcept { return ptr_[i]; }

  constexpr reference at(size_type i) const {
    if (i >= len_) {
      // 例外を投げない約束なので、止める。呼ぶ前に大きさを見るのが本来の形。
      std::abort();
    }
    return ptr_[i];
  }

  constexpr reference front() const noexcept { return ptr_[0]; }
  constexpr reference back() const noexcept { return ptr_[len_ - 1]; }

  constexpr iterator begin() const noexcept { return ptr_; }
  constexpr iterator end() const noexcept { return ptr_ + len_; }
  constexpr reverse_iterator rbegin() const noexcept {
    return reverse_iterator(end());
  }
  constexpr reverse_iterator rend() const noexcept {
    return reverse_iterator(begin());
  }

  // 先頭から n 個を落とす。中身を書き換える（Abseil と同じ）。
  constexpr void remove_prefix(size_type n) noexcept {
    // 範囲外は呼ぶ側の誤り。Abseil は硬化の時だけ落ちる。ここも同じで、普段は何も言わない。
    if (n > len_) {
      ptr_ += len_;
      len_ = 0;
      return;
    }
    ptr_ += n;
    len_ -= n;
  }

  // 末尾から n 個を落とす。
  constexpr void remove_suffix(size_type n) noexcept {
    if (n > len_) {
      len_ = 0;
      return;
    }
    len_ -= n;
  }

  // pos から len 個。pos が収まっていれば len は端で丸める（Abseil と同じ。
  // std::span は丸めない）。pos が範囲外なら止める。
  constexpr span subspan(size_type pos = 0, size_type len = npos) const {
    if (pos > len_) {
      std::abort();
    }
    const size_type rest = len_ - pos;
    return span(ptr_ + pos, len < rest ? len : rest);
  }

  // 先頭 len 個。
  constexpr span first(size_type len) const {
    if (len > len_) {
      std::abort();
    }
    return span(ptr_, len);
  }

  // 末尾 len 個。
  constexpr span last(size_type len) const {
    if (len > len_) {
      std::abort();
    }
    return span(ptr_ + (len_ - len), len);
  }

  // 要素が同じか。Abseil の Span は operator== を持つ（std::span は持たない）。
  friend constexpr bool operator==(span a, span b) {
    if (a.size() != b.size()) return false;
    for (size_type i = 0; i < a.size(); ++i) {
      if (!(a[i] == b[i])) return false;
    }
    return true;
  }
  friend constexpr bool operator!=(span a, span b) { return !(a == b); }

  // 容器と比べる（`span == std::vector` の形）。mozc の試験がこの書き方をする。
  template <typename V, typename = std::enable_if_t<
                            span_internal::has_data<V>::value &&
                            span_internal::has_size<V>::value &&
                            !std::is_same_v<std::remove_cvref_t<V>, span>>>
  friend constexpr bool operator==(span a, const V& b) {
    if (a.size() != b.size()) return false;
    for (size_type i = 0; i < a.size(); ++i) {
      if (!(a[i] == b[i])) return false;
    }
    return true;
  }
  template <typename V, typename = std::enable_if_t<
                            span_internal::has_data<V>::value &&
                            span_internal::has_size<V>::value &&
                            !std::is_same_v<std::remove_cvref_t<V>, span>>>
  friend constexpr bool operator==(const V& a, span b) {
    return b == a;
  }

 private:
  pointer ptr_ = nullptr;
  size_type len_ = 0;
};

// 範囲から span を作る。配列は大きさを型から取り、vector などは data() と size() を使う。
// Abseil の MakeSpan と同じで、一時オブジェクトを受けると寿命が切れるので、
// 呼ぶ側は「見る先が生きている間だけ」使う事。
template <typename T, size_t N>
constexpr span<T, N> make_span(T (&array)[N]) noexcept {
  return span<T, N>(array);
}

// 容器から（vector・array・独自の入れ物）。要素の型は data() が返す番地から取るので、
// const の容器からは span<const T> が、変更できる容器からは span<T> ができる（Abseil と同じ）。
// value_type から取ると const の容器で const が落ちる（flat_multimap の const メンバーが踏んだ）。
template <typename Container>
constexpr auto make_span(Container& c) {
  return span<std::remove_pointer_t<decltype(c.data())>>(c.data(), c.size());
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

// 反復子の組から作る。Abseil の MakeConstSpan(first, last) に当たる。
// mozc は std::equal_range の戻り値（first と second）をそのまま渡す
// （prediction/zero_query_dict.h と rewriter/emoji_rewriter.cc）。
// 番地の組（上の形）と紛れないよう、両方が反復子で、かつ番地でない時だけ通す。
template <typename Iter>
constexpr auto make_const_span(Iter first, Iter last)
    -> span<const typename std::iterator_traits<Iter>::value_type> {
  using T = typename std::iterator_traits<Iter>::value_type;
  // 番地と数の組（make_const_span(ptr, n)）はここへ来ない：二つの引数の型が違うので
  // Iter を一つに定められず、上の (const T*, size_t) が受ける。
  return span<const T>(std::to_address(first),
                       static_cast<size_t>(std::distance(first, last)));
}

// 上の const 版。Abseil の MakeSpan(first, last) に当たる。
template <typename Iter>
constexpr auto make_span(Iter first, Iter last)
    -> span<typename std::iterator_traits<Iter>::value_type> {
  using T = typename std::iterator_traits<Iter>::value_type;
  return span<T>(std::to_address(first),
                 static_cast<size_t>(std::distance(first, last)));
}

// 範囲の先頭 n 個を見る。n が大きさを越えたら全体（丸める）。
//
// 注意：メンバーの span::first(n) は範囲外で止まる（Abseil と同じ）。
// ここの自由関数 first は丸める。どちらを使うかは呼ぶ側が選ぶ。
template <typename T, size_t N>
constexpr span<T, N> first(span<T, N> s, size_t n) noexcept {
  return s.first(n > s.size() ? s.size() : n);
}

// 範囲の末尾 n 個を見る。n が大きさを越えたら全体。
template <typename T, size_t N>
constexpr span<T, N> last(span<T, N> s, size_t n) noexcept {
  return s.last(n > s.size() ? s.size() : n);
}

// 後ろから n 個を落とした残り（std::span::drop_back と同じ意味）。
template <typename T, size_t N>
constexpr span<T, N> drop_back(span<T, N> s, size_t n) noexcept {
  return s.first(n > s.size() ? 0 : s.size() - n);
}

// 前から n 個を落とした残り（std::span::subspan の言い換え）。
template <typename T, size_t N>
constexpr span<T, N> drop_front(span<T, N> s, size_t n) noexcept {
  return s.subspan(n > s.size() ? s.size() : n);
}

}  // namespace nbase