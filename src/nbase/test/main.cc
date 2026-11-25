// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// nbase の試験の入口。登録された試験を順に走らせ、落ちた数を返す。
//
// 走らせる順は登録順（リンクの順）。名前で絞りたい時は引数に名前の一部を渡す。
#include <cstdio>
#include <cstring>
#include <string_view>

#include "nbase/test/harness.h"

int main(int argc, char** argv) {
  const char* filter = argc > 1 ? argv[1] : nullptr;
  int ran = 0;
  for (const auto& entry : nbase_test::registry()) {
    if (filter != nullptr && std::strstr(entry.name, filter) == nullptr) continue;
    nbase_test::current_case() = entry.name;
    const int before = nbase_test::failure_count();
    entry.fn();
    ++ran;
    if (nbase_test::failure_count() != before) {
      std::fprintf(stderr, "  -> %s FAILED\n", entry.name);
    }
  }
  std::printf("%d test(s), %d check(s), %d failure(s)\n", ran,
              nbase_test::check_count(), nbase_test::failure_count());
  return nbase_test::failure_count() == 0 ? 0 : 1;
}
