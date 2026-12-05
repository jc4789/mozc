// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// 乱数。Abseil の absl/random/random.h に当たる。
//
// この見出しが引き受けるのは、種から決まる疑似乱数（bit_gen）と、その上の分布。
//
// 決めた事：
//  - Abseil と値が同じになる必要は無い。mozc で乱数の値そのものが焼き付いている所は
//    無い（試験は種を固定して「同じ種なら同じ列」を見るだけ）。だから算法は
//    自前で選ぶ。xoshiro256** を使う（速く、周期が長く、状態が小さい）。
//  - 種は 64 bit の値から作る。同じ種からは必ず同じ列が出る（試験がこれを当てにする）。
//  - bit_gen は operator() で 64 bit を返し、min()/max()/result_type を持つ。
//    std の分布（std::uniform_int_distribution など）にそのまま渡せる形にしてある。
//  - uniform(gen, lo, hi) は [lo, hi] の閉区間（Abseil と同じ）。
//    mozc は absl::Uniform<int>(gen, 0, n - 1) の形で書くので、閉区間に合わせる。
//    interval_closed も置く（mozc が使う）。
//  - 整数の一様分布は、剰余による偏りを除く（棄却を使う）。Abseil と同じ約束。
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>

#if defined(__nocturne__)
#include <nocturne/core.h>
#endif

namespace nbase {

// 区間の種類。Abseil の absl::IntervalClosed などに当たる。
struct interval_closed_t {};
struct interval_open_t {};
struct interval_closed_open_t {};
struct interval_open_closed_t {};

inline constexpr interval_closed_t interval_closed{};
inline constexpr interval_open_t interval_open{};
inline constexpr interval_closed_open_t interval_closed_open{};
inline constexpr interval_open_closed_t interval_open_closed{};

// 種から決まる疑似乱数。xoshiro256**。
//
// 状態は 256 bit。周期は 2^256 - 1。速く、小さく、質が良い。
// 暗号には使えない（予測できてよい乱数）。mozc の用途（試験の種、候補の選び方）には足りる。
class bit_gen {
 public:
  using result_type = uint64_t;

  // 既定の構築。Nocturne ではシステムのエントロピー（n_random）で種を作る。
  bit_gen() {
#if defined(__nocturne__)
    if (n_random(reinterpret_cast<uint8_t*>(s_), sizeof s_) < 0) {
      seed_from(n_clock_monotonic() ^ static_cast<uint64_t>(n_clock_wall()));
    } else if ((s_[0] | s_[1] | s_[2] | s_[3]) == 0) {
      s_[0] = 1;
    }
#else
    seed_from(0);
#endif
  }

  // 種から作る。同じ種なら必ず同じ列。
  explicit bit_gen(uint64_t seed) { seed_from(seed); }

  // 二つの値から作る（種を分けたい時）。
  bit_gen(uint64_t seed_high, uint64_t seed_low) {
    // splitmix64 で二つを混ぜてから種にする。
    seed_from(mix(seed_high ^ 0x9e3779b97f4a7c15ULL) ^ mix(seed_low));
  }

  static constexpr result_type min() { return 0; }
  static constexpr result_type max() { return std::numeric_limits<result_type>::max(); }

  result_type operator()() {
    // xoshiro256** の一手。
    const uint64_t result = rotl(s_[1] * 5, 7) * 9;
    const uint64_t t = s_[1] << 17;
    s_[2] ^= s_[0];
    s_[3] ^= s_[1];
    s_[1] ^= s_[2];
    s_[0] ^= s_[3];
    s_[2] ^= t;
    s_[3] = rotl(s_[3], 45);
    return result;
  }

  // 状態を捨てて、種からやり直す。
  void seed_from(uint64_t seed) {
    // splitmix64 で 4 つの状態を作る。全部 0 だと xoshiro が動かないので、
    // splitmix64 の性質（0 以外を返す）でそれが避けられる。
    uint64_t x = seed;
    for (uint64_t& word : s_) {
      x += 0x9e3779b97f4a7c15ULL;
      word = mix(x);
    }
    // 念の為、全部 0 なら種を変える。
    if ((s_[0] | s_[1] | s_[2] | s_[3]) == 0) s_[0] = 1;
  }

  // 状態を進めずに、次の値を覗く（試験で使う）。
  result_type peek() const {
    bit_gen copy = *this;
    return copy();
  }

 private:
  static constexpr uint64_t rotl(uint64_t x, int k) {
    return (x << k) | (x >> (64 - k));
  }

  // splitmix64 の混ぜ。種を作るのと、状態を作るのに使う。
  static constexpr uint64_t mix(uint64_t z) {
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
  }

  uint64_t s_[4] = {1, 2, 3, 4};
};

// 整数の一様分布。[lo, hi] の閉区間。
//
// 剰余による偏りを棄却で除く。Abseil と同じで、値の分布が一様になる事を優先する。
template <typename T>
inline T uniform_int(bit_gen& gen, T lo, T hi) {
  static_assert(std::is_integral_v<T>, "整数だけを受ける");
  if (lo >= hi) return lo;
  using U = std::make_unsigned_t<T>;
  const U range = static_cast<U>(static_cast<U>(hi) - static_cast<U>(lo));
  if (range == std::numeric_limits<U>::max()) {
    // 全域。そのまま返す。
    return static_cast<T>(static_cast<U>(gen()));
  }
  const U span = static_cast<U>(range + 1);
  // span で割り切れる所まで捨てる（剰余の偏りを無くす）。
  const U limit = std::numeric_limits<U>::max() - (std::numeric_limits<U>::max() % span);
  U value;
  do {
    value = static_cast<U>(gen());
  } while (value >= limit);
  return static_cast<T>(static_cast<U>(static_cast<U>(lo) + value % span));
}

// 実数の一様分布。[lo, hi) の半開区間（Abseil と同じ）。
template <typename T>
inline T uniform_real(bit_gen& gen, T lo, T hi) {
  static_assert(std::is_floating_point_v<T>, "浮動小数だけを受ける");
  if (lo >= hi) return lo;
  // 53 bit を使って [0, 1) を作る。double の仮数が 53 bit なので、これで一様。
  const double unit = static_cast<double>(gen() >> 11) * (1.0 / 9007199254740992.0);
  return static_cast<T>(lo + static_cast<T>(unit) * (hi - lo));
}

// 整数か実数かを型で分ける入口。[lo, hi] の閉区間（整数）、[lo, hi) の半開区間（実数）。
template <typename A, typename B>
inline auto uniform(bit_gen& gen, A lo, B hi) {
  using T = std::common_type_t<A, B>;
  return uniform<T>(gen, static_cast<T>(lo), static_cast<T>(hi));
}

template <typename T>
inline T uniform(bit_gen& gen, T lo, T hi) {
  if constexpr (std::is_integral_v<T>) {
    return uniform_int(gen, lo, hi);
  } else {
    return uniform_real(gen, lo, hi);
  }
}

// 区間の種類を明示する形。mozc は absl::Uniform(gen, absl::IntervalClosed, lo, hi) と書く。
// lo と hi の型が違う呼び方（1u と size_t など）を Abseil は受ける。共通の型に寄せてから渡す。
template <typename A, typename B>
inline auto uniform(bit_gen& gen, interval_closed_t tag, A lo, B hi) {
  using T = std::common_type_t<A, B>;
  return uniform<T>(gen, tag, static_cast<T>(lo), static_cast<T>(hi));
}

template <typename T>
inline T uniform(bit_gen& gen, interval_closed_t, T lo, T hi) {
  if constexpr (std::is_integral_v<T>) {
    return uniform_int(gen, lo, hi);
  } else {
    // 閉区間の実数は、半開区間で作って hi を踏まないようにする（踏む確率は無視できる）。
    return uniform_real(gen, lo, hi);
  }
}

template <typename T>
inline T uniform(bit_gen& gen, interval_open_t, T lo, T hi) {
  if constexpr (std::is_integral_v<T>) {
    // (lo, hi) は [lo+1, hi-1] と同じ。
    if (lo + 1 >= hi - 1) return static_cast<T>(lo + 1);
    return uniform_int(gen, static_cast<T>(lo + 1), static_cast<T>(hi - 1));
  } else {
    return uniform_real(gen, lo, hi);
  }
}

// 確率 p で true。
inline bool bernoulli(bit_gen& gen, double p) {
  if (p <= 0.0) return false;
  if (p >= 1.0) return true;
  const double unit = static_cast<double>(gen() >> 11) * (1.0 / 9007199254740992.0);
  return unit < p;
}

// ポアソン分布。平均 mean の事象が、単位時間に何度起きるか。
//
// 算法は Knuth の素直な物（mean が小さい時に使う）。mean が大きい時は正規分布で近似する。
// Abseil はもっと凝った物を使うが、値の一致は要らない（上に書いた）。
inline int poisson(bit_gen& gen, double mean) {
  if (mean <= 0.0) return 0;
  if (mean < 30.0) {
    // Knuth: 一様乱数の積が e^-mean を下回るまでの回数。
    const double limit = std::exp(-mean);
    int count = 0;
    double product = 1.0;
    do {
      ++count;
      product *= static_cast<double>(gen() >> 11) * (1.0 / 9007199254740992.0);
    } while (product > limit);
    return count - 1;
  }
  // 平均が大きい時は正規分布で近似する（平均 mean、分散 mean）。
  // Box-Muller で標準正規を作る。
  const double u1 = static_cast<double>(gen() >> 11) * (1.0 / 9007199254740992.0);
  const double u2 = static_cast<double>(gen() >> 11) * (1.0 / 9007199254740992.0);
  const double z = std::sqrt(-2.0 * std::log(u1 + 1e-300)) * std::cos(6.283185307179586 * u2);
  const double value = mean + z * std::sqrt(mean);
  return value < 0.0 ? 0 : static_cast<int>(value + 0.5);
}


// Abseil の綴りは区間の種類が **先** に来る：Uniform(IntervalClosed, gen, lo, hi)。
// mozc はその綴りで書かれているので、同じ順の口を置く。中身は上の物と同じ。
template <typename A, typename B>
inline auto uniform(interval_closed_t tag, bit_gen& gen, A lo, B hi) {
  using T = std::common_type_t<A, B>;
  return uniform<T>(gen, tag, static_cast<T>(lo), static_cast<T>(hi));
}
template <typename T>
inline T uniform(interval_open_t tag, bit_gen& gen, T lo, T hi) {
  return uniform(gen, tag, lo, hi);
}
template <typename T>
inline T uniform(interval_open_closed_t tag, bit_gen& gen, T lo, T hi) {
  return uniform(gen, tag, lo, hi);
}
template <typename T>
inline T uniform(interval_closed_open_t tag, bit_gen& gen, T lo, T hi) {
  return uniform(gen, tag, lo, hi);
}


// 型だけを言う形：その型が取り得る値の全体から一つ。mozc は
// `uniform<unsigned char>(gen)` の形で使う（absl::Uniform<T>(gen)）。
template <typename T>
inline T uniform(bit_gen& gen) {
  return uniform_int<T>(gen, std::numeric_limits<T>::min(), std::numeric_limits<T>::max());
}

}  // namespace nbase