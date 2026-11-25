// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

/* nproto の wire と容器の試験。生成器を挟まず、手で書いた小さな message を
   wire.h だけで往復させる。ここが崩れると生成物が全部崩れるので、最初に置く。

   走らせ方（リポジトリの根で）:
     clang++ -std=c++23 -fno-exceptions -fno-rtti -Wall -Wextra \
       -I src src/nproto/test/wire_test.cc -o /tmp/nproto_wire_test && /tmp/nproto_wire_test */
#include <cstdint>
#include <string>
#include <string_view>

#include "nproto/message.h"
#include "nproto/wire.h"

namespace {

int g_failures = 0;

void Expect(bool ok, const char* what) {
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL: %s\n", what);
  }
}

void ExpectEq(uint64_t actual, uint64_t expected, const char* what) {
  if (actual != expected) {
    ++g_failures;
    std::fprintf(stderr, "FAIL: %s (actual=%llu expected=%llu)\n", what,
                 static_cast<unsigned long long>(actual),
                 static_cast<unsigned long long>(expected));
  }
}

void ExpectEqStr(std::string_view actual, std::string_view expected,
                 const char* what) {
  if (actual != expected) {
    ++g_failures;
    std::fprintf(stderr, "FAIL: %s (actual=\"%s\" expected=\"%s\")\n", what,
                 std::string(actual).c_str(), std::string(expected).c_str());
  }
}

// varint の往復。0、1 byte の境目、負数の 10 byte を含める。
void TestVarint() {
  const uint64_t values[] = {0,
                             1,
                             127,
                             128,
                             300,
                             16383,
                             16384,
                             0xffffffffull,
                             0x7fffffffffffffffull,
                             0xffffffffffffffffull};
  for (uint64_t value : values) {
    std::string out;
    nproto::WriteVarint(&out, value);
    ExpectEq(out.size(), nproto::VarintSize(value), "VarintSize matches");
    nproto::CodedInputStream in(out);
    uint64_t back = 0;
    Expect(in.ReadVarint(&back), "ReadVarint");
    ExpectEq(back, value, "varint round trip");
    Expect(in.ConsumedEntireMessage(), "varint consumed");
  }

  // 負の int32 は 64 bit に符号拡張して 10 byte になる。
  std::string out;
  nproto::WriteVarint(&out, nproto::SignExtend(-1));
  ExpectEq(out.size(), 10, "negative int32 is 10 bytes");
  nproto::CodedInputStream in(out);
  uint64_t back = 0;
  Expect(in.ReadVarint(&back), "ReadVarint negative");
  ExpectEq(static_cast<uint32_t>(back), 0xffffffffu, "negative int32 value");
}

// 10 byte を超える varint は壊れた入力として扱う。
void TestBrokenVarint() {
  std::string out(11, '\x80');
  nproto::CodedInputStream in(out);
  uint64_t ignored = 0;
  Expect(!in.ReadVarint(&ignored), "overlong varint rejected");
}

/* 手書きの message。proto2 でいう

     message Child { optional uint32 id = 1; optional string name = 2; }
     message Parent {
       required uint32 size = 1;
       repeated fixed32 inner = 2;
       optional Child child = 3;
       repeated fixed64 packed_fps = 4 [packed = true];
       optional int32 offset = 5;
     }

   を、生成器と同じ形（field 番号の昇順に書き、presence を bool で持つ）で書く。 */
struct Child {
  bool has_id = false;
  uint32_t id = 0;
  bool has_name = false;
  std::string name;

  size_t ByteSizeLong() const {
    size_t size = 0;
    if (has_id) size += 1 + nproto::VarintSize(id);
    if (has_name) size += 1 + nproto::LengthDelimitedSize(name.size());
    return size;
  }

  void SerializeTo(std::string* out) const {
    if (has_id) {
      nproto::WriteTag(out, 1, nproto::WIRETYPE_VARINT);
      nproto::WriteVarint(out, id);
    }
    if (has_name) {
      nproto::WriteTag(out, 2, nproto::WIRETYPE_LENGTH_DELIMITED);
      nproto::WriteLengthDelimited(out, name);
    }
  }

  bool MergeFromCodedStream(nproto::CodedInputStream* in) {
    for (;;) {
      const uint32_t tag = in->ReadTag();
      if (tag == 0) return !in->failed();
      switch (tag) {
        case nproto::MakeTag(1, nproto::WIRETYPE_VARINT): {
          has_id = true;
          if (!in->ReadVarint32(&id)) return false;
          break;
        }
        case nproto::MakeTag(2, nproto::WIRETYPE_LENGTH_DELIMITED): {
          uint32_t size = 0;
          if (!in->ReadVarint32(&size)) return false;
          has_name = true;
          if (!in->ReadString(&name, size)) return false;
          break;
        }
        default:
          if (!in->SkipField(tag)) return false;
          break;
      }
    }
  }
};

struct Parent {
  bool has_size = false;
  uint32_t size = 0;
  nproto::RepeatedField<uint32_t> inner;
  bool has_child = false;
  Child child;
  nproto::RepeatedField<uint64_t> packed_fps;
  bool has_offset = false;
  int32_t offset = 0;

  size_t ByteSizeLong() const {
    size_t total = 0;
    if (has_size) total += 1 + nproto::VarintSize(size);
    // packed でない fixed32 は毎回 4 byte。
    total += inner.size() * (1 + 4);
    if (has_child) {
      total += 1 + nproto::LengthDelimitedSize(child.ByteSizeLong());
    }
    if (!packed_fps.empty()) {
      size_t body = 0;
      for (const uint64_t value : packed_fps) {
        (void)value;
        body += 8;
      }
      total += 1 + nproto::LengthDelimitedSize(body);
    }
    if (has_offset) total += 1 + nproto::VarintSize(nproto::SignExtend(offset));
    return total;
  }

  void SerializeTo(std::string* out) const {
    if (has_size) {
      nproto::WriteTag(out, 1, nproto::WIRETYPE_VARINT);
      nproto::WriteVarint(out, size);
    }
    for (const uint32_t value : inner) {
      nproto::WriteTag(out, 2, nproto::WIRETYPE_FIXED32);
      nproto::WriteFixed32(out, value);
    }
    if (has_child) {
      nproto::WriteTag(out, 3, nproto::WIRETYPE_LENGTH_DELIMITED);
      nproto::WriteLengthDelimited(out, std::string());
      // 長さを後から埋める代わりに、いったん別の buffer に書いて差し替える。
      out->erase(out->size() - 1, 1);
      std::string body;
      child.SerializeTo(&body);
      nproto::WriteLengthDelimited(out, body);
    }
    if (!packed_fps.empty()) {
      nproto::WriteTag(out, 4, nproto::WIRETYPE_LENGTH_DELIMITED);
      std::string body;
      for (const uint64_t value : packed_fps) nproto::WriteFixed64(&body, value);
      nproto::WriteLengthDelimited(out, body);
    }
    if (has_offset) {
      nproto::WriteTag(out, 5, nproto::WIRETYPE_VARINT);
      nproto::WriteVarint(out, nproto::SignExtend(offset));
    }
  }

  bool MergeFromCodedStream(nproto::CodedInputStream* in) {
    for (;;) {
      const uint32_t tag = in->ReadTag();
      if (tag == 0) return !in->failed();
      switch (tag) {
        case nproto::MakeTag(1, nproto::WIRETYPE_VARINT):
          has_size = true;
          if (!in->ReadVarint32(&size)) return false;
          break;
        case nproto::MakeTag(2, nproto::WIRETYPE_FIXED32): {
          uint32_t value = 0;
          if (!in->ReadLittleEndian32(&value)) return false;
          inner.Add(value);
          break;
        }
        case nproto::MakeTag(2, nproto::WIRETYPE_LENGTH_DELIMITED): {
          // packed でも来た場合を受けける。
          uint32_t length = 0;
          if (!in->ReadVarint32(&length)) return false;
          const auto limit = in->PushLimit(static_cast<int>(length));
          while (!in->AtEnd()) {
            uint32_t value = 0;
            if (!in->ReadLittleEndian32(&value)) return false;
            inner.Add(value);
          }
          in->PopLimit(limit);
          break;
        }
        case nproto::MakeTag(3, nproto::WIRETYPE_LENGTH_DELIMITED): {
          uint32_t length = 0;
          if (!in->ReadVarint32(&length)) return false;
          const auto limit = in->PushLimit(static_cast<int>(length));
          has_child = true;
          if (!child.MergeFromCodedStream(in)) return false;
          if (!in->ConsumedEntireMessage()) return false;
          in->PopLimit(limit);
          break;
        }
        case nproto::MakeTag(4, nproto::WIRETYPE_LENGTH_DELIMITED): {
          uint32_t length = 0;
          if (!in->ReadVarint32(&length)) return false;
          const auto limit = in->PushLimit(static_cast<int>(length));
          while (!in->AtEnd()) {
            uint64_t value = 0;
            if (!in->ReadLittleEndian64(&value)) return false;
            packed_fps.Add(value);
          }
          in->PopLimit(limit);
          break;
        }
        case nproto::MakeTag(4, nproto::WIRETYPE_FIXED64): {
          // unpacked でも来た場合を受けける。
          uint64_t value = 0;
          if (!in->ReadLittleEndian64(&value)) return false;
          packed_fps.Add(value);
          break;
        }
        case nproto::MakeTag(5, nproto::WIRETYPE_VARINT): {
          uint64_t wide = 0;
          if (!in->ReadVarint(&wide)) return false;
          has_offset = true;
          offset = static_cast<int32_t>(wide);
          break;
        }
        default:
          if (!in->SkipField(tag)) return false;
          break;
      }
    }
  }

  bool ParseFromString(std::string_view data) {
    nproto::CodedInputStream in(data);
    return MergeFromCodedStream(&in) && in.ConsumedEntireMessage();
  }

  std::string SerializeAsString() const {
    std::string out;
    out.reserve(ByteSizeLong());
    SerializeTo(&out);
    return out;
  }
};

void TestParentRoundTrip() {
  Parent parent;
  parent.has_size = true;
  parent.size = 2;
  parent.inner.Add(0xdeadbeefu);
  parent.inner.Add(7u);
  parent.has_child = true;
  parent.child.has_id = true;
  parent.child.id = 42;
  parent.child.has_name = true;
  parent.child.name = "child";
  parent.packed_fps.Add(1ull);
  parent.packed_fps.Add(0xffffffffffffffffull);
  parent.has_offset = true;
  parent.offset = -1;

  const std::string bytes = parent.SerializeAsString();
  ExpectEq(bytes.size(), parent.ByteSizeLong(), "ByteSizeLong matches output");

  Parent back;
  Expect(back.ParseFromString(bytes), "ParseFromString");
  ExpectEq(back.size, 2, "size round trip");
  ExpectEq(back.inner.size(), 2, "inner count");
  ExpectEq(back.inner.Get(0), 0xdeadbeefu, "inner[0]");
  ExpectEq(back.inner.Get(1), 7u, "inner[1]");
  Expect(back.has_child, "child presence");
  ExpectEq(back.child.id, 42, "child id");
  ExpectEqStr(back.child.name, "child", "child name");
  ExpectEq(back.packed_fps.size(), 2, "packed count");
  ExpectEq(back.packed_fps.Get(1), 0xffffffffffffffffull, "packed[1]");
  ExpectEq(static_cast<uint32_t>(back.offset), 0xffffffffu, "offset -1");

  // 出力は field 番号の昇順で、同じ内容なら同じ byte 列。
  ExpectEqStr(parent.SerializeAsString(), bytes, "deterministic output");
}

// 知らない field を読み飛ばして、残りを読めること。
void TestSkipUnknownFields() {
  std::string bytes;
  // 知らない field 99（varint）、98（length-delimited）、97（fixed64）、96（fixed32）。
  nproto::WriteTag(&bytes, 99, nproto::WIRETYPE_VARINT);
  nproto::WriteVarint(&bytes, 12345);
  nproto::WriteTag(&bytes, 98, nproto::WIRETYPE_LENGTH_DELIMITED);
  nproto::WriteLengthDelimited(&bytes, "ignored");
  nproto::WriteTag(&bytes, 97, nproto::WIRETYPE_FIXED64);
  nproto::WriteFixed64(&bytes, 1);
  nproto::WriteTag(&bytes, 96, nproto::WIRETYPE_FIXED32);
  nproto::WriteFixed32(&bytes, 2);
  // そのあとに本物の field。
  nproto::WriteTag(&bytes, 1, nproto::WIRETYPE_VARINT);
  nproto::WriteVarint(&bytes, 5);

  Parent parent;
  Expect(parent.ParseFromString(bytes), "skip unknown fields");
  ExpectEq(parent.size, 5, "field after unknown fields");
}

// group の読み飛ばし（START_GROUP から END_GROUP まで）。
void TestSkipGroup() {
  std::string bytes;
  nproto::WriteTag(&bytes, 20, nproto::WIRETYPE_START_GROUP);
  nproto::WriteTag(&bytes, 1, nproto::WIRETYPE_VARINT);
  nproto::WriteVarint(&bytes, 9);
  nproto::WriteTag(&bytes, 20, nproto::WIRETYPE_END_GROUP);
  nproto::WriteTag(&bytes, 1, nproto::WIRETYPE_VARINT);
  nproto::WriteVarint(&bytes, 6);

  Parent parent;
  Expect(parent.ParseFromString(bytes), "skip group");
  ExpectEq(parent.size, 6, "field after group");
}

// 容器の口。Mozc の呼ぶ側が使うものだけ。
void TestContainers() {
  nproto::RepeatedField<int> values;
  values.Add(1);
  values.Add(2);
  values.Add(3);
  ExpectEq(values.size(), 3, "RepeatedField size");
  values.SwapElements(0, 2);
  ExpectEq(values.Get(0), 3, "SwapElements");
  values.DeleteSubrange(0, 1);
  ExpectEq(values.size(), 2, "DeleteSubrange size");
  ExpectEq(values.Get(0), 2, "DeleteSubrange content");
  values.Reserve(16);
  int sum = 0;
  for (const int value : values) sum += value;
  ExpectEq(sum, 3, "RepeatedField range for");

  nproto::RepeatedPtrField<Child> children;
  Child* added = children.Add();
  added->has_id = true;
  added->id = 7;
  Child moved;
  moved.has_name = true;
  moved.name = "moved";
  children.Add(std::move(moved));
  ExpectEq(children.size(), 2, "RepeatedPtrField size");
  // 要素のアドレスは Add のあとも動かない。
  ExpectEq(children.Get(0).id, 7, "RepeatedPtrField element kept");
  int names = 0;
  for (const Child& child : children) names += child.has_name ? 1 : 0;
  ExpectEq(names, 1, "RepeatedPtrField range for");

  nproto::Map<uint32_t, uint32_t> map;
  auto [it, inserted] = map.try_emplace(5, 0);
  Expect(inserted, "Map try_emplace inserted");
  it->second = 9;
  ExpectEq(map.find(5)->second, 9, "Map find");
  Expect(map.find(6) == map.end(), "Map end");
}

}  // namespace

int main() {
  TestVarint();
  TestBrokenVarint();
  TestParentRoundTrip();
  TestSkipUnknownFields();
  TestSkipGroup();
  TestContainers();
  if (g_failures != 0) {
    std::fprintf(stderr, "%d failure(s)\n", g_failures);
    return 1;
  }
  std::printf("nproto wire test: all passed\n");
  return 0;
}