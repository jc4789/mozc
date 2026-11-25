// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

/* proto2 の repeated field と map field を入れる容器。

   Mozc の呼ぶ側が使う形だけを持つ：Add / Get / Mutable / size / Clear / Reserve /
   SwapElements / DeleteSubrange / begin / end。protobuf の RepeatedField と同じ名前
   にしてあるのは、移植のときに呼ぶ側を書き換えないためで、実装は std::vector の上に
   置いた別物。反射も記述子も持たない。

   message の repeated は RepeatedPtrField（要素のアドレスが動かない）、数値と enum の
   repeated は RepeatedField（値を持つ）を使う。分けているのは、Mozc が
   `mutable_entries()->Add(std::move(entry))` のように要素へのポインタを保持するため。 */
#pragma once

#include <cstddef>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace nproto {

// 数値・enum・bool の repeated。値を持つ。
template <typename T>
class RepeatedField {
 public:
  using value_type = T;
  using iterator = typename std::vector<T>::iterator;
  using const_iterator = typename std::vector<T>::const_iterator;

  int size() const { return static_cast<int>(values_.size()); }
  bool empty() const { return values_.empty(); }
  void Clear() { values_.clear(); }
  void Reserve(int n) { values_.reserve(static_cast<size_t>(n < 0 ? 0 : n)); }

  const T& Get(int index) const { return values_[static_cast<size_t>(index)]; }
  T* Mutable(int index) { return &values_[static_cast<size_t>(index)]; }
  void Set(int index, const T& value) {
    values_[static_cast<size_t>(index)] = value;
  }
  const T& operator[](int index) const { return Get(index); }
  T& operator[](int index) { return values_[static_cast<size_t>(index)]; }

  // 追加した要素の参照を返す。protobuf の Add() は参照を返すので合わせてある。
  T& Add(const T& value) {
    values_.push_back(value);
    return values_.back();
  }
  T& Add() {
    values_.emplace_back();
    return values_.back();
  }
  void RemoveLast() { values_.pop_back(); }

  void SwapElements(int a, int b) {
    std::swap(values_[static_cast<size_t>(a)], values_[static_cast<size_t>(b)]);
  }
  void DeleteSubrange(int start, int count) {
    const auto first = values_.begin() + start;
    values_.erase(first, first + count);
  }

  iterator begin() { return values_.begin(); }
  iterator end() { return values_.end(); }
  const_iterator begin() const { return values_.begin(); }
  const_iterator end() const { return values_.end(); }
  const_iterator cbegin() const { return values_.cbegin(); }
  const_iterator cend() const { return values_.cend(); }

  const std::vector<T>& values() const { return values_; }
  std::vector<T>* mutable_values() { return &values_; }

 private:
  std::vector<T> values_;
};

// message の repeated。要素は heap に置き、アドレスを動かさない。
template <typename T>
class RepeatedPtrField {
 public:
  using value_type = T;

  // 範囲 for が T& を回るように、指す先を返す反復子を作る。
  template <typename Ptr, typename Ref>
  class Iterator {
   public:
    // 双方向にする：中身は vector の上を指で歩くだけなので、後ろへも歩ける。
    // 前向きだけにすると、mozc が使う std::reverse（nbase::c_reverse）が通らない。
    using iterator_category = std::bidirectional_iterator_tag;
    using value_type = T;
    using difference_type = std::ptrdiff_t;
    using pointer = Ptr;
    using reference = Ref;

    explicit Iterator(Ptr* p) : p_(p) {}
    Ref operator*() const { return **p_; }
    Ptr operator->() const { return p_->get(); }
    Iterator& operator++() {
      ++p_;
      return *this;
    }
    Iterator operator++(int) {
      Iterator copy = *this;
      ++p_;
      return copy;
    }
    Iterator& operator--() {
      --p_;
      return *this;
    }
    Iterator operator--(int) {
      Iterator copy = *this;
      --p_;
      return copy;
    }
    bool operator==(const Iterator& other) const { return p_ == other.p_; }
    bool operator!=(const Iterator& other) const { return p_ != other.p_; }

   private:
    Ptr* p_;
  };

  using iterator = Iterator<std::unique_ptr<T>, T&>;
  using const_iterator = Iterator<const std::unique_ptr<T>, const T&>;

  int size() const { return static_cast<int>(values_.size()); }
  bool empty() const { return values_.empty(); }
  void Clear() { values_.clear(); }
  void Reserve(int n) { values_.reserve(static_cast<size_t>(n < 0 ? 0 : n)); }

  const T& Get(int index) const { return *values_[static_cast<size_t>(index)]; }
  T* Mutable(int index) { return values_[static_cast<size_t>(index)].get(); }
  const T& operator[](int index) const { return Get(index); }
  T& operator[](int index) { return *values_[static_cast<size_t>(index)]; }

  // 追加した要素を返す。呼ぶ側が中身を埋める。
  T* Add() {
    values_.push_back(std::make_unique<T>());
    return values_.back().get();
  }
  T* Add(const T& value) {
    values_.push_back(std::make_unique<T>(value));
    return values_.back().get();
  }
  T* Add(T&& value) {
    values_.push_back(std::make_unique<T>(std::move(value)));
    return values_.back().get();
  }
  // 既にある要素を指す unique_ptr を移す。protobuf の AddAllocated に当たる。
  void AddAllocated(std::unique_ptr<T> value) { values_.push_back(std::move(value)); }

  void RemoveLast() { values_.pop_back(); }
  void SwapElements(int a, int b) {
    std::swap(values_[static_cast<size_t>(a)], values_[static_cast<size_t>(b)]);
  }
  void DeleteSubrange(int start, int count) {
    const auto first = values_.begin() + start;
    values_.erase(first, first + count);
  }

  iterator begin() { return iterator(values_.data()); }
  iterator end() { return iterator(values_.data() + values_.size()); }
  const_iterator begin() const { return const_iterator(values_.data()); }
  const_iterator end() const {
    return const_iterator(values_.data() + values_.size());
  }
  const_iterator cbegin() const { return begin(); }
  const_iterator cend() const { return end(); }

  // 中身を丸ごと差し替える。MergeFrom と CopyFrom が使う。
  void CopyFrom(const RepeatedPtrField& other) {
    values_.clear();
    values_.reserve(other.values_.size());
    for (const auto& value : other.values_) {
      values_.push_back(std::make_unique<T>(*value));
    }
  }
  void MergeFrom(const RepeatedPtrField& other) { CopyFrom(other); }

 private:
  std::vector<std::unique_ptr<T>> values_;
};

/* map field。proto2 の map は「key=1, value=2 の entry の repeated」として wire に出る。
   出力を決まった順にするため std::map（key の昇順）を使う。protobuf の map は順序を
   約束しないので、これは制約を強める側で、Mozc の使い方（find / try_emplace）は変わらない。 */
template <typename K, typename V>
class Map {
 public:
  using value_type = std::pair<const K, V>;
  using iterator = typename std::map<K, V>::iterator;
  using const_iterator = typename std::map<K, V>::const_iterator;

  int size() const { return static_cast<int>(values_.size()); }
  bool empty() const { return values_.empty(); }
  void Clear() { values_.clear(); }

  iterator begin() { return values_.begin(); }
  iterator end() { return values_.end(); }
  const_iterator begin() const { return values_.begin(); }
  const_iterator end() const { return values_.end(); }
  const_iterator cbegin() const { return values_.cbegin(); }
  const_iterator cend() const { return values_.cend(); }

  iterator find(const K& key) { return values_.find(key); }
  const_iterator find(const K& key) const { return values_.find(key); }
  bool contains(const K& key) const { return values_.find(key) != values_.end(); }
  size_t count(const K& key) const { return values_.count(key); }

  template <typename... Args>
  std::pair<iterator, bool> try_emplace(const K& key, Args&&... args) {
    return values_.try_emplace(key, std::forward<Args>(args)...);
  }
  V& operator[](const K& key) { return values_[key]; }
  const V& at(const K& key) const { return values_.at(key); }

  void erase(const K& key) { values_.erase(key); }
  void insert(const K& key, const V& value) { values_[key] = value; }

  const std::map<K, V>& values() const { return values_; }
  std::map<K, V>* mutable_values() { return &values_; }

 private:
  std::map<K, V> values_;
};

}  // namespace nproto