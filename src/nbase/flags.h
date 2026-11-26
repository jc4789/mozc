// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// 起動の旗。Abseil の absl/flags/flag.h・declare.h・parse.h・reflection.h に当たる。
//
// この見出しが引き受けるのは、mozc が旗で設定を渡している所（155 箇所の get_flag）。
//
// 書き方（mozc の ABSL_FLAG と同じ形）：
//     N_FLAG(std::string, log_dir, "", "where to write logs");
//     N_FLAG(int32_t, max_session_size, 100, "max sessions");
//
// 読み書き：
//     nbase::get_flag(FLAGS_log_dir)
//     nbase::set_flag(FLAGS_max_session_size, 200)
//
// 同じ翻訳単位の外から使う時は、宣言だけを置く：
//     N_DECLARE_FLAG(int32_t, max_session_size);
//
// 決めた事：
//  - 旗は「名前」と「値」を持つ入れ物で、名前から引ける表に登録される。
//    Abseil は型消去した内部表現を持つが、nbase は型ごとの入れ物をそのまま持つ。
//  - 旗の名前は、変数の名前から作る（FLAGS_log_dir → "log_dir"）。
//    これはマクロで文字列にする。
//  - parse_command_line は三つの形を受ける：
//      --name=value, --name value, --noflag（bool だけ）
//    知らない旗は無視する（エラーにしない）。Abseil と同じ。
//  - flag_saver は、範囲を抜けた時に旗を元へ戻す。試験で使う。
//  - 値の読み書きは、旗の型そのもの。型を消さないので、文字列から数を読む時に
//    simple_atoi などを使い、失敗したら元の値のまま（Abseil は落ちる）。
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "nbase/string.h"

namespace nbase {

namespace internal {

// 旗の表。名前から旗を引く。
//
// 旗は「名前・説明・値へのポインタ・文字列からの読み取り」を持つ。
// 値を型消去せず、ポインタと読み取り関数で受ける。
struct flag_descriptor {
  std::string_view name;
  std::string_view help;
  void* value;
  // 文字列から値を読む。読めたら true。
  bool (*parse)(void* value, std::string_view text);
  // 値を文字列にする（--help と試験の為）。
  std::string (*to_text)(const void* value);
  // bool の旗か（--noflag を受けるか）。
  bool is_bool;
};

inline std::vector<flag_descriptor>& flag_registry() {
  static std::vector<flag_descriptor> registry;
  return registry;
}

inline flag_descriptor* find_flag(std::string_view name) {
  for (flag_descriptor& flag : flag_registry()) {
    if (flag.name == name) return &flag;
  }
  return nullptr;
}

// 旗を表に登録する。同じ名前が既にあれば何もしない（多重定義の防止）。
inline void register_flag(const flag_descriptor& descriptor) {
  if (find_flag(descriptor.name) != nullptr) return;
  flag_registry().push_back(descriptor);
}

// 型ごとの読み取りと書き出し。
template <typename T>
struct flag_codec {
  static bool parse(void* value, std::string_view text) {
    T* target = static_cast<T*>(value);
    if constexpr (std::is_same_v<T, std::string>) {
      *target = std::string(text);
      return true;
    } else if constexpr (std::is_same_v<T, bool>) {
      if (!simple_atob(text, target)) {
        // "--flag" だけの形は true にする（parse_command_line が "true" を渡す）。
        return false;
      }
      return true;
    } else if constexpr (std::is_same_v<T, double> || std::is_same_v<T, float>) {
      double parsed = 0;
      if (!simple_atod(text, &parsed)) return false;
      *target = static_cast<T>(parsed);
      return true;
    } else if constexpr (std::is_integral_v<T>) {
      if constexpr (std::is_signed_v<T>) {
        int64_t parsed = 0;
        if (!simple_atoi(text, &parsed)) return false;
        *target = static_cast<T>(parsed);
        return true;
      } else {
        uint64_t parsed = 0;
        if (!simple_atoi(text, &parsed)) return false;
        *target = static_cast<T>(parsed);
        return true;
      }
    } else if constexpr (std::is_same_v<T, std::vector<std::string>>) {
      // 列の旗は、"," で分ける（Abseil の --flag=a,b,c と同じ形）。
      target->clear();
      for (string_view piece : str_split(text, ',', skip_empty())) {
        target->emplace_back(piece);
      }
      return true;
    } else {
      return false;
    }
  }

  static std::string to_text(const void* value) {
    const T* source = static_cast<const T*>(value);
    if constexpr (std::is_same_v<T, std::string>) {
      return *source;
    } else if constexpr (std::is_same_v<T, bool>) {
      return *source ? "true" : "false";
    } else if constexpr (std::is_same_v<T, std::vector<std::string>>) {
      return str_join(*source, ",");
    } else {
      return str_cat(*source);
    }
  }
};

// 旗の入れ物。変数として置く。
//
// 型を消さないので、get_flag は型をそのまま返せる。
template <typename T>
class flag {
 public:
  flag(std::string_view name, T default_value, std::string_view help)
      : name_(name), value_(std::move(default_value)) {
    register_flag(flag_descriptor{name_, help, &value_, &flag_codec<T>::parse,
                                  &flag_codec<T>::to_text,
                                  std::is_same_v<T, bool>});
  }

  flag(const flag&) = delete;
  flag& operator=(const flag&) = delete;

  const T& value() const { return value_; }
  void set_value(T value) { value_ = std::move(value); }
  std::string_view name() const { return name_; }

 private:
  std::string_view name_;
  T value_;
};

}  // namespace internal

// 旗を読む。Abseil の absl::GetFlag に当たる。
template <typename T>
inline const T& get_flag(const internal::flag<T>& f) {
  return f.value();
}

// 旗を書く。Abseil の absl::SetFlag に当たる。
//
// 二つの形を受ける：mozc は番地で渡す（absl::SetFlag(&FLAGS_x, v)）所と、
// 参照で渡す所の両方を書く。
// mozc は set_flag(&FLAGS_x, argv[1]) のように、旗の型と違う型（char* で string の旗）を
// 渡す。旗の型に直してから入れる（Abseil の SetFlag も同じく成れる型を受ける）。
template <typename T, typename U>
  requires(!std::is_same_v<std::decay_t<U>, T> && std::is_convertible_v<U, T>)
inline void set_flag(internal::flag<T>* f, U&& value) {
  set_flag(f, static_cast<T>(std::forward<U>(value)));
}

template <typename T>
inline void set_flag(internal::flag<T>* f, T value) {
  if (f != nullptr) f->set_value(std::move(value));
}

template <typename T>
inline void set_flag(internal::flag<T>& f, T value) {
  f.set_value(std::move(value));
}

// 名前から旗を引いて値を読む（試験の為）。
inline bool set_flag_by_name(std::string_view name, std::string_view text) {
  internal::flag_descriptor* flag = internal::find_flag(name);
  if (flag == nullptr) return false;
  return flag->parse(flag->value, text);
}

inline bool has_flag(std::string_view name) {
  return internal::find_flag(name) != nullptr;
}

// 旗の一覧（--help の為）。"name (default) : help" の形。
inline std::vector<std::string> list_flags() {
  std::vector<std::string> out;
  for (const internal::flag_descriptor& flag : internal::flag_registry()) {
    out.push_back(str_cat("--", flag.name, " (",
                          flag.to_text(flag.value), ") : ", flag.help));
  }
  return out;
}

// 起動の引数を読む。Abseil の absl::ParseCommandLine に当たる。
//
// 受ける形：
//   --name=value
//   --name value
//   --noflag        （bool の旗だけ。false にする）
//   --flag          （bool の旗だけ。true にする）
//
// 知らない旗は無視する（Abseil と同じ）。-- の後は全部無視する。
// 戻り値は、旗でなかった引数（プログラムの引数）。
inline std::vector<std::string> parse_command_line(int argc, char** argv) {
  std::vector<std::string> rest;
  for (int i = 1; i < argc; ++i) {
    const std::string_view arg = argv[i] == nullptr ? "" : argv[i];
    if (arg == "--") {
      // ここから先は全部プログラムの引数。
      for (int j = i + 1; j < argc; ++j) {
        rest.emplace_back(argv[j] == nullptr ? "" : argv[j]);
      }
      break;
    }
    if (arg.size() < 3 || arg[0] != '-' || arg[1] != '-') {
      rest.emplace_back(arg);
      continue;
    }
    // "--" を落とす。
    string_view body = arg.substr(2);
    // --name=value の形。
    if (const size_t equal = body.find('='); equal != string_view::npos) {
      const string_view name = body.substr(0, equal);
      const string_view value = body.substr(equal + 1);
      internal::flag_descriptor* flag = internal::find_flag(name);
      if (flag != nullptr) {
        flag->parse(flag->value, value);
      } else {
        // --noflag=value の形も受ける。
        if (name.starts_with("no")) {
          internal::flag_descriptor* negated = internal::find_flag(name.substr(2));
          if (negated != nullptr && negated->is_bool) {
            negated->parse(negated->value, "false");
          }
        }
      }
      continue;
    }
    // --name value の形と、--name だけの形。
    const string_view name = body;
    internal::flag_descriptor* flag = internal::find_flag(name);
    if (flag != nullptr) {
      if (flag->is_bool) {
        // 次の引数が true/false なら読む。そうでなければ true。
        if (i + 1 < argc) {
          const string_view next = argv[i + 1] == nullptr ? "" : argv[i + 1];
          bool parsed = false;
          if (simple_atob(next, &parsed)) {
            flag->parse(flag->value, next);
            ++i;
            continue;
          }
        }
        flag->parse(flag->value, "true");
      } else if (i + 1 < argc) {
        // 次の引数を値として読む。
        flag->parse(flag->value, argv[i + 1] == nullptr ? "" : argv[i + 1]);
        ++i;
      }
      continue;
    }
    // --noflag の形。
    if (name.starts_with("no")) {
      internal::flag_descriptor* negated = internal::find_flag(name.substr(2));
      if (negated != nullptr && negated->is_bool) {
        negated->parse(negated->value, "false");
        continue;
      }
    }
    // 知らない旗は無視する。
  }
  return rest;
}

// 旗を元へ戻す。範囲を抜けると戻る。試験で使う。
//
// 使い方：
//   nbase::flag_saver saver;      // 今の値を覚える
//   nbase::set_flag(FLAGS_x, 1);  // 変える
//   ... 範囲を抜けると元に戻る ...
class flag_saver {
 public:
  flag_saver() {
    // 全部の旗の今の値を覚える。
    for (const internal::flag_descriptor& flag : internal::flag_registry()) {
      saved_.push_back({std::string(flag.name), flag.to_text(flag.value)});
    }
  }
  ~flag_saver() {
    // 覚えた値へ戻す。
    for (const auto& [name, text] : saved_) {
      internal::flag_descriptor* flag = internal::find_flag(name);
      if (flag != nullptr) flag->parse(flag->value, text);
    }
  }

  flag_saver(const flag_saver&) = delete;
  flag_saver& operator=(const flag_saver&) = delete;

 private:
  std::vector<std::pair<std::string, std::string>> saved_;
};

}  // namespace nbase

// 旗を置く。ABSL_FLAG に当たる。
//
// 名前は変数名から作る（FLAGS_log_dir → "log_dir"）。
#define N_FLAG(type, name, default_value, help)                              \
  ::nbase::internal::flag<type> FLAGS_##name(#name, default_value, help)

// 旗の宣言だけを置く（別の翻訳単位で定義されている時）。
#define N_DECLARE_FLAG(type, name) \
  extern ::nbase::internal::flag<type> FLAGS_##name

// 引退した旗。値は持つが、何もしない（ABSL_RETIRED_FLAG に当たる）。
// mozc は --logtostderr などをこれで受けている。
#define N_RETIRED_FLAG(type, name, default_value, help) \
  ::nbase::internal::flag<type> FLAGS_##name(#name, default_value, help)