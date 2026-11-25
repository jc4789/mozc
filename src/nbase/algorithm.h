// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// std::algorithms を範囲で呼ぶ為の薄い包み。Abseil の absl/algorithm/container.h に当たる。
//
// ここに置く物は、どれも一行で std:: の同じ名前へ渡すだけ。中身を持たない。
// そうする理由：mozc の absl::c_* を機械的に置き換えられるようにする為と、
// 範囲を受ける呼び方（c_sort(v), c_contains(v, x)）を、反復子の組を書かずに済ませる為。
//
// 名前は c_ の接頭辞を保つ。mozc の書き換えが機械的になり、std:: の名前と衝突しない。
//
// Abseil との違い：Abseil の absl::c_* は一部のアルゴリズムで「範囲の版」と
// 「反復子の版」の両方を持つが、nbase は範囲を受ける版だけを置く。
// mozc は範囲でしか呼ばないので足りる。反復子で呼びたい所は std:: を直接使う。
#pragma once

#include <algorithm>
#include <functional>
#include <iterator>
#include <numeric>
#include <type_traits>
#include <utility>

namespace nbase {

// 探す。
template <typename Range, typename T>
constexpr auto c_find(Range&& r, const T& value) {
  return std::find(std::begin(r), std::end(r), value);
}
template <typename Range, typename Pred>
constexpr auto c_find_if(Range&& r, Pred pred) {
  return std::find_if(std::begin(r), std::end(r), pred);
}
template <typename Range, typename Pred>
constexpr auto c_find_if_not(Range&& r, Pred pred) {
  return std::find_if_not(std::begin(r), std::end(r), pred);
}
template <typename Range, typename T>
constexpr bool c_contains(Range&& r, const T& value) {
  // std::find の結果を end と比べる。std::ranges::contains は C++23 だが、
  // 範囲の型が揃っていない所（生の配列と vector の混在）でも通るようにこちらを使う。
  return std::find(std::begin(r), std::end(r), value) != std::end(r);
}
template <typename Range, typename Pred>
constexpr bool c_any_of(Range&& r, Pred pred) {
  return std::any_of(std::begin(r), std::end(r), pred);
}
template <typename Range, typename Pred>
constexpr bool c_all_of(Range&& r, Pred pred) {
  return std::all_of(std::begin(r), std::end(r), pred);
}
template <typename Range, typename Pred>
constexpr bool c_none_of(Range&& r, Pred pred) {
  return std::none_of(std::begin(r), std::end(r), pred);
}
template <typename Range, typename T>
constexpr auto c_count(Range&& r, const T& value) {
  return std::count(std::begin(r), std::end(r), value);
}
template <typename Range, typename Pred>
constexpr auto c_count_if(Range&& r, Pred pred) {
  return std::count_if(std::begin(r), std::end(r), pred);
}
template <typename Range, typename T>
constexpr bool c_equal(Range&& r, const T& other) {
  return std::equal(std::begin(r), std::end(r), std::begin(other), std::end(other));
}
template <typename Range, typename Pred>
constexpr bool c_equal(Range&& r, Range&& other, Pred pred) {
  return std::equal(std::begin(r), std::end(r), std::begin(other), std::end(other), pred);
}

// 並べる。
template <typename Range>
constexpr void c_sort(Range&& r) {
  std::sort(std::begin(r), std::end(r));
}
template <typename Range, typename Compare>
constexpr void c_sort(Range&& r, Compare comp) {
  std::sort(std::begin(r), std::end(r), comp);
}
template <typename Range>
constexpr void c_stable_sort(Range&& r) {
  std::stable_sort(std::begin(r), std::end(r));
}
template <typename Range, typename Compare>
constexpr void c_stable_sort(Range&& r, Compare comp) {
  std::stable_sort(std::begin(r), std::end(r), comp);
}
template <typename Range>
constexpr void c_reverse(Range&& r) {
  std::reverse(std::begin(r), std::end(r));
}
template <typename Range>
constexpr auto c_unique(Range&& r) {
  return std::unique(std::begin(r), std::end(r));
}
template <typename Range, typename Pred>
constexpr auto c_unique(Range&& r, Pred pred) {
  return std::unique(std::begin(r), std::end(r), pred);
}

// 詰める・写す。
template <typename Range, typename T>
constexpr void c_fill(Range&& r, const T& value) {
  std::fill(std::begin(r), std::end(r), value);
}
template <typename Range, typename Generator>
constexpr void c_generate(Range&& r, Generator gen) {
  std::generate(std::begin(r), std::end(r), gen);
}
template <typename Range, typename OutputIt>
constexpr auto c_copy(Range&& r, OutputIt out) {
  return std::copy(std::begin(r), std::end(r), out);
}
template <typename Range, typename OutputIt>
constexpr auto c_copy_n(Range&& r, size_t n, OutputIt out) {
  // Abseil の c_copy_n は範囲と個数を受ける（std::copy_n は反復子と個数）。
  return std::copy_n(std::begin(r), n, out);
}
template <typename Range, typename OutputIt>
constexpr auto c_move(Range&& r, OutputIt out) {
  return std::move(std::begin(r), std::end(r), out);
}
template <typename Range, typename OutputIt, typename Pred>
constexpr auto c_remove_if(Range&& r, OutputIt out, Pred pred) {
  return std::remove_if(std::begin(r), std::end(r), out, pred);
}
template <typename Range, typename OutputIt, typename UnaryOp>
constexpr auto c_transform(Range&& r, OutputIt out, UnaryOp op) {
  return std::transform(std::begin(r), std::end(r), out, op);
}
template <typename Range, typename Range2, typename OutputIt, typename BinaryOp>
constexpr auto c_transform(Range&& r, Range2&& r2, OutputIt out, BinaryOp op) {
  return std::transform(std::begin(r), std::end(r), std::begin(r2), out, op);
}
template <typename Range, typename Init, typename BinaryOp>
constexpr auto c_accumulate(Range&& r, Init init, BinaryOp op) {
  return std::accumulate(std::begin(r), std::end(r), init, op);
}
template <typename Range, typename Init>
constexpr auto c_accumulate(Range&& r, Init init) {
  return std::accumulate(std::begin(r), std::end(r), init);
}
template <typename Range, typename Func>
constexpr void c_for_each(Range&& r, Func f) {
  std::for_each(std::begin(r), std::end(r), f);
}

// 端を探す。
template <typename Range, typename T>
constexpr auto c_lower_bound(Range&& r, const T& value) {
  return std::lower_bound(std::begin(r), std::end(r), value);
}
template <typename Range, typename T, typename Compare>
constexpr auto c_lower_bound(Range&& r, const T& value, Compare comp) {
  return std::lower_bound(std::begin(r), std::end(r), value, comp);
}
template <typename Range, typename T>
constexpr auto c_upper_bound(Range&& r, const T& value) {
  return std::upper_bound(std::begin(r), std::end(r), value);
}
template <typename Range, typename T, typename Compare>
constexpr auto c_upper_bound(Range&& r, const T& value, Compare comp) {
  return std::upper_bound(std::begin(r), std::end(r), value, comp);
}
template <typename Range, typename T>
constexpr bool c_binary_search(Range&& r, const T& value) {
  return std::binary_search(std::begin(r), std::end(r), value);
}
template <typename Range, typename T, typename Compare>
constexpr bool c_binary_search(Range&& r, const T& value, Compare comp) {
  return std::binary_search(std::begin(r), std::end(r), value, comp);
}
template <typename Range, typename Pred>
constexpr auto c_partition_point(Range&& r, Pred pred) {
  return std::partition_point(std::begin(r), std::end(r), pred);
}
template <typename Range, typename Compare>
constexpr auto c_min_element(Range&& r, Compare comp) {
  return std::min_element(std::begin(r), std::end(r), comp);
}
template <typename Range>
constexpr auto c_min_element(Range&& r) {
  return std::min_element(std::begin(r), std::end(r));
}
template <typename Range, typename Compare>
constexpr auto c_max_element(Range&& r, Compare comp) {
  return std::max_element(std::begin(r), std::end(r), comp);
}
template <typename Range>
constexpr auto c_max_element(Range&& r) {
  return std::max_element(std::begin(r), std::end(r));
}
template <typename Range>
constexpr auto c_minmax_element(Range&& r) {
  return std::minmax_element(std::begin(r), std::end(r));
}
template <typename Range, typename Compare>
constexpr auto c_minmax_element(Range&& r, Compare comp) {
  return std::minmax_element(std::begin(r), std::end(r), comp);
}

// 集合。
// 二つの範囲の型が違ってもよいように、別々の型の引数で受ける
// （rewriter/environmental_filter_rewriter.cc が const と非 const の同じ型を渡す）。
template <typename RangeA, typename RangeB, typename OutputIt>
constexpr auto c_set_intersection(RangeA&& a, RangeB&& b, OutputIt out) {
  return std::set_intersection(std::begin(a), std::end(a), std::begin(b), std::end(b), out);
}
// 二つの範囲の型が違ってもよいように、別々の型の引数で受ける
// （rewriter/environmental_filter_rewriter.cc が const と非 const の同じ型を渡す）。
template <typename RangeA, typename RangeB, typename OutputIt>
constexpr auto c_set_union(RangeA&& a, RangeB&& b, OutputIt out) {
  return std::set_union(std::begin(a), std::end(a), std::begin(b), std::end(b), out);
}
// 二つの範囲の型が違ってもよいように、別々の型の引数で受ける
// （rewriter/environmental_filter_rewriter.cc が const と非 const の同じ型を渡す）。
template <typename RangeA, typename RangeB, typename OutputIt>
constexpr auto c_set_difference(RangeA&& a, RangeB&& b, OutputIt out) {
  return std::set_difference(std::begin(a), std::end(a), std::begin(b), std::end(b), out);
}

// 山（heap）。mozc は予測の候補を全部並べずに山を作るのに使う。
template <typename Range, typename Compare>
constexpr void c_make_heap(Range&& r, Compare comp) {
  std::make_heap(std::begin(r), std::end(r), comp);
}
template <typename Range>
constexpr void c_make_heap(Range&& r) {
  std::make_heap(std::begin(r), std::end(r));
}
template <typename Range, typename Compare>
constexpr void c_push_heap(Range&& r, Compare comp) {
  std::push_heap(std::begin(r), std::end(r), comp);
}
template <typename Range, typename Compare>
constexpr void c_pop_heap(Range&& r, Compare comp) {
  std::pop_heap(std::begin(r), std::end(r), comp);
}
template <typename Range>
constexpr void c_sort_heap(Range&& r) {
  std::sort_heap(std::begin(r), std::end(r));
}
template <typename Range, typename Compare>
constexpr void c_sort_heap(Range&& r, Compare comp) {
  std::sort_heap(std::begin(r), std::end(r), comp);
}

}  // namespace nbase
