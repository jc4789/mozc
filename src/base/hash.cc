// Copyright 2010-2021, Google Inc.
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are
// met:
//
//     * Redistributions of source code must retain the above copyright
// notice, this list of conditions and the following disclaimer.
//     * Redistributions in binary form must reproduce the above
// copyright notice, this list of conditions and the following disclaimer
// in the documentation and/or other materials provided with the
// distribution.
//     * Neither the name of Google Inc. nor the names of its
// contributors may be used to endorse or promote products derived from
// this software without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
// "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
// LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
// A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
// OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
// SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
// LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
// DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
// THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
// (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
// OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

#include "base/hash.h"

#include <cstdint>
#include <limits>

#include "nbase/log.h"
#include "nbase/string.h"

namespace mozc {
namespace {

constexpr uint32_t kFingerPrint32Seed = 0xfd12deff;
constexpr uint32_t kFingerPrintSeed0 = 0x6d6f;
constexpr uint32_t kFingerPrintSeed1 = 0x7a63;

// 四つのバイトを 32 bit に組む。上流は uint32_t{char} と書いていた（`char` が符号無しの前提）。
// Nocturne の組みは -funsigned-char に頼らないので、符号の有無に依らず同じ値になるよう
// unsigned char を経てから広げる。
uint32_t ToUint32(char a, char b, char c, char d) {
  const auto byte = [](char v) {
    return static_cast<uint32_t>(static_cast<unsigned char>(v));
  };
  return byte(a) | (byte(b) << 8) | (byte(c) << 16) | (byte(d) << 24);
}

// 文字列の i 番目のバイトを uint32_t として読む。上流は uint32_t{str[i]} と書いていた
// （`char` が符号無しの前提）。Nocturne の組みは -funsigned-char に頼らないので、
// unsigned char を経て広げる（0x80 以上のバイトで値が変わらないように）。
inline uint32_t byte_at(nbase::string_view s, size_t i) {
  return static_cast<uint32_t>(static_cast<unsigned char>(s[i]));
}

template <class T>
void Mix(T& a, T& b, T& c) {
  a -= b;
  a -= c;
  a ^= (c >> 13);
  b -= c;
  b -= a;
  b ^= (a << 8);
  c -= a;
  c -= b;
  c ^= (b >> 13);
  a -= b;
  a -= c;
  a ^= (c >> 12);
  b -= c;
  b -= a;
  b ^= (a << 16);
  c -= a;
  c -= b;
  c ^= (b >> 5);
  a -= b;
  a -= c;
  a ^= (c >> 3);
  b -= c;
  b -= a;
  b ^= (a << 10);
  c -= a;
  c -= b;
  c ^= (b >> 15);
}

uint32_t LegacyFingerprint32WithSeed(nbase::string_view str, uint32_t seed) {
  DCHECK_LE(str.size(), std::numeric_limits<uint32_t>::max());
  const uint32_t str_len = static_cast<uint32_t>(str.size());
  uint32_t a = 0x9e3779b9;
  uint32_t b = a;
  uint32_t c = seed;

  while (str.size() >= 12) {
    a += ToUint32(str[0], str[1], str[2], str[3]);
    b += ToUint32(str[4], str[5], str[6], str[7]);
    c += ToUint32(str[8], str[9], str[10], str[11]);
    Mix(a, b, c);
    str.remove_prefix(12);
  }

  c += str_len;
  switch (str.size()) {
    case 11:
      c += byte_at(str, 10) << 24;
      [[fallthrough]];
    case 10:
      c += byte_at(str, 9) << 16;
      [[fallthrough]];
    case 9:
      c += byte_at(str, 8) << 8;
      [[fallthrough]];
    case 8:
      b += byte_at(str, 7) << 24;
      [[fallthrough]];
    case 7:
      b += byte_at(str, 6) << 16;
      [[fallthrough]];
    case 6:
      b += byte_at(str, 5) << 8;
      [[fallthrough]];
    case 5:
      b += byte_at(str, 4);
      [[fallthrough]];
    case 4:
      a += byte_at(str, 3) << 24;
      [[fallthrough]];
    case 3:
      a += byte_at(str, 2) << 16;
      [[fallthrough]];
    case 2:
      a += byte_at(str, 1) << 8;
      [[fallthrough]];
    case 1:
      a += byte_at(str, 0);
      break;
  }
  Mix(a, b, c);

  return c;
}
}  // namespace

uint32_t LegacyFingerprint32(nbase::string_view str) {
  return LegacyFingerprint32WithSeed(str, kFingerPrint32Seed);
}

uint64_t LegacyFingerprint(nbase::string_view str) {
  return LegacyFingerprintWithSeed(str, kFingerPrintSeed0);
}

uint64_t LegacyFingerprintWithSeed(nbase::string_view str, uint32_t seed) {
  const uint32_t hi = LegacyFingerprint32WithSeed(str, seed);
  const uint32_t lo = LegacyFingerprint32WithSeed(str, kFingerPrintSeed1);
  uint64_t result = static_cast<uint64_t>(hi) << 32 | static_cast<uint64_t>(lo);
  if ((hi == 0) && (lo < 2)) {
    result ^= 0x130f9bef94a0a928uLL;
  }
  return result;
}

}  // namespace mozc
