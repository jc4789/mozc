// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// 容器。Abseil の absl/container/*.h に当たる。
//
// この見出しが引き受けるのは五つ：
//  1. flat_hash_map / flat_hash_set … std::unordered_map / unordered_set の別名
//  2. btree_map / btree_set / btree_multimap … std::map / set / multimap の別名
//  3. fixed_array<T> / fixed_array<T, N> … 固定長で、大きさを後から決められる配列
//  4. inlined_vector<T, N> … 小さい時は中に持ち、大きくなったら外に確保する列
//  5. no_destructor<T> … 落とさない事を意図した入れ物（constinit で作れる）
//
// 決めた事：
//  - flat_hash_map と btree_map は、それぞれ std の物の別名にする。
//    Abseil の flat_hash_map は「全部を一つの列に持ち、走査が速い」物で、
//    std::unordered_map とは中身が違う（ノードを持つかどうか）。だから性能の性質は
//    同じにならない。mozc が flat_hash_map を選んでいる理由は「std::map より速い」だが、
//    std::unordered_map も同じ理由を満たす。順序を当てにしている所は無いか、
//    あるなら btree_map（std::map）へ直す。README に書いた。
//  - btree_map を std::map にするのは、順序を持つ連想配列が要る所だから。
//    Abseil の btree_map は B 木で、std::map は赤黒木。順序は同じ、性能の性質が違う。
//    mozc は順序（辞書順の走査）を当てにしているので、順序が同じなら意味は合う。
//  - fixed_array<T> は、大きさを指定して作ると「要素を初期化しない」（Abseil と同じ）。
//    但し T が自明でない型なら、ちゃんと作る。= {} で作れる形も要る
//    （mozc の converter/inner_segment.h が FixedArray<uint32_t,1> x = {}; と書く）。
//  - no_destructor<T> は、T の落とし手を呼ばない。constinit で作れる。
//    mozc は friend class absl::NoDestructor<X>; と書くので、friend で受けられる形にする。
#pragma once

#include <cstddef>
#include <initializer_list>
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "nbase/hash.h"

namespace nbase {

// ---------------------------------------------------------------------------
// 連想配列
// ---------------------------------------------------------------------------

// 既定の混ぜ方に nbase::hash を使う。std::hash は pair も tuple も string_view も
// 受けないが、Abseil の flat_hash_map はどれも受ける。mozc は pair を鍵にした物を
// 6 箇所で使っている（prediction/user_history_predictor.cc など）ので、既定を
// そのまま Abseil と同じ広さにする。std::hash で足りる型でも結果は同じでないが、
// 同じ組みの中で一致すればよい（nbase/hash.h の注記を見よ）。
// 同じ鍵を string_view でも引けるようにする（Abseil の flat_hash_map は、鍵が std::string の時
// string_view で find / contains できる。std::unordered_map は鍵の型がぴったり要る）。
//
// mozc はこの形を 6 箇所で使う（session/keymap.cc が NormalizeCommand() の戻り値で引く、など）。
// std::string と string_view の間の等値比較は両方向にあるので、混ぜ方と等値だけを
// 「透ける」物にすれば足りる。
namespace internal {

// std::string と string_view を同じ物として見る混ぜ方。
struct transparent_string_hash {
  using is_transparent = void;

  size_t operator()(std::string_view v) const {
    return nbase::hash<std::string_view>{}(v);
  }
  size_t operator()(const std::string& v) const {
    return nbase::hash<std::string_view>{}(v);
  }
  size_t operator()(const char* v) const {
    return nbase::hash<std::string_view>{}(std::string_view(v));
  }
};

struct transparent_string_equal {
  using is_transparent = void;

  template <typename A, typename B>
  bool operator()(const A& a, const B& b) const {
    return std::string_view(a) == std::string_view(b);
  }
};

// 鍵が std::string（または string_view）の時だけ、透ける混ぜ方と等値に差し替える。
template <typename Key>
struct flat_map_traits {
  using hash = nbase::hash<Key>;
  using equal = std::equal_to<Key>;
};
template <>
struct flat_map_traits<std::string> {
  using hash = transparent_string_hash;
  using equal = transparent_string_equal;
};
template <>
struct flat_map_traits<std::string_view> {
  using hash = transparent_string_hash;
  using equal = transparent_string_equal;
};

}  // namespace internal

// 鍵が std::string の時は、string_view で try_emplace できるようにする。
// Abseil の flat_hash_map はできる（base/android_util.cc が使う）。std::unordered_map
// の try_emplace は鍵の型その物を要るので、その一つの口だけを足した包みにする。
template <typename Key, typename Value,
          typename Hash = typename internal::flat_map_traits<Key>::hash,
          typename Equal = typename internal::flat_map_traits<Key>::equal,
          typename Allocator = std::allocator<std::pair<const Key, Value>>>
class flat_hash_map : public std::unordered_map<Key, Value, Hash, Equal, Allocator> {
  using Base = std::unordered_map<Key, Value, Hash, Equal, Allocator>;

 public:
  using Base::Base;
  using Base::try_emplace;

  // 鍵と成れる型（string_view など）で呼ぶ。std::map の try_emplace と同じ意味。
  template <typename K, typename... Args>
    requires(!std::is_same_v<std::decay_t<K>, Key> &&
             std::is_constructible_v<Key, K>)
  auto try_emplace(const K& key, Args&&... args) {
    auto it = this->find(key);
    if (it != this->end()) {
      return std::pair<typename Base::iterator, bool>(it, false);
    }
    return Base::try_emplace(Key(key), std::forward<Args>(args)...);
  }
};

// 要素が unique_ptr<T> の時は、生の T* でも消せるようにする。
//
// Abseil の flat_hash_set<unique_ptr<T>> は erase(T*) を持つ（集めた物を、
// 番地だけを頼りに外す）。std::unordered_set<unique_ptr<T>> は持たないので、
// その一つの口だけを足した包みにする（別の型にしない：他の口は std のまま）。
//
// mozc は composer/table.cc の DeleteEntry(const Entry*) でこれを使う。
template <typename Key,
          typename Hash = typename internal::flat_map_traits<Key>::hash,
          typename Equal = typename internal::flat_map_traits<Key>::equal,
          typename Allocator = std::allocator<Key>>
class flat_hash_set : public std::unordered_set<Key, Hash, Equal, Allocator> {
  using Base = std::unordered_set<Key, Hash, Equal, Allocator>;

 public:
  using Base::Base;
  using Base::erase;

  // unique_ptr<T> を持つ時だけ、生の T* で外せる。
  //
  // Abseil の flat_hash_set<unique_ptr<T>> は erase(T*) を持つ。番地で引ければ
  // 良いので、ここは素直に一つずつ見る（この使い方の集合は小さく、
  // composer/table.cc の DeleteEntry は組み立ての時にしか呼ばれない）。
  template <typename K = Key>
    requires requires(K& shared) { typename K::element_type; }
  size_t erase(const typename K::element_type* raw) {
    if (raw == nullptr) return 0;
    for (auto it = this->begin(); it != this->end(); ++it) {
      if (it->get() == raw) {
        this->erase(it);
        return 1;
      }
    }
    return 0;
  }
};


// btree_set も同じ理由で、鍵が std::string の時は string_view で引けるようにする
// （composer/char_chunk.cc が result->find(key) を string_view で呼ぶ）。
namespace internal {
struct transparent_string_less {
  using is_transparent = void;
  template <typename A, typename B>
  bool operator()(const A& a, const B& b) const {
    return std::string_view(a) < std::string_view(b);
  }
};
template <typename Key>
struct btree_set_traits {
  using compare = std::less<Key>;
};
template <>
struct btree_set_traits<std::string> {
  using compare = transparent_string_less;
};
}  // namespace internal

template <typename Key,
          typename Compare = typename internal::btree_set_traits<Key>::compare,
          typename Allocator = std::allocator<Key>>
using btree_set = std::set<Key, Compare, Allocator>;

// btree_map も、鍵が std::string の時は string_view で引けるようにする
// （Abseil の btree_map はできる。mozc は (*table)[label] を string_view で書く）。
//
// std::map の operator[] は鍵の型その物を要る。透ける比較（is_transparent）を
// 入れても operator[] は鍵の型を要るままなので、std::string を受ける控えを足した
// 包みにする。他の口は std::map のまま。
namespace internal {
template <typename Key>
struct btree_map_traits {
  using compare = std::less<Key>;
};
template <>
struct btree_map_traits<std::string> {
  using compare = transparent_string_less;
};
}  // namespace internal

template <typename Key, typename Value,
          typename Compare = typename internal::btree_map_traits<Key>::compare,
          typename Allocator = std::allocator<std::pair<const Key, Value>>>
class btree_map : public std::map<Key, Value, Compare, Allocator> {
  using Base = std::map<Key, Value, Compare, Allocator>;

 public:
  using Base::Base;
  using Base::operator[];

  // 鍵と成れる型（string_view など）で引く。見つからなければ作る（std::map と同じ）。
  template <typename K>
    requires(!std::is_same_v<std::decay_t<K>, Key> &&
             std::is_constructible_v<Key, K>)
  Value& operator[](const K& key) {
    auto it = this->find(key);
    if (it == this->end()) {
      it = this->emplace(Key(key), Value()).first;
    }
    return it->second;
  }
};


template <typename Key, typename Value, typename Compare = std::less<Key>,
          typename Allocator = std::allocator<std::pair<const Key, Value>>>
using btree_multimap = std::multimap<Key, Value, Compare, Allocator>;

template <typename Key, typename Compare = std::less<Key>,
          typename Allocator = std::allocator<Key>>
using btree_multiset = std::multiset<Key, Compare, Allocator>;

// ---------------------------------------------------------------------------
// fixed_array
// ---------------------------------------------------------------------------
// 大きさを後から決められる配列。Abseil の absl::FixedArray に当たる。
//
// 使い方：
//   fixed_array<char> buf(bufsize);        // 大きさ bufsize
//   fixed_array<uint32_t, 1> x = {};       // 大きさ 0（N は「中に持つ」の目安）
//   fixed_array<T> a(first, last);         // 範囲の写し
//
// N は「中に N 個までなら外に確保しない」の意味で、大きさではない。
// Abseil もそうで、fixed_array<uint32_t,1> x = {}; の大きさは 0 になる。
// nbase では N を受け取るが、中に持つ事はしない（std::vector に任せる）。
// 性能の性質（小さい時に確保しない）は失われる。README に書いた。
//
// 決めた事：
//  - 大きさを指定して作った時、T が自明な型なら初期化しない（Abseil と同じ）。
//    new T[n] の既定初期化がその意味になる（自明な型は何も書かない）。
//    T が自明でない型なら、ちゃんと既定で作る。
//  - = {} は空の初期化子リストとして受ける（大きさ 0）。
//  - 代入は無い（大きさが変わらないのが約束。Abseil も delete している）。

// Abseil の kFixedArrayUseDefault に当たる物。N を省いた時の印。
inline constexpr size_t k_fixed_array_use_default = static_cast<size_t>(-1);

template <typename T, size_t N = k_fixed_array_use_default>
class fixed_array {
 public:
  using value_type = T;
  using size_type = size_t;
  using iterator = T*;
  using const_iterator = const T*;

  // 中に持つ目安の個数。Abseil は 15 * sizeof(void*) バイト分を目安にする。
  static constexpr size_type inline_elements =
      (N == k_fixed_array_use_default ? (15 * sizeof(void*)) / sizeof(T) : N);

  // 空。
  fixed_array() = default;

  // 大きさ n。自明な型は初期化しない。
  explicit fixed_array(size_type n) { allocate(n); }

  // n 個の val で埋める。
  fixed_array(size_type n, const T& val) : size_(n) {
    storage_ = std::make_unique<T[]>(n);
    for (size_type i = 0; i < n; ++i) storage_[i] = val;
  }

  // 範囲から。
  template <typename InputIt>
  fixed_array(InputIt first, InputIt last) {
    const size_type n = static_cast<size_type>(std::distance(first, last));
    size_ = n;
    storage_ = std::make_unique<T[]>(n);
    size_type i = 0;
    for (auto it = first; it != last; ++it) storage_[i++] = *it;
  }

  // 初期化子リストから。= {} は空のリストとしてここへ来る（大きさ 0）。
  fixed_array(std::initializer_list<T> list) {
    size_ = list.size();
    storage_ = std::make_unique<T[]>(size_);
    size_type i = 0;
    for (const T& v : list) storage_[i++] = v;
  }

  fixed_array(const fixed_array& other) {
    size_ = other.size_;
    storage_ = std::make_unique<T[]>(size_);
    for (size_type i = 0; i < size_; ++i) storage_[i] = other.storage_[i];
  }
  fixed_array(fixed_array&& other) noexcept
      : storage_(std::move(other.storage_)), size_(other.size_) {
    other.size_ = 0;
  }

  // 大きさが変わらないのが約束なので、代入は無い（Abseil と同じ）。
  fixed_array& operator=(const fixed_array&) = delete;
  fixed_array& operator=(fixed_array&&) = delete;

  size_type size() const { return size_; }
  bool empty() const { return size_ == 0; }

  T& operator[](size_type i) { return storage_[i]; }
  const T& operator[](size_type i) const { return storage_[i]; }

  T* data() { return storage_.get(); }
  const T* data() const { return storage_.get(); }

  iterator begin() { return storage_.get(); }
  iterator end() { return storage_.get() + size_; }
  const_iterator begin() const { return storage_.get(); }
  const_iterator end() const { return storage_.get() + size_; }
  const_iterator cbegin() const { return begin(); }
  const_iterator cend() const { return end(); }

  T& front() { return storage_[0]; }
  const T& front() const { return storage_[0]; }
  T& back() { return storage_[size_ - 1]; }
  const T& back() const { return storage_[size_ - 1]; }

 private:
  void allocate(size_type n) {
    size_ = n;
    if (n == 0) return;
    // new T[n] は自明な型を初期化しない（Abseil の「自明な型は初期化しない」と同じ）。
    // 自明でない型なら、ちゃんと既定で作る。
    storage_ = std::make_unique<T[]>(n);
  }

  std::unique_ptr<T[]> storage_;
  size_type size_ = 0;
};

// ---------------------------------------------------------------------------
// inlined_vector
// ---------------------------------------------------------------------------
// 小さい内は中に持ち、大きくなったら外に確保する列。Abseil の absl::InlinedVector。
//
// 中身は std::vector。N は「中に持つ」の意味を成さないが、名前とインタフェースを
// 合わせる為に受ける。性能の性質（小さい時に確保しない）は失われる。README に書いた。

template <typename T, size_t N = 0, typename Allocator = std::allocator<T>>
using inlined_vector = std::vector<T, Allocator>;

// ---------------------------------------------------------------------------
// no_destructor
// ---------------------------------------------------------------------------
// 落とさない事を意図した入れ物。Abseil の absl::NoDestructor に当たる。
//
// 用途：関数の中の静的変数で、プロセスの終わりに落とすと不都合な物
// （他の静的変数から使われている、落とす順序が分からない、など）。
//
// 決めた事：
//  - T の落とし手を呼ばない（それがこの型の存在理由）。
//  - constinit で作れる（静的に初期化できる）。
//  - T が集成体なら = {} や {{...}} で作れる。
//  - friend class nbase::no_destructor<T>; と書いて friend で受けられる。
//    mozc の config/character_form_manager.h がこの形で書いている。
//
// 中身は union で持つ。こうすると T の落とし手を呼ばずに済み、constinit でも作れる。

template <typename T>
class no_destructor {
  // T を置く入れ物。落とし手を呼ばない事だけが要点。
  //
  // 既定では T をちゃんと作る。何もしないと中身が不定になる
  // （特に T が自明でない型の時）。
  union storage_type {
    // T を既定で作る為の印。
      struct constructed_tag {};
    constexpr explicit storage_type(constructed_tag) : value_() {}
    // 引数から作る。
    template <typename... Args>
    constexpr explicit storage_type(Args&&... args)
        : value_(std::forward<Args>(args)...) {}

    // 落とし手は空。これがこの型の要点で、T の落とし手を呼ばない。
    // 明示しないと、T が自明でない落とし手を持つ時に union の落とし手が消える。
    ~storage_type() {}

    T* ptr() { return &value_; }
    const T* ptr() const { return &value_; }

    T value_;
  };

 public:
  using value_type = T;

  // 既定で作る。T をちゃんと既定で作る。
  constexpr no_destructor() : storage_(typename storage_type::constructed_tag{}) {}

  // 引数から作る。no_destructor<X> h(std::in_place, a, b);
  template <typename... Args>
  constexpr explicit no_destructor(std::in_place_t, Args&&... args)
      : storage_(std::forward<Args>(args)...) {}

  // 値から作る。no_destructor<X> h(x); の形。
  template <typename U>
    requires(std::is_constructible_v<T, U&&>)
  constexpr no_destructor(U&& value)  // NOLINT: 意図した暗黙変換
      : storage_(std::forward<U>(value)) {}

  // 波括弧の並びから作る。mozc は
  //   static const nbase::no_destructor<nbase::flat_hash_set<std::pair<...>>>
  //       kExceptions({{...}, {...}});
  // のように、入れ物の初期化子リストを直接渡す（rewriter/number_compound_util.cc）。
  // 上の U&& では、波括弧が型を持たないので template の引数を定められない。
  // T が value_type を持つ入れ物の時だけ通す（持たない T でこの控えが選ばれないように）。
  template <typename U = T>
    requires requires { typename U::value_type; }
  constexpr no_destructor(std::initializer_list<typename U::value_type> init)
      : storage_(init) {}

  // 引数をそのまま T の組み立てへ渡す形。
  //   static const nbase::no_destructor<ComposerData> kComposerData(a, b, c, ...);
  // mozc はこの形で書く（composer/composer.cc）。U&& の控えでは引数が複数の時に
  // 成り立たないので、こちらが要る。
  template <typename... Args>
    requires(sizeof...(Args) > 1 && std::is_constructible_v<T, Args...>)
  constexpr no_destructor(Args&&... args)
      : storage_(std::forward<Args>(args)...) {}

  no_destructor(const no_destructor&) = delete;
  no_destructor& operator=(const no_destructor&) = delete;

  T* get() { return storage_.ptr(); }
  const T* get() const { return storage_.ptr(); }

  T& operator*() { return *get(); }
  const T& operator*() const { return *get(); }
  T* operator->() { return get(); }
  const T* operator->() const { return get(); }

 private:
  storage_type storage_;
};

}  // namespace nbase
