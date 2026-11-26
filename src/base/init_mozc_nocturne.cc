// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// init_mozc.cc の代わり。上流は Abseil の旗を解析して初期化する。Nocturne の移植は
// 次の二つの形で動く：
//   - 窓の中のライブラリとして：引数が無い。何もしない。
//   - データを作るホストの道具として：--name=value の形を nbase の旗へ渡す。
// どちらも「旗を解析する」以上の事をしない（上流も同じ）。
#include "base/init_mozc.h"

#include "nbase/flags.h"

namespace mozc {

void InitMozc(const char* arg0, int* argc, char*** argv) {
  if (!argc || !argv || !*argv) return;
  nbase::parse_command_line(*argc, *argv);
}

}  // namespace mozc
