// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// 文字列の指紋（CityHash64）。mozc の base/hash.h が使っていた物の置き換え。
//
// ここが bit 単位で Abseil と同じでなければならない理由：mozc はこの値で
// ・試験の期待値（hash_test.cc に固定の数値が書いてある）
// ・ユーザー辞書と on-disk の指紋
// を比べる。一 bit でも違うと、既にある辞書が全部「別の物」になる。
// だから算法は移植ではなく、Abseil の hash/internal/city.cc と同じ手順をそのまま写した。
// 手順を「整理」してはいけない。丸めの順も、回転の数も、定数も、上と同じにしておく。
//
// Abseil との違い：ここに置くのは CityHash64（と seed 付き）だけ。
// absl::Hash<T> や absl::HashOf は置かない。理由：absl::Hash は Abseil の版ごとに
// 種が変わる一時的な物で、値を保存する用途を想定していない（Abseil 自身がそう書いている）。
// mozc が absl::HashOf を使っている所は、std::hash か、この city_hash64 へ置き換える。
// 値が同じになる事は約束しない。README に書いた。
#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <tuple>
#include <vector>
#include <type_traits>
#include <string_view>
#include <utility>

namespace nbase {

namespace internal {

// CityHash の定数。変えてはいけない。
inline constexpr uint64_t k_city_k0 = 0xc3a5c85c97cb3127ULL;
inline constexpr uint64_t k_city_k1 = 0xb492b66fbe98f273ULL;
inline constexpr uint64_t k_city_k2 = 0x9ae16a3b2f90404fULL;

inline uint64_t city_shift_mix(uint64_t val) { return val ^ (val >> 47); }

// 右回転。std::rotr は C++20 にあるが、符号無しの型だけで使うので自前で書く。
inline uint64_t city_rotr(uint64_t val, int shift) {
  return shift == 0 ? val : ((val >> shift) | (val << (64 - shift)));
}

// 64 bit の byte の並びを読む。CityHash は little-endian の前提で書かれている。
// Nocturne の的は x86-64 だけなので、そのまま読んでよい。
// （Abseil は Fetch64 を memcpy で書いている。alignment の違う所から読む為。）
inline uint64_t city_fetch64(const char* p) {
  uint64_t v;
  std::memcpy(&v, p, sizeof(v));
  return v;
}
inline uint32_t city_fetch32(const char* p) {
  uint32_t v;
  std::memcpy(&v, p, sizeof(v));
  return v;
}

// Murmur 風の 16 byte の混ぜ。
inline uint64_t city_hash_len_16(uint64_t u, uint64_t v, uint64_t mul) {
  uint64_t a = (u ^ v) * mul;
  a ^= (a >> 47);
  uint64_t b = (v ^ a) * mul;
  b ^= (b >> 47);
  b *= mul;
  return b;
}
inline uint64_t city_hash_len_16(uint64_t u, uint64_t v) {
  return city_hash_len_16(u, v, 0x9ddfea08eb382d69ULL);
}

inline uint64_t city_hash_len_0_to_16(const char* s, size_t len) {
  if (len >= 8) {
    const uint64_t mul = k_city_k2 + len * 2;
    const uint64_t a = city_fetch64(s) + k_city_k2;
    const uint64_t b = city_fetch64(s + len - 8);
    const uint64_t c = city_rotr(b, 37) * mul + a;
    const uint64_t d = (city_rotr(a, 25) + b) * mul;
    return city_hash_len_16(c, d, mul);
  }
  if (len >= 4) {
    const uint64_t mul = k_city_k2 + len * 2;
    const uint64_t a = city_fetch32(s);
    return city_hash_len_16(len + (a << 3), city_fetch32(s + len - 4), mul);
  }
  if (len > 0) {
    const uint8_t a = static_cast<uint8_t>(s[0]);
    const uint8_t b = static_cast<uint8_t>(s[len >> 1]);
    const uint8_t c = static_cast<uint8_t>(s[len - 1]);
    const uint32_t y = static_cast<uint32_t>(a) + (static_cast<uint32_t>(b) << 8);
    const uint32_t z = static_cast<uint32_t>(len) + (static_cast<uint32_t>(c) << 2);
    return city_shift_mix(y * k_city_k2 ^ z * k_city_k0) * k_city_k2;
  }
  return k_city_k2;
}

inline uint64_t city_hash_len_17_to_32(const char* s, size_t len) {
  const uint64_t mul = k_city_k2 + len * 2;
  const uint64_t a = city_fetch64(s) * k_city_k1;
  const uint64_t b = city_fetch64(s + 8);
  const uint64_t c = city_fetch64(s + len - 8) * mul;
  const uint64_t d = city_fetch64(s + len - 16) * k_city_k2;
  return city_hash_len_16(city_rotr(a + b, 43) + city_rotr(c, 30) + d,
                          a + city_rotr(b + k_city_k2, 18) + c, mul);
}

// 32 byte の種。a と b は呼ぶ側が「でたらめに見える」値を入れる。
inline std::pair<uint64_t, uint64_t> city_weak_hash_len_32_with_seeds(uint64_t w,
                                                                     uint64_t x,
                                                                     uint64_t y,
                                                                     uint64_t z,
                                                                     uint64_t a,
                                                                     uint64_t b) {
  a += w;
  b = city_rotr(b + a + z, 21);
  const uint64_t c = a;
  a += x;
  a += y;
  b += city_rotr(a, 44);
  return std::make_pair(a + z, b + c);
}

inline std::pair<uint64_t, uint64_t> city_weak_hash_len_32_with_seeds(const char* s,
                                                                     uint64_t a,
                                                                     uint64_t b) {
  return city_weak_hash_len_32_with_seeds(city_fetch64(s), city_fetch64(s + 8),
                                          city_fetch64(s + 16), city_fetch64(s + 24),
                                          a, b);
}

inline uint64_t city_hash_len_33_to_64(const char* s, size_t len) {
  const uint64_t mul = k_city_k2 + len * 2;
  uint64_t a = city_fetch64(s) * k_city_k2;
  uint64_t b = city_fetch64(s + 8);
  const uint64_t c = city_fetch64(s + len - 24);
  const uint64_t d = city_fetch64(s + len - 32);
  const uint64_t e = city_fetch64(s + 16) * k_city_k2;
  const uint64_t f = city_fetch64(s + 24) * 9;
  const uint64_t g = city_fetch64(s + len - 8);
  const uint64_t h = city_fetch64(s + len - 16) * mul;
  const uint64_t u = city_rotr(a + g, 43) + (city_rotr(b, 30) + c) * 9;
  const uint64_t v = ((a + g) ^ d) + f + 1;
  const uint64_t w = std::byteswap((u + v) * mul) + h;
  const uint64_t x = city_rotr(e + f, 42) + c;
  const uint64_t y = (std::byteswap((v + w) * mul) + g) * mul;
  const uint64_t z = e + f + c;
  a = std::byteswap((x + z) * mul + y) + b;
  b = city_shift_mix((z + a) * mul + d + h) * mul;
  return b + x;
}

}  // namespace internal

// 文字列の CityHash64。Abseil の hash_internal::CityHash64 と同じ値になる。
inline uint64_t city_hash64(const char* data, size_t len) {
  if (len <= 32) {
    if (len <= 16) return internal::city_hash_len_0_to_16(data, len);
    return internal::city_hash_len_17_to_32(data, len);
  }
  if (len <= 64) return internal::city_hash_len_33_to_64(data, len);

  // 64 byte を越える時は、先ず末尾を混ぜ、それから 64 byte ずつ前へ進む。
  // v, w, x, y, z の 5 つの状態を保つ。
  uint64_t x = internal::city_fetch64(data + len - 40);
  uint64_t y = internal::city_fetch64(data + len - 16) +
               internal::city_fetch64(data + len - 56);
  uint64_t z = internal::city_hash_len_16(internal::city_fetch64(data + len - 48) + len,
                                          internal::city_fetch64(data + len - 24));
  std::pair<uint64_t, uint64_t> v =
      internal::city_weak_hash_len_32_with_seeds(data + len - 64, len, z);
  std::pair<uint64_t, uint64_t> w = internal::city_weak_hash_len_32_with_seeds(
      data + len - 32, y + internal::k_city_k1, x);
  x = x * internal::k_city_k1 + internal::city_fetch64(data);

  // 64 の倍数まで縮めて、64 byte ずつ回す。
  len = (len - 1) & ~static_cast<size_t>(63);
  do {
    x = internal::city_rotr(x + y + v.first + internal::city_fetch64(data + 8), 37) *
        internal::k_city_k1;
    y = internal::city_rotr(y + v.second + internal::city_fetch64(data + 48), 42) *
        internal::k_city_k1;
    x ^= w.second;
    y += v.first + internal::city_fetch64(data + 40);
    z = internal::city_rotr(z + w.first, 33) * internal::k_city_k1;
    v = internal::city_weak_hash_len_32_with_seeds(data, v.second * internal::k_city_k1,
                                                   x + w.first);
    w = internal::city_weak_hash_len_32_with_seeds(
        data + 32, z + w.second, y + internal::city_fetch64(data + 16));
    std::swap(z, x);
    data += 64;
    len -= 64;
  } while (len != 0);
  return internal::city_hash_len_16(
      internal::city_hash_len_16(v.first, w.first) +
          internal::city_shift_mix(y) * internal::k_city_k1 + z,
      internal::city_hash_len_16(v.second, w.second) + x);
}

// seed 付き。mozc の base/hash.h の CityHash64WithSeed に当たる。
inline uint64_t city_hash64_with_seed(const char* data, size_t len, uint64_t seed) {
  return internal::city_hash_len_16(city_hash64(data, len) - internal::k_city_k2, seed);
}

// 二つの seed で混ぜる。Abseil の CityHash64WithSeeds と同じ。
inline uint64_t city_hash64_with_seeds(const char* data, size_t len, uint64_t seed0,
                                       uint64_t seed1) {
  return internal::city_hash_len_16(city_hash64(data, len) - seed0, seed1);
}

inline uint64_t city_hash64(std::string_view s) {
  return city_hash64(s.data(), s.size());
}
inline uint64_t city_hash64_with_seed(std::string_view s, uint64_t seed) {
  return city_hash64_with_seed(s.data(), s.size(), seed);
}

// mozc の base/hash.h の CityFingerprint / CityFingerprintWithSeed に当たる。
// 名前は mozc 側の呼び方をそのまま受ける為に用意した物で、中身は上の二つと同じ。
inline uint64_t city_fingerprint(std::string_view s) { return city_hash64(s); }
inline uint64_t city_fingerprint_with_seed(std::string_view s, uint64_t seed) {
  return city_hash64_with_seed(s, seed);
}


// mozc の base/hash.h は hash_internal::CityHash64 の綴りで呼ぶ（上流がそう書いていた）。
// nbase ではその綴りを受ける名前空間を置いて、呼ぶ側の一行を変えずに済ませる。中身は同じ関数。
namespace hash_internal {
inline uint64_t CityHash64(const char* data, size_t len) { return city_hash64(data, len); }
inline uint64_t CityHash64(const char* data) { return city_hash64(data, std::strlen(data)); }
inline uint64_t CityHash64(std::string_view s) { return city_hash64(s.data(), s.size()); }
inline uint64_t CityHash64WithSeed(const char* data, size_t len, uint64_t seed) {
  return city_hash64_with_seed(data, len, seed);
}
inline uint64_t CityHash64WithSeed(std::string_view s, uint64_t seed) {
  return city_hash64_with_seed(s.data(), s.size(), seed);
}
}  // namespace hash_internal

// ---------------------------------------------------------------------------
// hash<T> / hash_of
// ---------------------------------------------------------------------------
// Abseil の absl::Hash<T> と absl::HashOf に当たる物。
//
// ここに置く理由：mozc は連想配列の鍵に std::pair や std::string_view の対を使い、
// hash_of(a, b) で数を混ぜる（6 箇所）。std::hash は pair も tuple も受けないので、
// それらを鍵にした unordered_map が組めない。Abseil の flat_hash_map は既定で
// pair も tuple も混ぜられるので、mozc の source はその前提で書かれている。
//
// **値は Abseil と一致しない**（README の 26 番と同じ理由：Abseil の Hash は版ごとに
// 種が変わる一時的な物で、値を保存する用途を想定していない）。ここで作る値は
// 同じ組みの中でのみ一致すればよい。保存する指紋には city_hash64 を使う事。
//
// 算法は FNV-1a を 64 bit で回す物にした。理由：実装が短く、byte の並びをそのまま混ぜられ、
// 種を一つ持つだけで足りる。Abseil のような型ごとの混ぜ方の作り込みはしない。
namespace internal {

inline constexpr uint64_t k_hash_seed = 0xcbf29ce484222325ULL;
inline constexpr uint64_t k_hash_prime = 0x100000001b3ULL;

// 64 bit の値一つを混ぜる。種と値を交互に掛けて回す。
// 値そのものをそのまま掛けると、0 を混ぜた時に種が 0 になるので、終端の印を足してから混ぜる。
inline uint64_t hash_mix(uint64_t seed, uint64_t value) {
  seed ^= value + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2);
  seed *= k_hash_prime;
  return seed;
}

// バイトの並びを混ぜる。長さも混ぜる（長さが違えば値も違う）。
inline uint64_t hash_bytes(uint64_t seed, const void* data, size_t size) {
  const unsigned char* p = static_cast<const unsigned char*>(data);
  seed = hash_mix(seed, size);
  for (size_t i = 0; i < size; ++i) {
    seed = (seed ^ p[i]) * k_hash_prime;
  }
  return seed;
}

// AbslHashValue を書いた型を受けられるようにする。
//
// mozc は独自の型に `friend H AbslHashValue(H h, const T& v)` を書いて、混ぜ方を
// その型に預けている（converter/candidate_filter.h の CandidateId など）。Abseil は
// この関数を見つけて使う。nbase もそれに合わせる：**その型が書いた混ぜ方**を使うので、
// 中身をこちらで決めない。
//
// 受け渡す H は、種を運ぶ小さな型（hash_state）。型の側は H::combine(h, 値...) と書く。
class hash_state {
 public:
  explicit constexpr hash_state(uint64_t seed) : seed_(seed) {}
  constexpr uint64_t seed() const { return seed_; }

  template <typename... Ts>
  static hash_state combine(hash_state h, const Ts&... values);

 private:
  uint64_t seed_;
};

// AbslHashValue を持つかどうか。
template <typename T, typename = void>
struct has_absl_hash_value : std::false_type {};
template <typename T>
struct has_absl_hash_value<
    T, std::void_t<decltype(AbslHashValue(std::declval<hash_state>(),
                                           std::declval<const T&>()))>>
    : std::true_type {};

// 型ごとの混ぜ方。整数・列挙・浮動小数・ポインタ・文字列・pair・tuple と、
// AbslHashValue を書いた型を受ける。それ以外は std::hash があれば使い、
// 無ければ「混ぜ方を知らない」と分かるようにしてある（黙って 0 を返さない）。
template <typename T, typename = void>
struct hash_value {
  // AbslHashValue も std::hash も無い型。ここへ来たら呼ぶ側の誤り。
  static uint64_t mix(uint64_t seed, const T& v) {
    static_assert(has_absl_hash_value<T>::value || requires { std::hash<T>{}(v); },
                  "この型の混ぜ方が無い。AbslHashValue を書くか、nbase::hash の特殊化を足す。");
    if constexpr (has_absl_hash_value<T>::value) {
      return AbslHashValue(hash_state(seed), v).seed();
    } else {
      return hash_mix(seed, static_cast<uint64_t>(std::hash<T>{}(v)));
    }
  }
};

// hash_state::combine の本体（hash_value の後ろに置く）。
template <typename... Ts>
inline hash_state hash_state::combine(hash_state h, const Ts&... values) {
  uint64_t seed = h.seed();
  ((seed = hash_value<std::decay_t<Ts>>::mix(seed, values)), ...);
  return hash_state(seed);
}

// 整数と列挙。
template <typename T>
struct hash_value<T, std::enable_if_t<std::is_integral_v<T> || std::is_enum_v<T>>> {
  static uint64_t mix(uint64_t seed, const T& v) {
    if constexpr (std::is_enum_v<T>) {
      return hash_mix(seed, static_cast<uint64_t>(
                                static_cast<std::make_signed_t<std::underlying_type_t<T>>>(v)));
    } else if constexpr (std::is_signed_v<T>) {
      return hash_mix(seed, static_cast<uint64_t>(static_cast<int64_t>(v)));
    } else {
      return hash_mix(seed, static_cast<uint64_t>(v));
    }
  }
};

// 浮動小数。bit の並びをそのまま混ぜる（-0.0 と 0.0 は別の値になる。Abseil も別）。
template <typename T>
struct hash_value<T, std::enable_if_t<std::is_floating_point_v<T>>> {
  static uint64_t mix(uint64_t seed, const T& v) {
    if constexpr (sizeof(T) == 4) {
      uint32_t bits;
      std::memcpy(&bits, &v, sizeof(bits));
      return hash_mix(seed, bits);
    } else {
      uint64_t bits;
      std::memcpy(&bits, &v, sizeof(bits));
      return hash_mix(seed, bits);
    }
  }
};

// ポインタ。
template <typename T>
struct hash_value<T*, void> {
  static uint64_t mix(uint64_t seed, T* const& v) {
    return hash_mix(seed, reinterpret_cast<uintptr_t>(v));
  }
};

// 文字列。中身を混ぜる（ポインタではない）。
template <>
struct hash_value<std::string_view, void> {
  static uint64_t mix(uint64_t seed, const std::string_view& v) {
    return hash_bytes(seed, v.data(), v.size());
  }
};
template <>
struct hash_value<std::string, void> {
  static uint64_t mix(uint64_t seed, const std::string& v) {
    return hash_bytes(seed, v.data(), v.size());
  }
};
template <>
struct hash_value<const char*, void> {
  static uint64_t mix(uint64_t seed, const char* const& v) {
    return v == nullptr ? hash_mix(seed, 0) : hash_bytes(seed, v, std::strlen(v));
  }
};
template <size_t N>
struct hash_value<char[N], void> {
  static uint64_t mix(uint64_t seed, const char (&v)[N]) {
    return hash_bytes(seed, v, std::strlen(v));
  }
};

// pair と tuple。要素を順に混ぜる。
template <typename A, typename B>
struct hash_value<std::pair<A, B>, void> {
  static uint64_t mix(uint64_t seed, const std::pair<A, B>& v) {
    seed = hash_value<A>::mix(seed, v.first);
    return hash_value<B>::mix(seed, v.second);
  }
};

template <typename... Ts>
struct hash_value<std::tuple<Ts...>, void> {
  static uint64_t mix(uint64_t seed, const std::tuple<Ts...>& v) {
    std::apply(
        [&](const auto&... elems) {
          ((seed = hash_value<std::decay_t<decltype(elems)>>::mix(seed, elems)), ...);
        },
        v);
    return seed;
  }
};

// 列（std::vector など）。要素を順に混ぜ、大きさも混ぜる。
template <typename T, typename A>
struct hash_value<std::vector<T, A>, void> {
  static uint64_t mix(uint64_t seed, const std::vector<T, A>& v) {
    seed = hash_mix(seed, v.size());
    for (const auto& e : v) seed = hash_value<T>::mix(seed, e);
    return seed;
  }
};

// const を剥がす（const T をそのまま hash_value<const T> で引かない為）。
template <typename T>
struct hash_value<const T, void> : hash_value<T> {};

}  // namespace internal

// 型 T の値を混ぜる関数オブジェクト。Abseil の absl::Hash<T> に当たる。
// nbase の flat_hash_map / flat_hash_set の既定はこれにしてある（pair も tuple も受ける）。
template <typename T>
struct hash {
  size_t operator()(const T& v) const {
    return static_cast<size_t>(
        internal::hash_value<std::decay_t<T>>::mix(internal::k_hash_seed, v));
  }
};

// 複数の値を混ぜる。Abseil の absl::HashOf に当たる。
// hash_of(a, b, c) は a, b, c をこの順で混ぜた値。順序が違えば値も違う。
template <typename... Ts>
inline size_t hash_of(const Ts&... values) {
  uint64_t seed = internal::k_hash_seed;
  ((seed = internal::hash_value<std::decay_t<Ts>>::mix(seed, values)), ...);
  return static_cast<size_t>(seed);
}

}  // namespace nbase
