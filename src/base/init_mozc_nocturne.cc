// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// init_mozc.cc の代わり：--name=value の形の引数を nbase の旗へ渡す。エンジンは引数を持たず、データを作るホストの道具が
// 旗を使う。
#include "base/init_mozc.h"

#include "nbase/flags.h"

namespace mozc {

void InitMozc(const char* arg0, int* argc, char*** argv) {
  if (!argc || !argv || !*argv) return;
  nbase::parse_command_line(*argc, *argv);
}

}  // namespace mozc
