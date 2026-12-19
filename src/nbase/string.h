// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// 文字列の道具。mozc が Abseil の strings から使っていた物を、nbase の名前で建て直した物。
//
// この見出しが引き受けるのは、繋ぐ（str_cat / str_append）、組む（str_format）、分ける（str_split）、
// 探す・置き換える（str_contains / str_replace_all）、切り落とす（strip_* / clipped_substr）、
// 数を読む（simple_atoi 系）、byte を文字にする（bytes_to_hex_string / chex_escape / c_unescape）。
//
// 決めた事：
//  - 返す型は std::string、見る型は string_view（= std::string_view）。nbase の中で string_view を
//    自前の型にしない。std と同じ物である事を型で示す。mozc の absl::string_view はそのまま置き換わる。
//  - 例外は使わない（-fno-exceptions）。数の読み取りも、escape の失敗も、bool か status で返す。
//  - locale を見ない。ascii_* は ASCII の範囲だけで判定する。simple_atod は '.' だけを小数点として読む。
//  - str_format は printf ではない。%d %s %c %x %X %o %g %v と、幅・0 詰め・精度だけを扱い、
//    位置指定（%1$s）と * は扱わない。書式の誤りは実行時に文字列として返す（例外を投げない）。
//    これは Abseil がコンパイル時に弾くのと違う。README に書いた。
#pragma once

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <map>
#include <ostream>
#include <source_location>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "nbase/status.h"

namespace nbase {

using string_view = std::string_view;

// ---------------------------------------------------------------------------
// ASCII の判定と変換
// ---------------------------------------------------------------------------
// 引数を unsigned char で受けるのは、負の char（0x80 以上）を渡された時に
// 表の外を読まないため。ASCII の外は全部 false を返し、変換はそのまま返す。
// ここが locale を見ない事が、simple_atod と str_format の小数点の扱いを決めている。

constexpr bool ascii_isascii(int c) { return c >= 0 && c <= 0x7f; }
constexpr bool ascii_isprint(int c) { return c >= 0x20 && c <= 0x7e; }
constexpr bool ascii_isspace(int c) {
  // C の isspace と同じ 6 文字。0x85 や 0xA0 は入れない（ASCII ではない）。
  return c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f' || c == '\r';
}
constexpr bool ascii_isdigit(int c) { return c >= '0' && c <= '9'; }
constexpr bool ascii_isxdigit(int c) {
  return ascii_isdigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}
constexpr bool ascii_isalpha(int c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}
constexpr bool ascii_isalnum(int c) { return ascii_isalpha(c) || ascii_isdigit(c); }
constexpr bool ascii_islower(int c) { return c >= 'a' && c <= 'z'; }
constexpr bool ascii_isupper(int c) { return c >= 'A' && c <= 'Z'; }
constexpr bool ascii_iscntrl(int c) { return (c >= 0 && c < 0x20) || c == 0x7f; }
constexpr bool ascii_isgraph(int c) { return c > 0x20 && c < 0x7f; }
constexpr bool ascii_ispunct(int c) { return ascii_isgraph(c) && !ascii_isalnum(c); }
constexpr bool ascii_isblank(int c) { return c == ' ' || c == '\t'; }

constexpr char ascii_tolower(int c) {
  return static_cast<char>(ascii_isupper(c) ? c - 'A' + 'a' : c);
}
constexpr char ascii_toupper(int c) {
  return static_cast<char>(ascii_islower(c) ? c - 'a' + 'A' : c);
}

inline void ascii_str_to_lower(std::string* s) {
  for (char& c : *s) c = ascii_tolower(static_cast<unsigned char>(c));
}
inline void ascii_str_to_upper(std::string* s) {
  for (char& c : *s) c = ascii_toupper(static_cast<unsigned char>(c));
}
inline std::string ascii_str_to_lower(string_view s) {
  std::string r(s);
  ascii_str_to_lower(&r);
  return r;
}
inline std::string ascii_str_to_upper(string_view s) {
  std::string r(s);
  ascii_str_to_upper(&r);
  return r;
}

namespace internal {

// 十六進の数字。bytes_to_hex_string と chex_escape が同じ表を使う。
inline constexpr char k_hex_digits[] = "0123456789abcdef";

inline int hex_value(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// 数の桁を積む緩衝。64 バイトあれば int64 と %g の 6 桁が収まる。
// 足りない時は to_chars が errc::value_too_large を返すので、その時は空にする（起きない）。
inline constexpr size_t k_number_buffer_size = 96;

// float を Abseil と同じ 6 桁有効数字の %g で書く。
// Abseil の SixDigitsToBuffer と同じ結果になる事を、無作為な bit 列 2 万個で確かめた
// （std::to_chars(general, 6) と一致した）。だから std::to_chars に任せる。
inline size_t format_double_six(double v, char* buf, size_t buf_size) {
  const auto r = std::to_chars(buf, buf + buf_size, v, std::chars_format::general, 6);
  if (r.ec != std::errc()) return 0;
  return static_cast<size_t>(r.ptr - buf);
}

// 整数を十進で書く。
template <typename T>
inline size_t format_integer(T v, char* buf, size_t buf_size) {
  const auto r = std::to_chars(buf, buf + buf_size, v);
  if (r.ec != std::errc()) return 0;
  return static_cast<size_t>(r.ptr - buf);
}

}  // namespace internal

// ---------------------------------------------------------------------------
// stringify_hook：Abseil の AbslStringify に当たる物
// ---------------------------------------------------------------------------
// mozc は
//     template <typename Sink>
//     friend void AbslStringify(Sink& sink, const X& x) { sink.Append(...); }
// の形で書き、str_cat / str_format("%v") / ログがそれを拾う。
// nbase でも同じ書き方を受け取れるようにする。名前だけ nbase の物（Stringify）になる。
//
// sink が満たすべき事：Append(string_view)、Append(const char*)、Append(char)。

// stringify_sink<S> は、std::string のような「append/push_back を持つ物」を
// Append(string_view) の口に合わせる包み。hook を書く側は Append だけを知っていればよい。
template <typename Sink>
struct stringify_sink {
  Sink* out;

  void Append(string_view s) {
    if constexpr (requires { out->append(s.data(), s.size()); }) {
      out->append(s.data(), s.size());
    } else {
      out->Append(s);
    }
  }
  void Append(const char* s) { Append(string_view(s)); }
  void Append(char c) {
    if constexpr (requires { out->push_back(c); }) {
      out->push_back(c);
    } else {
      out->Append(string_view(&c, 1));
    }
  }
};

// stringify_hook<T> は「その型に hook があるか」を表す concept。
//
// **二つの綴りを受ける。** mozc の source は上流の綴り `AbslStringify` で 19 箇所
// 書いている（composer/char_chunk.h など）。nbase が自分の綴り `Stringify` だけを
// 受けると、その 19 箇所が黙って「hook 無し」になり、ログに中身が出なくなる
// （組めるが動きが違う、いちばん見つけにくい壊れ方）。だから両方を見る。
//
// 名前を nbase の物に書き換えない理由：この hook は**型の側が書く**物で、
// nbase が代わりに書ける物ではない。呼ぶ側（mozc の型）に残るのは上流の綴りで、
// それは shim ではない（nbase がその名前の関数を置いているのではない）。
template <typename T>
concept stringify_hook_own = requires(std::string& out,
                                      stringify_sink<std::string>& sink,
                                      const T& value) {
  // sink は必ず左辺値で渡す。hook は Sink& で受けるので、一時オブジェクトでは束縛できない。
  { Stringify(sink, value) } -> std::same_as<void>;
};
template <typename T>
concept stringify_hook_absl = requires(std::string& out,
                                       stringify_sink<std::string>& sink,
                                       const T& value) {
  { AbslStringify(sink, value) } -> std::same_as<void>;
};

template <typename T>
concept stringify_hook = stringify_hook_own<T> || stringify_hook_absl<T>;

// T を文字列にする。hook があればそれを使い、無ければ数を文字にする。
// str_cat / str_join / str_format の %v はこの一段だけを見る。
template <typename T>
inline std::string stringify_to_string(const T& value) {
  if constexpr (stringify_hook<T>) {
    std::string out;
    stringify_sink<std::string> sink{&out};
    if constexpr (stringify_hook_own<T>) {
      Stringify(sink, value);
    } else {
      AbslStringify(sink, value);
    }
    return out;
  } else if constexpr (std::is_same_v<T, bool>) {
    return value ? "true" : "false";
  } else if constexpr (std::is_enum_v<T>) {
    return std::to_string(static_cast<long long>(
        static_cast<std::make_signed_t<std::underlying_type_t<T>>>(value)));
  } else if constexpr (std::is_same_v<T, char>) {
    return std::string(1, value);
  } else if constexpr (std::is_convertible_v<const T&, string_view>) {
    return std::string(string_view(value));
  } else if constexpr (std::is_floating_point_v<T>) {
    char buf[internal::k_number_buffer_size];
    const size_t n = internal::format_double_six(static_cast<double>(value), buf, sizeof(buf));
    return std::string(buf, n);
  } else if constexpr (std::is_integral_v<T>) {
    char buf[internal::k_number_buffer_size];
    const size_t n = internal::format_integer(value, buf, sizeof(buf));
    return std::string(buf, n);
  } else {
    // hook も数も無い型。ここへ来たら呼ぶ側の誤りだが、例外は投げない。
    return std::string();
  }
}

namespace internal {

// str_cat の引数一つ分。Abseil の AlphaNum に当たる。
// 作った時に文字列を作らず、指すか、自分の緩衝に書くかだけをする。
//
// ポインタを持つのは、str_cat が引数の寿命を越えて保持しない事が前提。
// 呼ぶ側は str_cat(a, b, c) の引数としてしか作らない。


// 型の名前（operator<< を持たない型を書く時に使う）。RTTI を使わないので、
// この関数の名前（std::source_location の function_name。テンプレートの引数を含む）から読む。
template <typename T>
inline string_view typeid_name() {
  constexpr string_view pretty = std::source_location::current().function_name();
  constexpr string_view key = "T = ";
  const size_t at = pretty.find(key);
  if (at == string_view::npos) return "?";
  const size_t from = at + key.size();
  const size_t to = pretty.find_first_of(";]", from);
  return pretty.substr(from, to == string_view::npos ? string_view::npos : to - from);
}

// operator<< で書ける型を文字列にする。書けない型は、型の名前を書く（値を偽らない）。
// 上の最後の受け口が使う。
template <typename T>
inline std::string describe_unknown(const T& v) {
  if constexpr (requires(std::ostream& os, const T& x) { os << x; }) {
    std::ostringstream os;
    os << v;
    return os.str();
  } else {
    return std::string("<") + typeid_name<T>() + ">";
  }
}

class alpha_num {
 public:
  alpha_num(string_view s) : piece_(s) {}  // NOLINT: 意図した暗黙変換
  alpha_num(const char* s)                 // NOLINT
      : piece_(s == nullptr ? string_view() : string_view(s)) {}
  alpha_num(const std::string& s) : piece_(s) {}  // NOLINT

  alpha_num(char c)  // NOLINT
      : piece_(buf_, 1) {
    buf_[0] = c;
  }
  alpha_num(bool b)  // NOLINT
      : piece_(b ? "1" : "0") {}

  // 整数はすべてこの一つで受ける。bool と char は上で先に受けるので、
  // ここへ来る整数は数として書く。
  template <typename T>
    requires(std::is_integral_v<T> && !std::is_same_v<T, bool> &&
             !std::is_same_v<T, char>)
  alpha_num(T v)  // NOLINT
      : piece_(buf_, format_integer(v, buf_, sizeof(buf_))) {}

  // status は "CODE: message" として書く。上流の mozc は absl::StrCat に absl::Status を
  // 直接渡す（Abseil の AlphaNum が Status を受ける）。nbase の status も同じ所で受ける。
  alpha_num(const nbase::status& s)  // NOLINT
      : owned_(s.to_string()), piece_(owned_) {}

  // 列挙はその下の整数として書く。Abseil の AlphaNum も同じ所を受ける。
  // この受け口が無いと、列挙の値が bool と整数の両方へ成れて曖昧になる
  // （LOG の CHECK_EQ が列挙を繋ごうとして踏んだ）。
  template <typename T>
    requires(std::is_enum_v<T>)
  alpha_num(T v)  // NOLINT
      : piece_(buf_,
               format_integer(static_cast<std::underlying_type_t<T>>(v), buf_,
                              sizeof(buf_))) {}

  alpha_num(float f)   // NOLINT
      : piece_(buf_, format_double_six(f, buf_, sizeof(buf_))) {}
  alpha_num(double f)  // NOLINT
      : piece_(buf_, format_double_six(f, buf_, sizeof(buf_))) {}

  template <typename T>
    requires(stringify_hook<T> && !std::is_convertible_v<const T&, string_view>)
  alpha_num(const T& v)  // NOLINT
      : owned_(stringify_to_string(v)), piece_(owned_) {}

  // str_cat が直接呼ぶ道も、二つの綴りを見る（stringify_to_string が中で分ける）。


  // 最後の受け口：上のどれでもない型。mozc は CHECK_EQ / DCHECK_NE に、文字列でも数でも
  // 列挙でもなく、operator<< も持たない型を渡す（converter/immutable_converter.cc:691 の
  // DCHECK_NE(it, end()) の反復子）。上流の Abseil もそれを書式にできないが、DCHECK は
  // リリースで中身が組み立てられないので通っていた。nbase では **どの型でも受けて**、
  // operator<< があればそれを、無ければ型の名前を書く。こうすると、その式が組めるだけでなく、
  // DCHECK が表に出た時に「何と何を比べたか」が読める。
  template <typename T>
    requires(!stringify_hook<T> && !std::is_convertible_v<const T&, string_view> &&
             !std::is_enum_v<T> && !std::is_arithmetic_v<T> &&
             !std::is_pointer_v<T>)
  alpha_num(const T& v)  // NOLINT
      : owned_(describe_unknown(v)), piece_(owned_) {}

  string_view piece() const { return piece_; }

 private:
  // 数と hook の結果を置く場所。piece_ がここを指す事がある。
  char buf_[k_number_buffer_size] = {};
  std::string owned_;
  string_view piece_;
};

}  // namespace internal

// ---------------------------------------------------------------------------
// str_cat / str_append
// ---------------------------------------------------------------------------
// 引数を全部繋いだ std::string を返す。区切りは無い（区切りが要るなら str_join）。
//
// Abseil との違い：Abseil の StrCat は char を受け取らない（AlphaNum(char) が delete されている）。
// nbase は受ける。mozc の移植で 'x' を繋ぐ所をいちいち std::string(1, c) に直さずに済む。
// bool は "1"/"0"（Abseil と同じ）。enum は下の整数（Abseil と同じ）。

inline size_t str_cat_size() { return 0; }
inline void str_cat_append(std::string*) {}

template <typename... Args>
inline size_t str_cat_size(const Args&... args) {
  const internal::alpha_num pieces[]{internal::alpha_num(args)...};
  size_t total = 0;
  for (const auto& piece : pieces) total += piece.piece().size();
  return total;
}

template <typename... Args>
inline void str_cat_append(std::string* out, const Args&... args) {
  const internal::alpha_num pieces[]{internal::alpha_num(args)...};
  for (const auto& piece : pieces) {
    const string_view s = piece.piece();
    out->append(s.data(), s.size());
  }
}

template <typename... Args>
inline std::string str_cat(const Args&... args) {
  if constexpr (sizeof...(Args) == 0) {
    return std::string();
  } else if constexpr (sizeof...(Args) == 1) {
    // 引数一つなら、大きさを数え直さずに一度で作る。
    const internal::alpha_num piece(args...);
    return std::string(piece.piece());
  } else {
    std::string out;
    out.reserve(str_cat_size(args...));
    str_cat_append(&out, args...);
    return out;
  }
}

// 既にある文字列へ足す。str_append(&s, a, b) の形。
template <typename... Args>
inline void str_append(std::string* out, const Args&... args) {
  if constexpr (sizeof...(Args) > 0) {
    const internal::alpha_num pieces[]{internal::alpha_num(args)...};
    size_t extra = 0;
    for (const auto& piece : pieces) extra += piece.piece().size();
    out->reserve(out->size() + extra);
    for (const auto& piece : pieces) {
      const string_view s = piece.piece();
      out->append(s.data(), s.size());
    }
  }
}

// ---------------------------------------------------------------------------
// str_join
// ---------------------------------------------------------------------------
// 範囲の要素を区切りで繋ぐ。formatter を渡さない時は、str_cat と同じ規則で要素を文字にする。
//
// formatter は void(std::string*, const T&) を満たす物なら何でもよい。
// std::ostream の operator<< を使う形（Abseil の StreamFormatter に当たる）は
// stream_formatter() として置いた。
//
// Abseil との違い：Abseil は map を StrJoin(map, ",") に渡すとコンパイルが通らない
// （AlphaNum に pair の受け口が無い）。nbase も同じで、pair を繋ぐ時は formatter を渡す。
// README の齟齬の一覧を見よ。

namespace internal {

// 要素一つを書く既定の規則。
template <typename T>
inline void default_join_element(std::string* out, const T& v) {
  const alpha_num piece(v);
  out->append(piece.piece().data(), piece.piece().size());
}

}  // namespace internal

// 範囲の要素を区切りで繋ぐ（formatter 付き）。
template <typename Range, typename Formatter>
inline std::string str_join(const Range& range, string_view sep, Formatter formatter) {
  std::string out;
  bool first = true;
  for (const auto& element : range) {
    if (!first) out.append(sep.data(), sep.size());
    first = false;
    formatter(&out, element);
  }
  return out;
}

// 範囲の要素を区切りで繋ぐ（既定の書式）。
template <typename Range>
inline std::string str_join(const Range& range, string_view sep) {
  std::string out;
  bool first = true;
  for (const auto& element : range) {
    if (!first) out.append(sep.data(), sep.size());
    first = false;
    internal::default_join_element(&out, element);
  }
  return out;
}

// 初期化子リスト版。str_join({"a", "b"}, ",") の形。
template <typename T>
inline std::string str_join(std::initializer_list<T> list, string_view sep) {
  std::string out;
  bool first = true;
  for (const T& element : list) {
    if (!first) out.append(sep.data(), sep.size());
    first = false;
    internal::default_join_element(&out, element);
  }
  return out;
}

template <typename T, typename Formatter>
inline std::string str_join(std::initializer_list<T> list, string_view sep,
                            Formatter formatter) {
  std::string out;
  bool first = true;
  for (const T& element : list) {
    if (!first) out.append(sep.data(), sep.size());
    first = false;
    formatter(&out, element);
  }
  return out;
}

// std::ostream の operator<< で要素を書く formatter。Abseil の StreamFormatter に当たる。
// 戻り値は「std::string* と const T& を受ける」呼び出し可能な物。
inline auto stream_formatter() {
  return [](std::string* out, const auto& v) {
    std::ostringstream os;
    os << v;
    out->append(os.str());
  };
}

// ---------------------------------------------------------------------------
// str_contains / 接頭辞・接尾辞
// ---------------------------------------------------------------------------
// mozc は absl::StrContains を 24 箇所で使う。中身は string_view::find そのもの。
// 接頭辞・接尾辞（Abseil の match.h）も、見出しを増やさない為にここへ置く。

inline bool str_contains(string_view haystack, string_view needle) {
  return haystack.find(needle) != string_view::npos;
}
inline bool str_contains(string_view haystack, char needle) {
  return haystack.find(needle) != string_view::npos;
}

inline bool starts_with(string_view text, string_view prefix) {
  return text.size() >= prefix.size() && text.substr(0, prefix.size()) == prefix;
}
inline bool ends_with(string_view text, string_view suffix) {
  return text.size() >= suffix.size() &&
         text.substr(text.size() - suffix.size()) == suffix;
}
inline bool starts_with_ignore_case(string_view text, string_view prefix) {
  if (text.size() < prefix.size()) return false;
  for (size_t i = 0; i < prefix.size(); ++i) {
    if (ascii_tolower(static_cast<unsigned char>(text[i])) !=
        ascii_tolower(static_cast<unsigned char>(prefix[i]))) {
      return false;
    }
  }
  return true;
}
inline bool ends_with_ignore_case(string_view text, string_view suffix) {
  if (text.size() < suffix.size()) return false;
  return starts_with_ignore_case(text.substr(text.size() - suffix.size()), suffix);
}
inline bool equals_ignore_case(string_view a, string_view b) {
  if (a.size() != b.size()) return false;
  return starts_with_ignore_case(a, b);
}

// ---------------------------------------------------------------------------
// str_replace_all
// ---------------------------------------------------------------------------
// 与えた対応表の左辺を、元の文字列に対して一度だけ走査して置き換える。
//
// 決めた事（Abseil と同じ。実物を動かして確かめた）：
//  - 走査は元の文字列の左から右へ一度だけ。置き換えた結果をもう一度置き換えない
//    （"a"→"b", "b"→"c" で "ab" は "bc" になる。"cc" にはならない）。
//  - 同じ位置で複数の左辺が合う時は、先に見付かった物を使う。
//    "aa"→"b" を "aaa" に当てると "ba"（"aa" が先に合い、残りの "a" はそのまま）。
//  - 空の左辺は無視する（無限に一致してしまうため）。
//  - 表に無い文字はそのまま。
//
// Abseil との違い：Abseil は std::map<string_view, string_view> を受けると
// キーの辞書順で先に合う物を選ぶ。nbase は渡された順（initializer_list の順）で選ぶ。
// 重なる左辺を入れる呼び方は、この違いが出る。README に書いた。

inline std::string str_replace_all(
    string_view text, const std::vector<std::pair<std::string, std::string>>& replacements) {
  std::string out;
  out.reserve(text.size());
  size_t i = 0;
  while (i < text.size()) {
    bool replaced = false;
    for (const auto& [from, to] : replacements) {
      if (from.empty()) continue;
      if (text.size() - i >= from.size() &&
          std::memcmp(text.data() + i, from.data(), from.size()) == 0) {
        out.append(to);
        i += from.size();
        replaced = true;
        break;
      }
    }
    if (!replaced) {
      out.push_back(text[i]);
      ++i;
    }
  }
  return out;
}

inline std::string str_replace_all(
    string_view text,
    std::initializer_list<std::pair<std::string_view, std::string_view>> replacements) {
  std::vector<std::pair<std::string, std::string>> table;
  table.reserve(replacements.size());
  for (const auto& [from, to] : replacements) table.emplace_back(from, to);
  return str_replace_all(text, table);
}

inline std::string str_replace_all(
    string_view text, const std::map<std::string_view, std::string_view>& replacements) {
  std::vector<std::pair<std::string, std::string>> table;
  table.reserve(replacements.size());
  for (const auto& [from, to] : replacements) table.emplace_back(from, to);
  return str_replace_all(text, table);
}

// その場で置き換える形。Abseil の absl::StrReplaceAll(replacements, &text) に当たる。
//
// 引数の順が返す形と逆なのは Abseil のまま（表が先、文字列が後）。mozc はこの形を
// 使う（rewriter/collocation_util.cc、rewriter/calculator_rewriter.cc）。
// 戻り値は置き換えた箇所の数（Abseil と同じ）。
inline int str_replace_all(
    std::initializer_list<std::pair<std::string_view, std::string_view>> replacements,
    std::string* text) {
  const std::string before = *text;
  *text = str_replace_all(before, replacements);
  // 何箇所置き換えたかは、左辺が現れた回数の合計（Abseil の数え方に合わせる）。
  int count = 0;
  for (const auto& [from, to] : replacements) {
    if (from.empty()) continue;
    size_t pos = 0;
    while ((pos = before.find(std::string(from), pos)) != std::string::npos) {
      ++count;
      pos += from.size();
    }
  }
  return count;
}

inline int str_replace_all(
    const std::vector<std::pair<std::string, std::string>>& replacements,
    std::string* text) {
  const std::string before = *text;
  *text = str_replace_all(before, replacements);
  int count = 0;
  for (const auto& [from, to] : replacements) {
    if (from.empty()) continue;
    size_t pos = 0;
    while ((pos = before.find(from, pos)) != std::string::npos) {
      ++count;
      pos += from.size();
    }
  }
  return count;
}

// ---------------------------------------------------------------------------
// 切り落とす
// ---------------------------------------------------------------------------

// ASCII の空白を前後から落とす。落とす物は ascii_isspace の 6 文字だけ。
inline string_view strip_ascii_whitespace(string_view s) {
  size_t begin = 0;
  while (begin < s.size() && ascii_isspace(static_cast<unsigned char>(s[begin]))) ++begin;
  size_t end = s.size();
  while (end > begin && ascii_isspace(static_cast<unsigned char>(s[end - 1]))) --end;
  return s.substr(begin, end - begin);
}

inline string_view strip_leading_ascii_whitespace(string_view s) {
  size_t begin = 0;
  while (begin < s.size() && ascii_isspace(static_cast<unsigned char>(s[begin]))) ++begin;
  return s.substr(begin);
}

inline string_view strip_trailing_ascii_whitespace(string_view s) {
  size_t end = s.size();
  while (end > 0 && ascii_isspace(static_cast<unsigned char>(s[end - 1]))) --end;
  return s.substr(0, end);
}

// cutset に含まれる文字を前後から落とす。Abseil にはこの口が無い（今の Abseil から消えた）。
// nbase では要るので建てた。ASCII の範囲だけで見る。
inline string_view strip(string_view s, string_view cutset) {
  size_t begin = 0;
  while (begin < s.size() && cutset.find(s[begin]) != string_view::npos) ++begin;
  size_t end = s.size();
  while (end > begin && cutset.find(s[end - 1]) != string_view::npos) --end;
  return s.substr(begin, end - begin);
}

// 接頭辞を落とす。合わなければ元のまま返す。
inline string_view strip_prefix(string_view s, string_view prefix) {
  if (starts_with(s, prefix)) s.remove_prefix(prefix.size());
  return s;
}
inline string_view strip_suffix(string_view s, string_view suffix) {
  if (ends_with(s, suffix)) s.remove_suffix(suffix.size());
  return s;
}
// 落とせたかを返す形。失敗した時は s を変えない。
inline bool consume_prefix(string_view* s, string_view prefix) {
  if (!starts_with(*s, prefix)) return false;
  s->remove_prefix(prefix.size());
  return true;
}
inline bool consume_suffix(string_view* s, string_view suffix) {
  if (!ends_with(*s, suffix)) return false;
  s->remove_suffix(suffix.size());
  return true;
}

// 部分文字列を安全に切り出す。pos が大きさ以上なら空、len が残りを越えたら残り全部。
// Abseil の ClippedSubstr と同じ（substr との違いは、範囲外で例外を投げない事）。
inline string_view clipped_substr(string_view s, size_t pos, size_t len) {
  if (pos >= s.size()) return string_view(s.data() + s.size(), 0);
  return s.substr(pos, len);
}
inline string_view clipped_substr(string_view s, size_t pos) {
  return clipped_substr(s, pos, string_view::npos);
}

// ---------------------------------------------------------------------------
// 数の読み取り
// ---------------------------------------------------------------------------
// どれも「読めたか」を bool で返し、読めた所までを out に入れる。
// 例外を投げない。locale を見ない。前後の ASCII 空白は落としてから読む（Abseil と同じ）。
//
// Abseil と同じ約束：
//  - simple_atoi / simple_hex_atoi は前後の空白を許し、符号を許し（符号無しの型は '+' だけ）、
//    '0x' の接頭辞は simple_hex_atoi だけが許す（十進では "0x10" は読めない）。
//  - 読み切れない残り（"12x" の "x"）があれば false。但し out には読めた所までが入る。
//  - 桁が溢れたら false。out にはその型の端（符号付きなら符号に応じた端）が入る。
//  - 空文字と空白だけは false。

namespace internal {

// 十進と十六進の共通の読み取り。base は 10 か 16。
// 累積は unsigned long long で行い、端を越えたら止める（int64 の最小も正しく扱える）。
template <typename T>
inline bool parse_int(string_view s, int base, T* out) {
  static_assert(std::is_integral_v<T>, "整数だけを受ける");
  size_t i = 0;
  bool negative = false;
  if (i < s.size() && (s[i] == '+' || s[i] == '-')) {
    if (s[i] == '-') {
      // 符号無しの型は '-' を受け取らない。
      if constexpr (std::is_unsigned_v<T>) {
        return false;
      } else {
        negative = true;
      }
    }
    ++i;
  }
  if (base == 16 && i + 1 < s.size() && s[i] == '0' &&
      (s[i + 1] == 'x' || s[i + 1] == 'X')) {
    i += 2;
  }
  if (i >= s.size()) return false;

  constexpr unsigned long long k_type_max =
      static_cast<unsigned long long>(std::numeric_limits<T>::max());
  // 端の大きさ。負なら「最小の絶対値」まで許す。
  const unsigned long long limit =
      negative ? (std::is_signed_v<T> ? k_type_max + 1ULL : 0ULL) : k_type_max;

  unsigned long long acc = 0;
  bool any = false;
  for (; i < s.size(); ++i) {
    const int d = hex_value(s[i]);
    if (d < 0 || d >= base) break;
    if (acc > (limit - static_cast<unsigned long long>(d)) /
                  static_cast<unsigned long long>(base)) {
      // 溢れ。端に丸めて false。Abseil と同じく、部分結果ではなく端を残す。
      if constexpr (std::is_signed_v<T>) {
        *out = negative ? std::numeric_limits<T>::min() : std::numeric_limits<T>::max();
      } else {
        *out = std::numeric_limits<T>::max();
      }
      return false;
    }
    acc = acc * static_cast<unsigned long long>(base) + static_cast<unsigned long long>(d);
    any = true;
  }
  if (!any) return false;
  *out = negative ? static_cast<T>(0ULL - acc) : static_cast<T>(acc);
  return i == s.size();
}

// 範囲外の値が「溢れ」か「零への丸め落ち」かを見る。
// long double でも読めない程の値なので、指数の符号と大きさだけで決める（この道は稀）。
// 十進なら 'e' の指数、十六進なら 'p' の指数を見る。
inline bool out_of_range_is_overflow(string_view body) {
  // 指数の印を後ろから探す。仮数に 'e' や 'p' は現れない。
  size_t marker = string_view::npos;
  for (size_t i = body.size(); i > 0; --i) {
    const char c = body[i - 1];
    if (c == 'e' || c == 'E' || c == 'p' || c == 'P') {
      marker = i - 1;
      break;
    }
  }
  if (marker == string_view::npos) {
    // 指数が無いのに範囲外になるのは、桁が極端に多い時だけ。小数点の位置で決める。
    const size_t dot = body.find('.');
    const size_t integer_digits = dot == string_view::npos ? body.size() : dot;
    return integer_digits > 308;
  }
  // 指数の値を読む（符号付き）。
  size_t i = marker + 1;
  bool negative_exponent = false;
  if (i < body.size() && (body[i] == '+' || body[i] == '-')) {
    negative_exponent = (body[i] == '-');
    ++i;
  }
  long long exponent = 0;
  for (; i < body.size() && ascii_isdigit(body[i]); ++i) {
    if (exponent < 1000000) exponent = exponent * 10 + (body[i] - '0');
  }
  // 十六進の指数は二進の桁なので、境界が違う（double は 2^1024 まで）。
  const bool is_hex = (body[marker] == 'p' || body[marker] == 'P');
  const long long limit = is_hex ? 1024 : 309;
  return negative_exponent ? false : exponent >= limit;
}

}  // namespace internal

template <typename T>
inline bool simple_atoi(string_view str, T* out) {
  static_assert(std::is_integral_v<T>, "simple_atoi は整数だけを受ける");
  *out = 0;
  const string_view s = strip_ascii_whitespace(str);
  if (s.empty()) return false;
  return internal::parse_int(s, 10, out);
}

template <typename T>
inline bool simple_hex_atoi(string_view str, T* out) {
  static_assert(std::is_integral_v<T>, "simple_hex_atoi は整数だけを受ける");
  *out = 0;
  const string_view s = strip_ascii_whitespace(str);
  if (s.empty()) return false;
  return internal::parse_int(s, 16, out);
}

// 浮動小数。Abseil の SimpleAtod と同じで、'0x' の十六進浮動小数（"0x1p3"）も読む。
// std::from_chars の hex は '0x' を自分で食べないので、接頭辞を落としてから渡す。
//
// 溢れた時は infinity を返す（Abseil と同じ。from_chars は max を返すので、そこだけ違う）。
inline bool simple_atod(string_view str, double* out) {
  *out = 0.0;
  string_view s = strip_ascii_whitespace(str);
  if (s.empty()) return false;
  // from_chars は先頭の '+' を受け取らない。Abseil は受けるので、ここで落とす。
  // 但し "+-0" を許さない為に、'+' の次が空か '-' なら失敗にする。
  if (s[0] == '+') {
    s.remove_prefix(1);
    if (s.empty() || s[0] == '-') return false;
  }
  std::chars_format format = std::chars_format::general;
  string_view body = s;
  // 十六進の浮動小数。'0x' を落として hex で読む。
  if (body.size() > 2 && body[0] == '0' && (body[1] == 'x' || body[1] == 'X')) {
    body.remove_prefix(2);
    format = std::chars_format::hex;
  }
  double value = 0.0;
  const auto result = std::from_chars(body.data(), body.data() + body.size(), value, format);
  if (result.ec == std::errc::invalid_argument) return false;
  if (result.ptr != body.data() + body.size()) {
    // 読み切れていない。但し out には読めた所までを入れる（Abseil と同じ）。
    *out = value;
    return false;
  }
  if (result.ec == std::errc::result_out_of_range) {
    // 範囲外。Abseil はここを「読めた」として返し、溢れは無限大、零への丸め落ちは 0 にする。
    //
    // std::from_chars は範囲外の時 value を書き換えない（libstdc++ 16 で確認）ので、
    // 自分で向きを決める。先ず long double で読み直す。long double の範囲に収まっていれば、
    // その大きさで溢れか丸め落ちかが分かる（double の範囲は long double より狭い）。
    // ここだけ strtold を使う（規則を一つ増やす）。libc++ の from_chars は浮動小数点の
    // long double を受ける版がまだ無く（hand の double だけ）、ここで from_chars を呼ぶと
    // 組めない。この道は「範囲外だった値の向きを知る」為だけなので、strtold で足りる。
    // 文字列の終わりは自分で見る（許す形は from_chars の時と同じ）。
    std::string narrow(body);
    char* end = nullptr;
    const long double wide = std::strtold(narrow.c_str(), &end);
    const bool negative = !body.empty() && body[0] == '-';
    if (end == narrow.c_str() + narrow.size()) {
      if (wide > static_cast<long double>(std::numeric_limits<double>::max()) ||
          wide < -static_cast<long double>(std::numeric_limits<double>::max())) {
        *out = negative ? -std::numeric_limits<double>::infinity()
                        : std::numeric_limits<double>::infinity();
      } else {
        // 零への丸め落ち。符号は元の文字列の物を残す（"-1e-400" は -0 になる）。
        *out = negative ? -0.0 : 0.0;
      }
    } else {
      // long double でも範囲外。指数の向きだけで決める（溢れか、限りなく小さいか）。
      *out = internal::out_of_range_is_overflow(body)
                 ? (negative ? -std::numeric_limits<double>::infinity()
                             : std::numeric_limits<double>::infinity())
                 : (negative ? -0.0 : 0.0);
    }
    return true;
  }
  *out = value;
  return true;
}

// 真偽。Abseil の SimpleAtob と同じ語彙。"true"/"t"/"yes"/"y"/"1" と
// "false"/"f"/"no"/"n"/"0" を大文字小文字を問わず受ける。
inline bool simple_atob(string_view str, bool* out) {
  if (equals_ignore_case(str, "true") || equals_ignore_case(str, "t") ||
      equals_ignore_case(str, "yes") || equals_ignore_case(str, "y") ||
      equals_ignore_case(str, "1")) {
    *out = true;
    return true;
  }
  if (equals_ignore_case(str, "false") || equals_ignore_case(str, "f") ||
      equals_ignore_case(str, "no") || equals_ignore_case(str, "n") ||
      equals_ignore_case(str, "0")) {
    *out = false;
    return true;
  }
  return false;
}

// ---------------------------------------------------------------------------
// byte と文字の間
// ---------------------------------------------------------------------------

// byte 列を十六進の小文字にする。"\x00\x01\xab\xff" → "0001abff"。
// 区切りは入れない（Abseil と同じ）。読む側は二文字ずつ。
inline std::string bytes_to_hex_string(string_view bytes) {
  std::string out;
  out.resize(bytes.size() * 2);
  for (size_t i = 0; i < bytes.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(bytes[i]);
    out[2 * i] = internal::k_hex_digits[c >> 4];
    out[2 * i + 1] = internal::k_hex_digits[c & 0x0f];
  }
  return out;
}

// C の文字列リテラルとして通用する形に escape する（十六進）。
// 印字できない byte は \xNN、改行・復帰・タブ・引用符・逆斜線は短い形。
// 但し、\xNN の直後に十六進の数字が来ると C がそれを桁として読むので、その数字も escape する
// （Abseil の CEscapeInternal と同じ規則）。
//
// utf8_safe を true にすると 0x80 以上の byte をそのまま通す（UTF-8 の多バイトを壊さない）。
inline std::string chex_escape_internal(string_view src, bool utf8_safe) {
  std::string dest;
  dest.reserve(src.size() + src.size() / 4);
  bool last_hex_escape = false;
  for (char ch : src) {
    bool is_hex_escape = false;
    switch (ch) {
      case '\n': dest.append("\\n"); break;
      case '\r': dest.append("\\r"); break;
      case '\t': dest.append("\\t"); break;
      case '\"': dest.append("\\\""); break;
      case '\'': dest.append("\\'"); break;
      case '\\': dest.append("\\\\"); break;
      default: {
        const unsigned char uc = static_cast<unsigned char>(ch);
        if ((!utf8_safe || uc < 0x80) &&
            (!ascii_isprint(uc) || (last_hex_escape && ascii_isxdigit(uc)))) {
          dest.append("\\x");
          dest.push_back(internal::k_hex_digits[uc >> 4]);
          dest.push_back(internal::k_hex_digits[uc & 0x0f]);
          is_hex_escape = true;
        } else {
          dest.push_back(ch);
        }
        break;
      }
    }
    last_hex_escape = is_hex_escape;
  }
  return dest;
}

inline std::string chex_escape(string_view src) { return chex_escape_internal(src, false); }
inline std::string utf8_safe_chex_escape(string_view src) {
  return chex_escape_internal(src, true);
}

// C の escape を戻す。戻せない escape（\q など）があれば false を返し、out は途中まで。
// 扱う物：\n \r \t \a \b \f \v \\ \' \" \? \0〜\777（八進）\xNN（十六進）。
// Abseil の CUnescape と同じ範囲。
inline bool c_unescape(string_view src, std::string* dest) {
  dest->clear();
  dest->reserve(src.size());
  size_t i = 0;
  while (i < src.size()) {
    if (src[i] != '\\') {
      dest->push_back(src[i]);
      ++i;
      continue;
    }
    ++i;
    if (i >= src.size()) return false;  // 末尾の逆斜線
    const char c = src[i++];
    switch (c) {
      case 'n': dest->push_back('\n'); break;
      case 'r': dest->push_back('\r'); break;
      case 't': dest->push_back('\t'); break;
      case 'a': dest->push_back('\a'); break;
      case 'b': dest->push_back('\b'); break;
      case 'f': dest->push_back('\f'); break;
      case 'v': dest->push_back('\v'); break;
      case '\\': dest->push_back('\\'); break;
      case '\'': dest->push_back('\''); break;
      case '\"': dest->push_back('\"'); break;
      case '\?': dest->push_back('\?'); break;
      case 'x': {
        // 十六進は 1 桁以上 2 桁まで（Abseil と同じ）。
        int value = 0;
        int digits = 0;
        while (digits < 2 && i < src.size()) {
          const int d = internal::hex_value(src[i]);
          if (d < 0) break;
          value = value * 16 + d;
          ++i;
          ++digits;
        }
        if (digits == 0) return false;
        dest->push_back(static_cast<char>(value));
        break;
      }
      default: {
        if (c >= '0' && c <= '7') {
          // 八進は 1 桁以上 3 桁まで。
          int value = c - '0';
          int digits = 1;
          while (digits < 3 && i < src.size() && src[i] >= '0' && src[i] <= '7') {
            value = value * 8 + (src[i] - '0');
            ++i;
            ++digits;
          }
          dest->push_back(static_cast<char>(value));
        } else {
          return false;
        }
        break;
      }
    }
  }
  return true;
}

inline std::string c_unescape_or_empty(string_view src) {
  std::string out;
  if (!c_unescape(src, &out)) return std::string();
  return out;
}

// ---------------------------------------------------------------------------
// str_split
// ---------------------------------------------------------------------------
// 文字列を区切りで分ける。返すのは「見るだけ」の範囲（split_view）で、必要になった時に
// vector へ写す。mozc は
//     for (absl::string_view line : absl::StrSplit(text, '\n')) ...
//     std::vector<std::string> v = absl::StrSplit(text, ',');
// の両方を書くので、両方を受ける。
//
// 区切りは char / string_view / const char* / by_any_char(sv) / by_string(sv) /
// max_splits(c, n) / max_splits(sv, n)。修飾は skip_empty() / allow_empty() /
// skip_whitespace() / max_splits(n)。
//
// 決めた事（Abseil と同じ。実物を動かして確かめた）：
//  - 既定は「空を残す」（allow_empty と同じ）。"," を "," で分けると {"", ""}。
//  - 空の入力は {""}（一つの空）。ただし string_view() のように data() が nullptr の時は {}。
//    これは Abseil の昔の振る舞いをそのまま引き継いだ物。
//  - skip_empty は空の断片だけを落とす。" " は残す。
//  - skip_whitespace は「前の空白を落として空になる断片」を落とす。残した断片は削らない。
//  - by_any_char("") と空の区切りは、一文字ずつに分ける（"abc" → "a","b","c"）。
//  - max_splits(n) は区切りの一致を n 回までにする。n=0 なら分けない（全体で一つ）。

namespace internal {

// 区切り。Find(text, pos) は、pos 以降で最初の区切りの位置を返す。
// 見付からなければ text.data() + text.size() を指す長さ 0 の view（Abseil と同じ約束）。
class delimiter_by_char {
 public:
  explicit delimiter_by_char(char c) : c_(c) {}
  string_view Find(string_view text, size_t pos) const {
    const size_t found = text.find(c_, pos);
    if (found == string_view::npos) return string_view(text.data() + text.size(), 0);
    return text.substr(found, 1);
  }

 private:
  char c_;
};

// 文字列の区切り。空の時は一文字ずつになる。
class delimiter_by_string {
 public:
  explicit delimiter_by_string(string_view s) : s_(s) {}
  string_view Find(string_view text, size_t pos) const {
    if (s_.empty()) {
      if (text.empty()) return string_view(text.data() + text.size(), 0);
      return string_view(text.data() + std::min(pos + 1, text.size()), 0);
    }
    const size_t found = text.find(s_, pos);
    if (found == string_view::npos) return string_view(text.data() + text.size(), 0);
    return text.substr(found, s_.size());
  }

 private:
  string_view s_;
};

// どれかの文字で切る。空の集合なら一文字ずつ（Abseil と同じ）。
class delimiter_by_any_char {
 public:
  explicit delimiter_by_any_char(string_view s) : s_(s) {}
  string_view Find(string_view text, size_t pos) const {
    if (s_.empty()) {
      if (text.empty()) return string_view(text.data() + text.size(), 0);
      return string_view(text.data() + std::min(pos + 1, text.size()), 0);
    }
    const size_t found = text.find_first_of(s_, pos);
    if (found == string_view::npos) return string_view(text.data() + text.size(), 0);
    return text.substr(found, 1);
  }

 private:
  string_view s_;
};

// 区切りの一致回数を制限する包み。limit 回まで通り、その後は「見付からない」を返す。
// count_ を mutable にするのは、Find が const でも数える為（split の反復子は
// const な split_view を通して区切りを呼ぶ）。
template <typename Delimiter>
class delimiter_max_splits {
 public:
  delimiter_max_splits(Delimiter delimiter, int limit)
      : delimiter_(delimiter), limit_(limit) {}
  string_view Find(string_view text, size_t pos) const {
    if (count_++ == limit_) return string_view(text.data() + text.size(), 0);
    return delimiter_.Find(text, pos);
  }

 private:
  Delimiter delimiter_;
  const int limit_;
  mutable int count_ = 0;
};

// 断片を残すかどうかの判定。
struct predicate_allow_empty {
  bool operator()(string_view) const { return true; }
};
struct predicate_skip_empty {
  bool operator()(string_view s) const { return !s.empty(); }
};
struct predicate_skip_whitespace {
  // 前の空白を落として空になる物だけを落とす。残した断片は削らない。
  // これが Abseil の SkipWhitespace と同じ（" a " は残り、" " は落ちる）。
  bool operator()(string_view s) const {
    return !strip_leading_ascii_whitespace(s).empty();
  }
};

// 区切りと判定をまとめて持つ範囲。反復子は前から一つずつ断片を作る。
template <typename Delimiter, typename Predicate>
class split_view {
 public:
  using value_type = string_view;

  split_view(string_view text, Delimiter delimiter, Predicate predicate)
      : text_(text), delimiter_(delimiter), predicate_(predicate) {}

  class iterator {
   public:
    using iterator_category = std::input_iterator_tag;
    using value_type = string_view;
    using difference_type = std::ptrdiff_t;
    using pointer = const string_view*;
    using reference = const string_view&;

    // 終端を表す反復子。
    iterator() : view_(nullptr), pos_(0), at_end_(true) {}
    iterator(const split_view* view, bool at_end)
        : view_(view), pos_(0), at_end_(at_end) {
      if (!at_end_) next();
    }

    reference operator*() const { return current_; }
    pointer operator->() const { return &current_; }

    iterator& operator++() {
      next();
      return *this;
    }
    iterator operator++(int) {
      iterator old(*this);
      next();
      return old;
    }

    friend bool operator==(const iterator& a, const iterator& b) {
      if (a.at_end_ || b.at_end_) return a.at_end_ == b.at_end_;
      return a.view_ == b.view_ && a.pos_ == b.pos_;
    }
    friend bool operator!=(const iterator& a, const iterator& b) { return !(a == b); }

   private:
    void next() {
      if (at_end_) return;
      // data() が nullptr の空文字列は「断片なし」にする（Abseil の古い振る舞い）。
      if (view_->text_.data() == nullptr) {
        at_end_ = true;
        return;
      }
      for (;;) {
        if (last_state_) {
          at_end_ = true;
          return;
        }
        const string_view text = view_->text_;
        const string_view d = view_->delimiter_.Find(text, pos_);
        if (d.data() == text.data() + text.size()) last_state_ = true;
        current_ = text.substr(pos_, static_cast<size_t>(d.data() - (text.data() + pos_)));
        pos_ += current_.size() + d.size();
        // 判定に落ちた断片は飛ばす。飛ばす先が尽きるまで繰り返す。
        if (view_->predicate_(current_)) return;
      }
    }

    const split_view* view_;
    size_t pos_;
    bool at_end_ = false;
    bool last_state_ = false;
    string_view current_;
  };

  iterator begin() const { return iterator(this, false); }
  iterator end() const { return iterator(this, true); }

  // std::vector<std::string> / std::vector<string_view> への変換。mozc はこの形で受ける。
  template <typename T>
    requires(std::is_constructible_v<T, string_view>)
  operator std::vector<T>() const {
    std::vector<T> out;
    for (string_view s : *this) out.emplace_back(s);
    return out;
  }

  // std::pair への変換。"a,b,c" を pair で受けると {"a", "b"}（残りは捨てる）。
  template <typename First, typename Second>
    requires(std::is_constructible_v<First, string_view> &&
             std::is_constructible_v<Second, string_view>)
  operator std::pair<First, Second>() const {
    string_view first, second;
    auto it = begin();
    if (it != end()) {
      first = *it;
      if (++it != end()) second = *it;
    }
    return {First(first), Second(second)};
  }

 private:
  string_view text_;
  Delimiter delimiter_;
  Predicate predicate_;
};

}  // namespace internal

// 修飾のタグ。どれも値を持たない型として使い、split_view の組み立てで意味を持つ。
struct skip_empty_t {};
struct allow_empty_t {};
struct skip_whitespace_t {};

inline constexpr skip_empty_t skip_empty() { return {}; }
inline constexpr allow_empty_t allow_empty() { return {}; }
inline constexpr skip_whitespace_t skip_whitespace() { return {}; }

// どれかの文字で切る。Abseil の ByAnyChar に当たる。
class by_any_char_t {
 public:
  explicit by_any_char_t(string_view s) : s_(s) {}
  string_view delimiters() const { return s_; }

 private:
  string_view s_;
};
inline by_any_char_t by_any_char(string_view s) { return by_any_char_t(s); }

// 文字列で切る。by_any_char と区別する為にある（長さ 1 でも文字列として扱う）。
class by_string_t {
 public:
  explicit by_string_t(string_view s) : s_(s) {}
  string_view delimiter() const { return s_; }

 private:
  string_view s_;
};
inline by_string_t by_string(string_view s) { return by_string_t(s); }

// 一致回数の制限（単独の修飾として使う）。
class max_splits_t {
 public:
  explicit max_splits_t(int n) : n_(n) {}
  int limit() const { return n_; }

 private:
  int n_;
};
inline max_splits_t max_splits(int n) { return max_splits_t(n); }

// 区切りと回数を一組で渡す形（max_splits(':', 1)）。戻り値は区切りとしても修飾としても使える。
template <typename Delimiter>
class delimited_max_splits_t {
 public:
  delimited_max_splits_t(Delimiter delimiter, int n) : delimiter_(delimiter), n_(n) {}
  Delimiter delimiter() const { return delimiter_; }
  int limit() const { return n_; }

 private:
  Delimiter delimiter_;
  int n_;
};
template <typename Delimiter>
inline delimited_max_splits_t<Delimiter> max_splits(Delimiter delimiter, int n) {
  return delimited_max_splits_t<Delimiter>(delimiter, n);
}

namespace internal {

// 最初の引数（区切り）を、Find を持つ具体的な型に写す。
inline delimiter_by_char resolve_delimiter(char c) { return delimiter_by_char(c); }
inline delimiter_by_string resolve_delimiter(string_view s) { return delimiter_by_string(s); }
inline delimiter_by_string resolve_delimiter(const char* s) { return delimiter_by_string(s); }
inline delimiter_by_any_char resolve_delimiter(by_any_char_t d) {
  return delimiter_by_any_char(d.delimiters());
}
inline delimiter_by_string resolve_delimiter(by_string_t d) {
  return delimiter_by_string(d.delimiter());
}
template <typename D>
inline delimiter_max_splits<decltype(resolve_delimiter(std::declval<D>()))>
resolve_delimiter(delimited_max_splits_t<D> d) {
  return delimiter_max_splits<decltype(resolve_delimiter(std::declval<D>()))>(
      resolve_delimiter(d.delimiter()), d.limit());
}

// 修飾を順に適用して split_view を作る。
template <typename D, typename P>
inline auto build_split(string_view text, D delimiter, P predicate) {
  return split_view<D, P>(text, delimiter, predicate);
}

template <typename D, typename P, typename Mod, typename... Rest>
inline auto build_split(string_view text, D delimiter, P predicate, Mod mod, Rest... rest) {
  using M = std::decay_t<Mod>;
  if constexpr (std::is_same_v<M, skip_empty_t>) {
    return build_split(text, delimiter, predicate_skip_empty(), rest...);
  } else if constexpr (std::is_same_v<M, allow_empty_t>) {
    return build_split(text, delimiter, predicate_allow_empty(), rest...);
  } else if constexpr (std::is_same_v<M, skip_whitespace_t>) {
    return build_split(text, delimiter, predicate_skip_whitespace(), rest...);
  } else if constexpr (std::is_same_v<M, max_splits_t>) {
    return build_split(text, delimiter_max_splits<D>(delimiter, mod.limit()), predicate, rest...);
  } else if constexpr (std::is_same_v<M, by_any_char_t>) {
    return build_split(text, delimiter_by_any_char(mod.delimiters()), predicate, rest...);
  } else if constexpr (std::is_same_v<M, by_string_t>) {
    return build_split(text, delimiter_by_string(mod.delimiter()), predicate, rest...);
  } else {
    // 区切りを直接渡された場合（D をそのまま使う）。
    return build_split(text, delimiter, predicate, rest...);
  }
}

}  // namespace internal

// str_split の入口。
//     str_split(text, ',')
//     str_split(text, ',', skip_empty())
//     str_split(text, by_any_char("\t "), skip_empty())
//     str_split(text, max_splits(':', 1))
//     str_split(text, "::", max_splits(2))
template <typename Delimiter, typename... Mods>
inline auto str_split(string_view text, Delimiter delimiter, Mods... mods) {
  return internal::build_split(text, internal::resolve_delimiter(delimiter),
                               internal::predicate_allow_empty(), mods...);
}

// ---------------------------------------------------------------------------
// str_format
// ---------------------------------------------------------------------------
// printf の書式の内、mozc が使う物だけを扱う。
//
// 扱う変換：%d %i %u %s %c %x %X %o %g %G %e %E %f %F %p %v %%
// 扱う修飾：幅（数字のみ）、'-'（左寄せ）、'0'（0 詰め）、' '（符号の前に空白）、
//           '+'（符号を必ず付ける）、'#'（十六進に 0x）、精度（.数字）、長さ（l, ll, z, h は無視）
// 扱わない物：位置指定（%1$s）、'*' の幅と精度、'%n'。
//   Abseil はこれらをコンパイル時に弾く。nbase は実行時に「書式の誤り」を文字列として返す。
//
// %v は nbase の stringify_hook を通す（Abseil の %v と同じ）。bool は "true"/"false"、
// enum は下の整数、string_view は中身、hook を持つ型はその hook。
//
// 引数の数が合わない時、型が合わない時も、例外を投げずに書式の誤りを返す。
// これは -fno-exceptions の下で printf の意味を保つ為の選択。

namespace internal {

// 符号付きの整数を base 進で書く。負の数は符号を付けて絶対値を書く（printf と同じ）。
inline std::string format_int_signed(long long v, int base, bool upper) {
  const bool negative = v < 0;
  // 符号無しに写してから書く。INT64_MIN でも桁が正しく出る。
  unsigned long long mag =
      negative ? (~static_cast<unsigned long long>(v) + 1ULL)
               : static_cast<unsigned long long>(v);
  char tmp[k_number_buffer_size];
  size_t n = 0;
  if (mag == 0) {
    tmp[n++] = '0';
  } else {
    while (mag != 0) {
      const int d = static_cast<int>(mag % static_cast<unsigned>(base));
      tmp[n++] = upper ? "0123456789ABCDEF"[d] : k_hex_digits[d];
      mag /= static_cast<unsigned>(base);
    }
  }
  std::string out;
  out.reserve(n + 1);
  if (negative) out.push_back('-');
  while (n > 0) out.push_back(tmp[--n]);
  return out;
}

inline std::string format_uint(unsigned long long v, int base, bool upper) {
  char tmp[k_number_buffer_size];
  size_t n = 0;
  if (v == 0) {
    tmp[n++] = '0';
  } else {
    while (v != 0) {
      const int d = static_cast<int>(v % static_cast<unsigned>(base));
      tmp[n++] = upper ? "0123456789ABCDEF"[d] : k_hex_digits[d];
      v /= static_cast<unsigned>(base);
    }
  }
  std::string out;
  out.reserve(n);
  while (n > 0) out.push_back(tmp[--n]);
  return out;
}

// 整数の桁に精度を当てる。printf の整数の精度は「最低の桁数」で、足りない分を 0 で埋める。
// 符号と 0x は桁の前に残し、その直後から 0 を詰める。
// 値が 0 で精度が 0 の時は、桁を一つも書かない（printf と同じ）。
inline std::string apply_integer_precision(std::string body, bool value_is_zero,
                                           int precision) {
  if (precision < 0) return body;
  size_t prefix = 0;
  if (!body.empty() && (body[0] == '-' || body[0] == '+' || body[0] == ' ')) prefix = 1;
  if (body.size() >= prefix + 2 && body[prefix] == '0' &&
      (body[prefix + 1] == 'x' || body[prefix + 1] == 'X')) {
    prefix += 2;
  }
  const size_t digits = body.size() - prefix;
  if (precision == 0 && value_is_zero && digits == 1 && body[prefix] == '0') {
    return body.substr(0, prefix);
  }
  if (static_cast<int>(digits) >= precision) return body;
  body.insert(prefix, static_cast<size_t>(precision) - digits, '0');
  return body;
}

// 幅・寄せ・0 詰めを当てる。数の時は符号の後ろに 0 を詰める（printf と同じ）。
inline void apply_width(std::string* out, const std::string& body, int width, bool left,
                        bool zero_pad, bool numeric) {
  if (width <= static_cast<int>(body.size())) {
    out->append(body);
    return;
  }
  const size_t pad = static_cast<size_t>(width) - body.size();
  if (left) {
    out->append(body);
    out->append(pad, ' ');
    return;
  }
  if (zero_pad && numeric) {
    // 符号（と 0x）の後ろに 0 を詰める。"-42" を幅 5 で 0 詰めすると "-0042"。
    size_t prefix = 0;
    if (!body.empty() && (body[0] == '-' || body[0] == '+' || body[0] == ' ')) prefix = 1;
    if (body.size() >= prefix + 2 && body[prefix] == '0' &&
        (body[prefix + 1] == 'x' || body[prefix + 1] == 'X')) {
      prefix += 2;
    }
    out->append(body, 0, prefix);
    out->append(pad, '0');
    out->append(body, prefix, std::string::npos);
    return;
  }
  out->append(pad, ' ');
  out->append(body);
}

// 浮動小数を printf の意味で書く。conversion は 'g' 'e' 'f'（大文字は呼ぶ側が上げる）。
// precision が負なら printf の既定（6）。
inline std::string format_double(double v, char conversion, int precision) {
  char buf[k_number_buffer_size];
  const int p = precision < 0 ? 6 : precision;
  std::to_chars_result r;
  switch (conversion) {
    case 'g':
      // %g の精度は有効数字。0 は 1 として扱う（printf と同じ）。
      r = std::to_chars(buf, buf + sizeof(buf), v, std::chars_format::general,
                        p == 0 ? 1 : p);
      break;
    case 'e':
      r = std::to_chars(buf, buf + sizeof(buf), v, std::chars_format::scientific, p);
      break;
    case 'f':
    default:
      r = std::to_chars(buf, buf + sizeof(buf), v, std::chars_format::fixed, p);
      break;
  }
  if (r.ec != std::errc()) return std::string();
  return std::string(buf, r.ptr);
}

// 引数を、その型の幅の符号無しとして読む。%x %X %o %u が型の幅で回り込む為。
// printf の %x は int を unsigned int として読むので、int の -1 は ffffffff（8 桁）になる。
template <typename T>
inline unsigned long long to_unsigned_width(T value) {
  if constexpr (std::is_enum_v<T>) {
    using U = std::make_unsigned_t<std::underlying_type_t<T>>;
    return static_cast<unsigned long long>(static_cast<U>(value));
  } else if constexpr (std::is_same_v<T, bool>) {
    return static_cast<unsigned long long>(static_cast<unsigned>(value));
  } else {
    using U = std::make_unsigned_t<T>;
    return static_cast<unsigned long long>(static_cast<U>(value));
  }
}

// 書式の解析結果。
struct format_spec {
  bool left = false;
  bool zero_pad = false;
  bool show_sign_space = false;
  bool show_sign_plus = false;
  bool alternate = false;
  int width = 0;
  int precision = -1;
  char conversion = 0;
};

}  // namespace internal

// 一つの引数を書式に従って書く。
// 引数の型が変換と合わない時は false を返す（呼ぶ側が書式の誤りにする）。
template <typename T>
inline bool format_one_argument(std::string* out, const internal::format_spec& spec,
                                const T& value) {
  using U = std::decay_t<T>;
  switch (spec.conversion) {
    case 'd':
    case 'i': {
      if constexpr (std::is_integral_v<U> || std::is_enum_v<U>) {
        long long v;
        if constexpr (std::is_enum_v<U>) {
          v = static_cast<long long>(
              static_cast<std::make_signed_t<std::underlying_type_t<U>>>(value));
        } else if constexpr (std::is_same_v<U, bool>) {
          v = value ? 1 : 0;
        } else if constexpr (std::is_same_v<U, char>) {
          v = static_cast<unsigned char>(value);
        } else {
          v = static_cast<long long>(value);
        }
        std::string body = internal::format_int_signed(v, 10, false);
        if (v >= 0) {
          if (spec.show_sign_plus) {
            body.insert(body.begin(), '+');
          } else if (spec.show_sign_space) {
            body.insert(body.begin(), ' ');
          }
        }
        body = internal::apply_integer_precision(body, v == 0, spec.precision);
        internal::apply_width(out, body, spec.width, spec.left, spec.zero_pad, true);
        return true;
      }
      return false;
    }
    case 'u': {
      if constexpr (std::is_integral_v<U> || std::is_enum_v<U>) {
        unsigned long long v;
        if constexpr (std::is_enum_v<U>) {
          v = static_cast<unsigned long long>(
              static_cast<std::make_unsigned_t<std::underlying_type_t<U>>>(value));
        } else {
          v = static_cast<unsigned long long>(
              static_cast<std::make_unsigned_t<std::conditional_t<
                  std::is_same_v<U, bool>, unsigned, U>>>(value));
        }
        std::string body = internal::format_uint(v, 10, false);
        body = internal::apply_integer_precision(body, v == 0, spec.precision);
        internal::apply_width(out, body, spec.width, spec.left, spec.zero_pad, true);
        return true;
      }
      return false;
    }
    case 'x':
    case 'X':
    case 'o': {
      if constexpr (std::is_integral_v<U> || std::is_enum_v<U>) {
        // 型の幅で回り込ませる（printf と同じ）。int の -1 を %x で書くと ffffffff。
        const unsigned long long v = internal::to_unsigned_width(value);
        const int base = spec.conversion == 'o' ? 8 : 16;
        std::string body = internal::format_uint(v, base, spec.conversion == 'X');
        if (spec.alternate) {
          if (spec.conversion == 'o') {
            body.insert(body.begin(), '0');
          } else if (v != 0) {
            body.insert(0, spec.conversion == 'X' ? "0X" : "0x");
          }
        }
        body = internal::apply_integer_precision(body, v == 0, spec.precision);
        internal::apply_width(out, body, spec.width, spec.left, spec.zero_pad, true);
        return true;
      }
      return false;
    }
    case 'c': {
      if constexpr (std::is_same_v<U, char>) {
        internal::apply_width(out, std::string(1, value), spec.width, spec.left, false,
                              false);
        return true;
      } else if constexpr (std::is_integral_v<U>) {
        internal::apply_width(out, std::string(1, static_cast<char>(value)), spec.width,
                              spec.left, false, false);
        return true;
      }
      return false;
    }
    case 's': {
      if constexpr (std::is_convertible_v<const U&, string_view>) {
        string_view s(value);
        // %.3s は先頭 3 文字まで（printf と同じ）。
        if (spec.precision >= 0 && static_cast<size_t>(spec.precision) < s.size()) {
          s = s.substr(0, static_cast<size_t>(spec.precision));
        }
        internal::apply_width(out, std::string(s), spec.width, spec.left, false, false);
        return true;
      }
      return false;
    }
    case 'v': {
      // stringify_hook があればそれ、無ければ str_cat と同じ規則。
      std::string body = stringify_to_string(value);
      internal::apply_width(out, body, spec.width, spec.left, false, false);
      return true;
    }
    case 'p': {
      if constexpr (std::is_same_v<U, std::nullptr_t>) {
        internal::apply_width(out, "(nil)", spec.width, spec.left, false, false);
        return true;
      } else if constexpr (std::is_pointer_v<U>) {
        if (value == nullptr) {
          internal::apply_width(out, "(nil)", spec.width, spec.left, false, false);
        } else {
          const unsigned long long addr = reinterpret_cast<unsigned long long>(value);
          std::string body = "0x" + internal::format_uint(addr, 16, false);
          internal::apply_width(out, body, spec.width, spec.left, false, false);
        }
        return true;
      }
      return false;
    }
    case 'f':
    case 'F':
    case 'e':
    case 'E':
    case 'g':
    case 'G': {
      if constexpr (std::is_floating_point_v<U>) {
        const bool upper = (spec.conversion == 'F' || spec.conversion == 'E' ||
                            spec.conversion == 'G');
        const char lower = upper ? static_cast<char>(spec.conversion - 'A' + 'a')
                                 : spec.conversion;
        std::string body = internal::format_double(static_cast<double>(value), lower,
                                                   spec.precision);
        if (upper) {
          for (char& ch : body) {
            if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
          }
        }
        if (value >= 0) {
          if (spec.show_sign_plus) {
            body.insert(body.begin(), '+');
          } else if (spec.show_sign_space) {
            body.insert(body.begin(), ' ');
          }
        }
        internal::apply_width(out, body, spec.width, spec.left, spec.zero_pad, true);
        return true;
      }
      return false;
    }
    default:
      return false;
  }
}

namespace internal {

// 書式文字列を解析しながら、引数を一つずつ書く。
// 引数の数が合わなければ false。書式の誤りも false。呼ぶ側が「書式の誤り」の文字列を作る。
inline bool format_parse_and_write(std::string* out, string_view format) {
  for (size_t i = 0; i < format.size(); ++i) {
    if (format[i] != '%') {
      out->push_back(format[i]);
      continue;
    }
    ++i;
    if (i < format.size() && format[i] == '%') {
      out->push_back('%');
      continue;
    }
    return false;  // 引数が尽きたのに変換が残っている
  }
  return true;
}

template <typename T, typename... Rest>
inline bool format_parse_and_write(std::string* out, string_view format, const T& value,
                                   const Rest&... rest) {
  for (size_t i = 0; i < format.size(); ++i) {
    if (format[i] != '%') {
      out->push_back(format[i]);
      continue;
    }
    ++i;
    if (i >= format.size()) return false;  // 末尾の %
    if (format[i] == '%') {
      out->push_back('%');
      continue;
    }
    // 修飾を読む。
    format_spec spec;
    // 旗。順不同で複数。
    for (bool more = true; more;) {
      switch (format[i]) {
        case '-': spec.left = true; ++i; break;
        case '0': spec.zero_pad = true; ++i; break;
        case ' ': spec.show_sign_space = true; ++i; break;
        case '+': spec.show_sign_plus = true; ++i; break;
        case '#': spec.alternate = true; ++i; break;
        default: more = false; break;
      }
      if (i >= format.size()) return false;
    }
    // 幅。数字のみ（'*' は扱わない）。
    while (i < format.size() && ascii_isdigit(format[i])) {
      spec.width = spec.width * 10 + (format[i] - '0');
      ++i;
    }
    // 精度。
    if (i < format.size() && format[i] == '.') {
      ++i;
      spec.precision = 0;
      while (i < format.size() && ascii_isdigit(format[i])) {
        spec.precision = spec.precision * 10 + (format[i] - '0');
        ++i;
      }
    }
    // 長さの修飾は読み飛ばす（型は引数から決まるので要らない）。
    while (i < format.size() && (format[i] == 'l' || format[i] == 'h' ||
                                 format[i] == 'z' || format[i] == 'j' ||
                                 format[i] == 't' || format[i] == 'L')) {
      ++i;
    }
    if (i >= format.size()) return false;
    spec.conversion = format[i];
    if (!format_one_argument(out, spec, value)) return false;
    // 残りの引数で続きを書く。
    return format_parse_and_write(out, format.substr(i + 1), rest...);
  }
  // 書式を使い切ったのに引数が余っている。
  return false;
}

}  // namespace internal

// str_format。書式の誤りは、例外の代わりに「書式の誤り」を表す文字列にする。
// Abseil は落ちる（コンパイル時か実行時）が、nbase は誤りが分かる形で返す。
template <typename... Args>
inline std::string str_format(string_view format, const Args&... args) {
  std::string out;
  out.reserve(format.size() + 16 * sizeof...(Args));
  if (!internal::format_parse_and_write(&out, format, args...)) {
    return str_cat("[nbase::str_format: 書式の誤り: ", format, "]");
  }
  return out;
}

// 既にある文字列の末尾へ書く形。mozc の absl::StrAppendFormat に当たる。
//
// 戻り値は無い（成否は文字列の中身で分かる）。Abseil の StrAppendFormat と同じ約束で、
// 書式が誤っていても呼び出しを止めない：誤りは str_format と同じ印の文字列として足される。
template <typename... Args>
inline void str_append_format(std::string* out, string_view format,
                              const Args&... args) {
  if constexpr (sizeof...(Args) == 0) {
    // 引数が無い時は str_format の書式の検査だけを受ける。
    if (!internal::format_parse_and_write(out, format)) {
      str_append(out, "[nbase::str_append_format: 書式の誤り: ", format, "]");
    }
  } else {
    std::string piece;
    piece.reserve(format.size() + 16 * sizeof...(Args));
    if (!internal::format_parse_and_write(&piece, format, args...)) {
      str_append(out, "[nbase::str_append_format: 書式の誤り: ", format, "]");
      return;
    }
    out->append(piece);
  }
}

// sink へ書く形。mozc の AbslStringify は absl::Format(&sink, fmt, ...) を呼ぶ。
// nbase ではこの名前で受ける。sink は Append(string_view) を持つ物。
template <typename Sink, typename... Args>
inline void format(Sink* sink, string_view fmt, const Args&... args) {
  const std::string text = str_format(fmt, args...);
  sink->Append(string_view(text));
}

// ostream へ書く形。mozc の absl::StreamFormat に当たる。
// std::ostream へ直接書く版（operator<< で使う）と、文字列を作る版を置く。
template <typename... Args>
inline std::string stream_format(string_view fmt, const Args&... args) {
  return str_format(fmt, args...);
}


// Abseil の strip 一族には、文字列を **その場で** 削る形（std::string* を受ける物）もある。
// mozc はその形を使うので、同じ名前で受ける。中身は上の string_view 版で削ってから写す。
inline void strip_ascii_whitespace(std::string* s) {
  *s = std::string(strip_ascii_whitespace(string_view(*s)));
}
inline void strip_leading_ascii_whitespace(std::string* s) {
  *s = std::string(strip_leading_ascii_whitespace(string_view(*s)));
}
inline void strip_trailing_ascii_whitespace(std::string* s) {
  *s = std::string(strip_trailing_ascii_whitespace(string_view(*s)));
}

// 文字列の大きさを、その場で書いた分に決める。C++23 の std::string にも
// resize_and_overwrite があるが、std の実装によっては「書いた所より後を読まない」約束を
// 満たさない物があるので、nbase では「用意した大きさと、戻り値の小さい方」で決める。
// 戻り値が用意した大きさを越えたら、その大きさに丸める（越えた分は書かれていない扱い）。
//
// 呼ぶ側の約束は std::string::resize_and_overwrite と同じ：op(buf, size) は buf に
// size バイトまで書き、書いたバイト数を返す。
template <typename Op>
inline void string_resize_and_overwrite(std::string& s, size_t size, Op&& op) {
  s.resize(size);
  // data() は C++17 から書き込みに使える（null 終端は要らない）。
  const size_t written = static_cast<size_t>(op(s.data(), size));
  s.resize(written < size ? written : size);
}

}  // namespace nbase