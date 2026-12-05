// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

/* proto2 の wire format を読み書きする最小の層。nproto_gen.py が吐く C++ と、
   Mozc の手書きの復号（dictionary/user_dictionary.cc）の両方がここを使う。

   protobuf の実装を真似るのではなく、必要な性質だけを満たす：
   - proto2 の wire type（varint / fixed64 / length-delimited / group / fixed32）を全部読める。
   - 読む側は packed と unpacked のどちらで来ても受ける。書く側は宣言どおりに書く。
   - 知らない field は読み飛ばす（保持しない）。Mozc は知らない field を保存しないので、
     保持のための領域を持たない。
   - 出力は field 番号の昇順に固定する。同じ内容なら同じ byte 列になる。
   - 負の int32/int64/enum は 10 byte に符号拡張する（proto2 の仕様どおり）。

   例外も RTTI も使わない。失敗は bool で返す。 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace nproto {

// wire type（proto2 の仕様の値）。
inline constexpr uint32_t WIRETYPE_VARINT = 0;
inline constexpr uint32_t WIRETYPE_FIXED64 = 1;
inline constexpr uint32_t WIRETYPE_LENGTH_DELIMITED = 2;
inline constexpr uint32_t WIRETYPE_START_GROUP = 3;
inline constexpr uint32_t WIRETYPE_END_GROUP = 4;
inline constexpr uint32_t WIRETYPE_FIXED32 = 5;

// tag は field 番号と wire type を一つの varint にしたもの。
[[nodiscard]] constexpr uint32_t MakeTag(int field_number, uint32_t wire_type) {
  return (static_cast<uint32_t>(field_number) << 3) | (wire_type & 7u);
}

[[nodiscard]] constexpr int FieldNumberOf(uint32_t tag) {
  return static_cast<int>(tag >> 3);
}

[[nodiscard]] constexpr uint32_t WireTypeOf(uint32_t tag) { return tag & 7u; }

// varint の大きさ。負数の 10 byte も含む。
[[nodiscard]] inline size_t VarintSize(uint64_t value) {
  size_t n = 1;
  while (value >= 0x80) {
    value >>= 7;
    ++n;
  }
  return n;
}

// 符号付きの値は 64 bit に符号拡張してから varint にする。
[[nodiscard]] inline uint64_t SignExtend(int32_t value) {
  return static_cast<uint64_t>(static_cast<int64_t>(value));
}
[[nodiscard]] inline uint64_t SignExtend(int64_t value) {
  return static_cast<uint64_t>(value);
}

inline void WriteVarint(std::string* out, uint64_t value) {
  while (value >= 0x80) {
    out->push_back(static_cast<char>((value & 0x7f) | 0x80));
    value >>= 7;
  }
  out->push_back(static_cast<char>(value));
}

inline void WriteTag(std::string* out, int field_number, uint32_t wire_type) {
  WriteVarint(out, MakeTag(field_number, wire_type));
}

inline void WriteFixed32(std::string* out, uint32_t value) {
  char buf[4];
  std::memcpy(buf, &value, 4);
  out->append(buf, 4);
}

inline void WriteFixed64(std::string* out, uint64_t value) {
  char buf[8];
  std::memcpy(buf, &value, 8);
  out->append(buf, 8);
}

// length-delimited の本体。長さの varint を先に書く。
inline void WriteLengthDelimited(std::string* out, std::string_view body) {
  WriteVarint(out, body.size());
  out->append(body.data(), body.size());
}

[[nodiscard]] inline size_t LengthDelimitedSize(size_t body_size) {
  return VarintSize(body_size) + body_size;
}

// 型ごとの書き出し。生成物はこの名前だけを使う（符号拡張や zigzag の判断を
// 生成物側に散らさない）。
inline void WriteInt32(std::string* out, int32_t value) {
  WriteVarint(out, SignExtend(value));
}
inline void WriteInt64(std::string* out, int64_t value) {
  WriteVarint(out, SignExtend(value));
}
inline void WriteUInt32(std::string* out, uint32_t value) { WriteVarint(out, value); }
inline void WriteUInt64(std::string* out, uint64_t value) { WriteVarint(out, value); }
inline void WriteEnum(std::string* out, int value) {
  WriteVarint(out, SignExtend(static_cast<int32_t>(value)));
}
inline void WriteBool(std::string* out, bool value) { WriteVarint(out, value ? 1 : 0); }
inline void WriteSInt32(std::string* out, int32_t value) {
  const uint32_t encoded = (static_cast<uint32_t>(value) << 1) ^
                           static_cast<uint32_t>(value >> 31);
  WriteVarint(out, encoded);
}
inline void WriteSInt64(std::string* out, int64_t value) {
  WriteVarint(out, (static_cast<uint64_t>(value) << 1) ^
                        static_cast<uint64_t>(value >> 63));
}
inline void WriteFixed32Signed(std::string* out, int32_t value) {
  WriteFixed32(out, static_cast<uint32_t>(value));
}
inline void WriteFixed64Signed(std::string* out, int64_t value) {
  WriteFixed64(out, static_cast<uint64_t>(value));
}
inline void WriteFloat(std::string* out, float value) {
  uint32_t bits = 0;
  std::memcpy(&bits, &value, 4);
  WriteFixed32(out, bits);
}
inline void WriteDouble(std::string* out, double value) {
  uint64_t bits = 0;
  std::memcpy(&bits, &value, 8);
  WriteFixed64(out, bits);
}

// 型ごとの大きさ（tag を含まない本体だけ）。ByteSizeLong が使う。
inline size_t Int32Size(int32_t value) { return VarintSize(SignExtend(value)); }
inline size_t Int64Size(int64_t value) { return VarintSize(SignExtend(value)); }
inline size_t UInt32Size(uint32_t value) { return VarintSize(value); }
inline size_t UInt64Size(uint64_t value) { return VarintSize(value); }
inline size_t EnumSize(int value) {
  return VarintSize(SignExtend(static_cast<int32_t>(value)));
}
inline size_t BoolSize(bool) { return 1; }
inline size_t SInt32Size(int32_t value) {
  const uint32_t encoded = (static_cast<uint32_t>(value) << 1) ^
                           static_cast<uint32_t>(value >> 31);
  return VarintSize(encoded);
}
inline size_t SInt64Size(int64_t value) {
  return VarintSize((static_cast<uint64_t>(value) << 1) ^
                    static_cast<uint64_t>(value >> 63));
}
inline constexpr size_t Fixed32Size() { return 4; }
inline constexpr size_t Fixed64Size() { return 8; }

/* string_view の上を進む読み手。moat を持たないので、呼ぶ側が buffer を生かしておく。

   limit は「ここまで読んだら終わり」の位置。PushLimit/PopLimit で入れ子にする。
   ConsumedEntireMessage は一番外側の limit まで読み切ったかを見る。
   Mozc の手書きの復号（user_dictionary.cc）がこの形をそのまま使う。 */
class CodedInputStream {
 public:
  // protobuf の Limit と同じ形。PushLimit の戻り値を PopLimit に返す。
  struct Limit {
    size_t old_limit = 0;
    size_t new_limit = 0;
  };

  explicit CodedInputStream(std::string_view data)
      : data_(data), limit_(data.size()) {}
  CodedInputStream(const void* data, size_t size)
      : data_(static_cast<const char*>(data), size), limit_(size) {}

  // buffer 全体の残り。読み切っていれば true。
  [[nodiscard]] bool AtEnd() const { return pos_ >= limit_; }
  [[nodiscard]] size_t Position() const { return pos_; }
  // limit までの残り byte 数。
  [[nodiscard]] int BytesUntilLimit() const {
    return static_cast<int>(limit_ - pos_);
  }
  // Mozc の呼ぶ側が設定する。上限は今の buffer の長さで足りているので覚えるだけ。
  void SetTotalBytesLimit(int /*limit*/) {}
  void SetRecursionLimit(int /*limit*/) {}

  // 次の tag。0 は終端か壊れた入力。
  uint32_t ReadTag() {
    if (pos_ >= limit_) return 0;
    uint64_t value = 0;
    if (!ReadVarint(&value)) return 0;
    const uint32_t tag = static_cast<uint32_t>(value);
    if (FieldNumberOf(tag) == 0) {
      failed_ = true;
      return 0;
    }
    last_tag_ = tag;
    return tag;
  }

  bool ReadVarint(uint64_t* value) {
    uint64_t result = 0;
    for (int shift = 0; shift < 64; shift += 7) {
      if (pos_ >= limit_) return Fail();
      const uint8_t byte = static_cast<uint8_t>(data_[pos_++]);
      result |= static_cast<uint64_t>(byte & 0x7f) << shift;
      if ((byte & 0x80) == 0) {
        *value = result;
        return true;
      }
    }
    // 10 byte を超える varint は壊れている。
    return Fail();
  }

  bool ReadVarint32(uint32_t* value) {
    uint64_t wide = 0;
    if (!ReadVarint(&wide)) return false;
    *value = static_cast<uint32_t>(wide);
    return true;
  }

  bool ReadVarint64(uint64_t* value) { return ReadVarint(value); }

  bool ReadLittleEndian32(uint32_t* value) {
    if (limit_ - pos_ < 4) return Fail();
    std::memcpy(value, data_.data() + pos_, 4);
    pos_ += 4;
    return true;
  }

  bool ReadLittleEndian64(uint64_t* value) {
    if (limit_ - pos_ < 8) return Fail();
    std::memcpy(value, data_.data() + pos_, 8);
    pos_ += 8;
    return true;
  }

  bool ReadRaw(void* dst, size_t size) {
    if (limit_ - pos_ < size) return Fail();
    std::memcpy(dst, data_.data() + pos_, size);
    pos_ += size;
    return true;
  }

  // length-delimited の本体を読み出す。長さは呼ぶ側が読んだ値。
  bool ReadString(std::string* out, size_t size) {
    if (limit_ - pos_ < size) return Fail();
    out->assign(data_.data() + pos_, size);
    pos_ += size;
    return true;
  }

  bool ReadString(std::string_view* out, size_t size) {
    if (limit_ - pos_ < size) return Fail();
    *out = data_.substr(pos_, size);
    pos_ += size;
    return true;
  }

  // 知らない field を読み飛ばす。group は中身ごと読み飛ばす。
  bool SkipField(uint32_t tag) {
    switch (WireTypeOf(tag)) {
      case WIRETYPE_VARINT: {
        uint64_t ignored = 0;
        return ReadVarint(&ignored);
      }
      case WIRETYPE_FIXED64: {
        uint64_t ignored = 0;
        return ReadLittleEndian64(&ignored);
      }
      case WIRETYPE_LENGTH_DELIMITED: {
        uint64_t size = 0;
        if (!ReadVarint(&size)) return false;
        if (limit_ - pos_ < size) return Fail();
        pos_ += static_cast<size_t>(size);
        return true;
      }
      case WIRETYPE_FIXED32: {
        uint32_t ignored = 0;
        return ReadLittleEndian32(&ignored);
      }
      case WIRETYPE_START_GROUP: {
        const int field = FieldNumberOf(tag);
        for (;;) {
          const uint32_t inner = ReadTag();
          if (inner == 0) return Fail();
          if (WireTypeOf(inner) == WIRETYPE_END_GROUP) {
            return FieldNumberOf(inner) == field;
          }
          if (!SkipField(inner)) return false;
        }
      }
      case WIRETYPE_END_GROUP:
        // 呼ぶ側が group の終わりとして扱う。単独で来たら壊れている。
        return false;
      default:
        return Fail();
    }
  }

  // ここから byte_limit byte だけを読む範囲に入る。戻り値を PopLimit に返す。
  Limit PushLimit(int byte_limit) {
    const size_t old = limit_;
    const size_t want = pos_ + static_cast<size_t>(byte_limit < 0 ? 0 : byte_limit);
    const size_t next = want < old ? want : old;
    Limit limit;
    limit.old_limit = old;
    limit.new_limit = next;
    limit_ = next;
    return limit;
  }

  void PopLimit(Limit limit) { limit_ = limit.old_limit; }

  [[nodiscard]] bool ConsumedEntireMessage() const {
    return pos_ == limit_ && !failed_;
  }
  [[nodiscard]] bool failed() const { return failed_; }

  // 直前に読んだ tag。group の終わりを照合するのに使う。
  [[nodiscard]] uint32_t last_tag() const { return last_tag_; }

  // 残りの本体をそのまま返す（長さは呼ぶ側が読んだ値）。主に試験と入れ子の復号に使う。
  [[nodiscard]] std::string_view Rest() const { return data_.substr(pos_, limit_ - pos_); }

 private:
  bool Fail() {
    failed_ = true;
    return false;
  }

  std::string_view data_;
  size_t pos_ = 0;
  size_t limit_ = 0;
  uint32_t last_tag_ = 0;
  bool failed_ = false;
};

/* 書き手。std::string に追記するだけ。ostream を要求しない（Mozc の binary の道は
   iostream を持たない）。 */
class CodedOutputStream {
 public:
  explicit CodedOutputStream(std::string* out) : out_(out) {}

  void WriteTag(int field_number, uint32_t wire_type) {
    ::nproto::WriteTag(out_, field_number, wire_type);
  }
  void WriteVarint(uint64_t value) { ::nproto::WriteVarint(out_, value); }
  void WriteFixed32(uint32_t value) { ::nproto::WriteFixed32(out_, value); }
  void WriteFixed64(uint64_t value) { ::nproto::WriteFixed64(out_, value); }
  void WriteLengthDelimited(std::string_view body) {
    ::nproto::WriteLengthDelimited(out_, body);
  }

 private:
  std::string* out_;
};

// enum の生の値。負の enum も 10 byte で来るので int32 に戻す。
inline bool ReadEnumValue(CodedInputStream* input, int* value) {
  uint64_t wide = 0;
  if (!input->ReadVarint(&wide)) return false;
  *value = static_cast<int32_t>(wide);
  return true;
}

}  // namespace nproto