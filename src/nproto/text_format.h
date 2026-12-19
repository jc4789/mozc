// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

/* protocol buffer の text format のうち、Mozc が使う範囲だけを読み書きする。

   読む側が受ける形（これ以外は受けない。拡張 field と `<>` は扱わない）：
     field: value            scalar
     field { ... }           message
     field: { ... }          message（`:` を挟む形）
     「入れ子は一行でも書ける」
     repeated は同じ field を繰り返す（`[a, b]` の形も受ける）
     `#` から行末までは注釈
     enum は名前で書く（数でも受ける）

   書く側は protobuf の printer と同じ形にする（field 番号の昇順、入れ子は改行と字下げ）。
   試験の期待値と Mozc の記録がこの形に依存しているため、勝手に変えない。

   例外も RTTI も使わない。失敗は bool で返す。 */
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <ostream>
#include <string>
#include <string_view>

namespace nproto {

// ---------------------------------------------------------------- 書く側

// text format の字下げ。入れ子の深さだけ空白を置く。
class TextWriter {
 public:
  explicit TextWriter(int indent = 0) : indent_(indent) {}

  void Indent() {
    for (int i = 0; i < indent_; ++i) out_.append("  ");
  }
  void Push() { ++indent_; }
  void Pop() { --indent_; }

  // `name: value\n` を書く。value は呼ぶ側が文字列にしたもの。
  void Field(std::string_view name, std::string_view value) {
    Indent();
    out_.append(name.data(), name.size());
    out_.append(": ");
    out_.append(value.data(), value.size());
    out_.push_back('\n');
  }

  // `name {\n ... }\n` の開き。閉じは EndMessage が書く。
  void BeginMessage(std::string_view name) {
    Indent();
    out_.append(name.data(), name.size());
    out_.append(" {\n");
    Push();
  }
  void EndMessage() {
    Pop();
    Indent();
    out_.append("}\n");
  }

  std::string Take() { return std::move(out_); }
  const std::string& str() const { return out_; }

 private:
  std::string out_;
  int indent_ = 0;
};

// text format の文字列のescape。protobuf の CEscape に合わせてある。
inline std::string TextEscape(std::string_view src) {
  std::string out;
  out.reserve(src.size() + 2);
  for (const char c : src) {
    const uint8_t byte = static_cast<uint8_t>(c);
    switch (c) {
      case '\n': out.append("\\n"); break;
      case '\r': out.append("\\r"); break;
      case '\t': out.append("\\t"); break;
      case '\"': out.append("\\\""); break;
      case '\'': out.append("\\'"); break;
      case '\\': out.append("\\\\"); break;
      default:
        if (byte < 0x20 || byte >= 0x7f) {
          // 8 進 3 桁。UTF-8 の byte もそのまま octal になる（protobuf と同じ）。
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\%03o", byte);
          out.append(buf);
        } else {
          out.push_back(c);
        }
        break;
    }
  }
  return out;
}

inline std::string TextQuote(std::string_view src) {
  std::string out;
  out.push_back('"');
  out.append(TextEscape(src));
  out.push_back('"');
  return out;
}

inline std::string TextBool(bool value) { return value ? "true" : "false"; }

inline std::string TextInt32(int32_t value) { return std::to_string(value); }
inline std::string TextInt64(int64_t value) { return std::to_string(value); }
inline std::string TextUInt32(uint32_t value) { return std::to_string(value); }
inline std::string TextUInt64(uint64_t value) { return std::to_string(value); }

// 浮動小数は protobuf と同じく、短くても情報が落ちない形にする。
inline std::string TextFloat(float value) {
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%.9g", static_cast<double>(value));
  return buf;
}
inline std::string TextDouble(double value) {
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%.17g", value);
  return buf;
}

// ---------------------------------------------------------------- 読む側

// 一字ずつ進む読み手。注釈と空白は飛ばす。
class TextScanner {
 public:
  explicit TextScanner(std::string_view text) : text_(text) {}

  bool AtEnd() {
    SkipSpace();
    return pos_ >= text_.size();
  }

  // 次が c なら食う。食ったら true。
  bool TryConsume(char c) {
    SkipSpace();
    if (pos_ < text_.size() && text_[pos_] == c) {
      ++pos_;
      return true;
    }
    return false;
  }

  // 次が c であることを要求する。
  bool Consume(char c) { return TryConsume(c); }

  // 名前（識別子）。英数字と `_`、`.`（enum 値の完全名を受けるため）。
  bool NextName(std::string_view* name) {
    SkipSpace();
    const size_t start = pos_;
    while (pos_ < text_.size()) {
      const char c = text_[pos_];
      if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
          (c >= '0' && c <= '9') || c == '_' || c == '.') {
        ++pos_;
      } else {
        break;
      }
    }
    if (pos_ == start) return false;
    *name = text_.substr(start, pos_ - start);
    return true;
  }

  // 数か文字列か true/false を一つの token として取り出す。
  // 文字列は引用符を外して、escape を解いたものを返す。
  bool NextValueToken(std::string* out) {
    SkipSpace();
    if (pos_ >= text_.size()) return false;
    if (text_[pos_] == '"' || text_[pos_] == '\'') return ReadQuoted(out);
    const size_t start = pos_;
    while (pos_ < text_.size()) {
      const char c = text_[pos_];
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == ',' ||
          c == '}' || c == ']' || c == '#' || c == '{' || c == ':') {
        break;
      }
      ++pos_;
    }
    if (pos_ == start) return false;
    out->assign(text_.substr(start, pos_ - start));
    return true;
  }

  // 隣り合う文字列は連結する（`"a" "b"` は `ab`）。
  bool ReadQuoted(std::string* out) {
    out->clear();
    for (;;) {
      SkipSpace();
      if (pos_ >= text_.size()) return false;
      const char quote = text_[pos_];
      if (quote != '"' && quote != '\'') break;
      ++pos_;
      for (;;) {
        if (pos_ >= text_.size()) return false;
        const char c = text_[pos_++];
        if (c == quote) break;
        if (c != '\\') {
          out->push_back(c);
          continue;
        }
        if (pos_ >= text_.size()) return false;
        const char esc = text_[pos_++];
        switch (esc) {
          case 'n': out->push_back('\n'); break;
          case 'r': out->push_back('\r'); break;
          case 't': out->push_back('\t'); break;
          case 'a': out->push_back('\a'); break;
          case 'b': out->push_back('\b'); break;
          case 'f': out->push_back('\f'); break;
          case 'v': out->push_back('\v'); break;
          case '\\': out->push_back('\\'); break;
          case '\'': out->push_back('\''); break;
          case '"': out->push_back('"'); break;
          case '?': out->push_back('?'); break;
          case 'x':
          case 'X': {
            int code = 0;
            int digits = 0;
            while (pos_ < text_.size() && digits < 2) {
              const char h = text_[pos_];
              int v = -1;
              if (h >= '0' && h <= '9') v = h - '0';
              else if (h >= 'a' && h <= 'f') v = h - 'a' + 10;
              else if (h >= 'A' && h <= 'F') v = h - 'A' + 10;
              if (v < 0) break;
              code = code * 16 + v;
              ++pos_;
              ++digits;
            }
            if (digits == 0) return false;
            out->push_back(static_cast<char>(code));
            break;
          }
          default:
            if (esc >= '0' && esc <= '7') {
              int code = esc - '0';
              int digits = 1;
              while (pos_ < text_.size() && digits < 3) {
                const char o = text_[pos_];
                if (o < '0' || o > '7') break;
                code = code * 8 + (o - '0');
                ++pos_;
                ++digits;
              }
              out->push_back(static_cast<char>(code));
            } else {
              return false;
            }
            break;
        }
      }
    }
    return true;
  }

 private:
  void SkipSpace() {
    while (pos_ < text_.size()) {
      const char c = text_[pos_];
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == ',') {
        ++pos_;
      } else if (c == '#') {
        while (pos_ < text_.size() && text_[pos_] != '\n') ++pos_;
      } else {
        break;
      }
    }
  }

  std::string_view text_;
  size_t pos_ = 0;
};

// ---------------------------------------------------- 数と bool の読み取り

inline bool TextParseInt64(std::string_view token, int64_t* out) {
  if (token.empty()) return false;
  bool negative = false;
  size_t i = 0;
  if (token[0] == '-' || token[0] == '+') {
    negative = token[0] == '-';
    i = 1;
  }
  int base = 10;
  if (token.size() > i + 1 && token[i] == '0') {
    if (token[i + 1] == 'x' || token[i + 1] == 'X') {
      base = 16;
      i += 2;
    } else if (token[i + 1] == '0') {
      // 先頭が 0 なら 8 進（"0" だけは 10 進の 0）。
      if (token.size() > i + 2 || token[i + 1] != '0') {
        base = 8;
        i += 1;
      }
    }
  }
  if (i >= token.size()) return false;
  uint64_t value = 0;
  for (; i < token.size(); ++i) {
    const char c = token[i];
    int digit = -1;
    if (c >= '0' && c <= '9') digit = c - '0';
    else if (base == 16 && c >= 'a' && c <= 'f') digit = c - 'a' + 10;
    else if (base == 16 && c >= 'A' && c <= 'F') digit = c - 'A' + 10;
    if (digit < 0 || digit >= base) return false;
    value = value * static_cast<uint64_t>(base) + static_cast<uint64_t>(digit);
  }
  *out = negative ? -static_cast<int64_t>(value) : static_cast<int64_t>(value);
  return true;
}

inline bool TextParseUInt64(std::string_view token, uint64_t* out) {
  int64_t signed_value = 0;
  if (token.empty() || token[0] == '-') return false;
  if (!TextParseInt64(token, &signed_value)) return false;
  *out = static_cast<uint64_t>(signed_value);
  return true;
}

inline bool TextParseDouble(std::string_view token, double* out) {
  std::string text(token);
  // protobuf の text format は inf / -inf / nan をこの綴りで書く。
  if (text == "inf" || text == "Infinity" || text == "infinity") {
    *out = std::numeric_limits<double>::infinity();
    return true;
  }
  if (text == "-inf" || text == "-Infinity" || text == "-infinity") {
    *out = -std::numeric_limits<double>::infinity();
    return true;
  }
  if (text == "nan" || text == "NaN") {
    *out = std::numeric_limits<double>::quiet_NaN();
    return true;
  }
  char* end = nullptr;
  const double value = std::strtod(text.c_str(), &end);
  if (end == text.c_str() || *end != '\0') return false;
  *out = value;
  return true;
}

inline bool TextParseFloat(std::string_view token, float* out) {
  double value = 0;
  if (!TextParseDouble(token, &value)) return false;
  *out = static_cast<float>(value);
  return true;
}

inline bool TextParseBool(std::string_view token, bool* out) {
  if (token == "true" || token == "t" || token == "1") {
    *out = true;
    return true;
  }
  if (token == "false" || token == "f" || token == "0") {
    *out = false;
    return true;
  }
  return false;
}

}  // namespace nproto