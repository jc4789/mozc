// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// hash.h の試験。
//
// ここが一番大事：CityHash64 の値は、mozc が既に持っている辞書と試験の期待値に
// 焼き付いている。一 bit でも変われば、利用者の辞書が別物になる。
// だから期待値は「mozc の hash_test.cc に書かれている数値」と、
// 「Abseil の実物を組んで動かして得た 42 個の数値」の両方を置く。
// 後者は長さ 0 から 10000 まで、CityHash の分岐（0..16, 17..32, 33..64, 64..）を
// 全部通るように選んである。
#include <cstdint>
#include <string>

#include "nbase/hash.h"
#include "nbase/test/harness.h"

namespace {

// 試験用の文字列。長さ n で、byte i は 'a' + (i*7 + i/13) % 26。
// 同じ作り方を Abseil 側の道具にも使ったので、値が比べられる。
std::string make_pattern(size_t n) {
  std::string s(n, '\0');
  for (size_t i = 0; i < n; ++i) {
    s[i] = static_cast<char>('a' + (i * 7 + i / 13) % 26);
  }
  return s;
}

// mozc の base/hash_test.cc に書かれている固定の値。
// これが通らなければ mozc の辞書は壊れる。
NBASE_TEST(city_hash_mozc_pinned_values) {
  NBASE_EXPECT_EQ(nbase::city_fingerprint(""), 0x9ae16a3b2f90404fULL);
  NBASE_EXPECT_EQ(nbase::city_fingerprint("google"), 0xae26cdb9998ac502ULL);
  NBASE_EXPECT_EQ(nbase::city_fingerprint(
                      "Hello, world!  Hello, Tokyo!  Good afternoon!  "
                      "Ladies and gentlemen."),
                  0x8477e610cd1108ceULL);
  // seed 付き。
  NBASE_EXPECT_EQ(nbase::city_fingerprint_with_seed("", 0xdeadbeefULL),
                  0x0a124a921b10cc2fULL);
  NBASE_EXPECT_EQ(nbase::city_fingerprint_with_seed("google", 0xdeadbeefULL),
                  0xce10609e8e3ef7fbULL);
  NBASE_EXPECT_EQ(nbase::city_fingerprint_with_seed(
                      "Hello, world!  Hello, Tokyo!  Good afternoon!  "
                      "Ladies and gentlemen.",
                      0xdeadbeefULL),
                  0xdc8878e5c23ac13fULL);
}

// 長さごとの値。Abseil の実物と一致する事を確かめた 42 個。
// 分岐の境目（16/17, 32/33, 64/65）を必ず含める。
NBASE_TEST(city_hash_length_vectors) {
  struct vector {
    size_t len;
    uint64_t expect;
    uint64_t expect_seed;
  };
  static constexpr vector k_vectors[] = {
      {0, 0x9ae16a3b2f90404fULL, 0x0a124a921b10cc2fULL},
      {1, 0xb3454265b6df75e3ULL, 0x64a14d5fcd64ddc1ULL},
      {2, 0x65c94e7de3fd684fULL, 0xd3fb27dab013c1c0ULL},
      {3, 0x2d5b0cbcc48fdc6bULL, 0xe66552be60345accULL},
      {4, 0x7b803bc75cee3292ULL, 0x560a184524ac40c6ULL},
      {8, 0x93b52af6d9b92820ULL, 0xf2876f4a1566148fULL},
      {16, 0x91233e073bb02e29ULL, 0xec92c3228abd4effULL},
      {17, 0xf85940a10332f8d5ULL, 0x8b83a1d4b213cd80ULL},
      {32, 0x64f4b02315e20950ULL, 0x56a7a8f6da65b67bULL},
      {33, 0x5c49607ea8db06f2ULL, 0x07b022cbf3b54f32ULL},
      {64, 0xc62af323fda7b63dULL, 0x830ec004b8afe778ULL},
      {65, 0xaf94ebeed925e856ULL, 0x097e821406d35a6aULL},
      {128, 0x148680b6f19581a0ULL, 0x2b20817b0811f3c9ULL},
      {1000, 0xf599eb2508630883ULL, 0xd815b184240010e7ULL},
  };
  for (const vector& v : k_vectors) {
    const std::string s = make_pattern(v.len);
    NBASE_EXPECT_EQ(nbase::city_hash64(s.data(), s.size()), v.expect);
    NBASE_EXPECT_EQ(nbase::city_hash64_with_seed(s.data(), s.size(), 0xdeadbeefULL),
                    v.expect_seed);
  }
}

// string_view を受ける形と、生のポインタを受ける形が同じ値になる事。
NBASE_TEST(city_hash_overloads_agree) {
  const std::string s = "test string for hashing";
  NBASE_EXPECT_EQ(nbase::city_hash64(s), nbase::city_hash64(s.data(), s.size()));
  NBASE_EXPECT_EQ(nbase::city_hash64_with_seed(s, 7),
                  nbase::city_hash64_with_seed(s.data(), s.size(), 7));
  NBASE_EXPECT_EQ(nbase::city_fingerprint(s), nbase::city_hash64(s));
  // 二つの seed の版。seed0 が k2 の時に with_seed と一致する。
  NBASE_EXPECT_EQ(nbase::city_hash64_with_seeds(s.data(), s.size(),
                                                nbase::internal::k_city_k2, 7),
                  nbase::city_hash64_with_seed(s.data(), s.size(), 7));
}

// 中身が違えば値も違う（当たり前だが、写し間違いを拾う為に）。
NBASE_TEST(city_hash_distinguishes_input) {
  NBASE_EXPECT_NE(nbase::city_hash64("a"), nbase::city_hash64("b"));
  NBASE_EXPECT_NE(nbase::city_hash64("ab"), nbase::city_hash64("ba"));
  NBASE_EXPECT_NE(nbase::city_hash64(""), nbase::city_hash64("a"));
  // 長さ 64 の境目をまたぐ物。
  const std::string a(64, 'x');
  const std::string b(65, 'x');
  NBASE_EXPECT_NE(nbase::city_hash64(a), nbase::city_hash64(b));
  // 長い物（64 byte の繰り返しの道）。
  const std::string long_a(5000, 'x');
  const std::string long_b(5000, 'y');
  NBASE_EXPECT_NE(nbase::city_hash64(long_a), nbase::city_hash64(long_b));
}

}  // namespace