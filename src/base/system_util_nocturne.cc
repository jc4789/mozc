// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// SystemUtil の Nocturne の実装。エンジンに入る Mozc のコードが呼ぶ関数だけを、中核の契約（<nocturne/core.h>）の
// path の関数で実装する。利用者のデータ（設定、履歴、利用者辞書）はアプリのデータのフォルダー
// （<利用者>\AppData\<アプリの身元>）に置き、データセットはプログラムのフォルダー（C:\Programs\Mozc）から読む。

#include "base/system_util.h"

#include <string>

#include <nocturne/core.h>

#include "nbase/log.h"

namespace mozc {
namespace {

// out text の関数を、長さを見て必要な大きさで呼び直す。
template <typename F>
std::string OutText(F&& call) {
  std::string text(260, '\0');
  for (;;) {
    const n_result n = call(text.data(), text.size());
    if (n < 0) {
      LOG(ERROR) << "path: " << n;
      return {};
    }
    if (static_cast<size_t>(n) <= text.size()) {
      text.resize(static_cast<size_t>(n));
      return text;
    }
    text.resize(static_cast<size_t>(n));
  }
}

}  // namespace

std::string SystemUtil::GetUserProfileDirectory() {
  // 一度引けば変わらない（身元はプロセスの間に変わらない）。
  static const std::string folder = OutText(n_app_data_folder);
  return folder;
}

std::string SystemUtil::GetServerDirectory() {
  static const std::string folder = [] {
    const std::string program = OutText(n_program_path);
    const size_t separator = program.find_last_of('\\');
    return separator == std::string::npos ? std::string() : program.substr(0, separator);
  }();
  return folder;
}

std::string SystemUtil::GetOSVersionString() { return "Nocturne"; }

}  // namespace mozc
