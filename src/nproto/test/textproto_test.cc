// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

/* 本物の .textproto を text format の読み書きで往復させる試験。
   src/data/test/renderer/win32 の .textproto（TestSpec）をそのまま食わせる。

   走らせ方（リポジトリの根で）:
     src/nproto/test/run_textproto.sh */
#include <cstdio>
#include <string>
#include "data/test/renderer/win32/test_spec.nproto.h"

int main(int argc, char** argv) {
  if (argc < 2) return 2;
  int failures = 0;
  int checked = 0;
  for (int i = 1; i < argc; ++i) {
    FILE* f = std::fopen(argv[i], "rb");
    if (!f) { std::printf("open fail: %s\n", argv[i]); ++failures; continue; }
    std::string text;
    char buf[8192];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
    std::fclose(f);

    ::mozc::test::renderer::win32::TestSpec spec;
    if (!::mozc::test::renderer::win32::TextFormatParse(text, &spec)) {
      std::printf("FAIL 解析: %s\n", argv[i]);
      ++failures;
      continue;
    }
    // 印刷して読み直しても同じになること（text -> parse -> print -> parse）
    const std::string printed = ::mozc::test::renderer::win32::TextFormatPrint(spec);
    ::mozc::test::renderer::win32::TestSpec again;
    if (!::mozc::test::renderer::win32::TextFormatParse(printed, &again)) {
      std::printf("FAIL 再解析: %s\n%s", argv[i], printed.c_str());
      ++failures;
      continue;
    }
    if (again.SerializeAsString() != spec.SerializeAsString()) {
      std::printf("FAIL 往復で内容が変わる: %s\n", argv[i]);
      ++failures;
      continue;
    }
    // 中身が読めているか（tail_direction と label は必ず入っている）
    if (!spec.has_input() || !spec.input().has_tail_direction()) {
      std::printf("FAIL input/tail_direction が無い: %s\n", argv[i]);
      ++failures;
      continue;
    }
    ++checked;
  }
  std::printf("textproto: %d 個を読めた（失敗 %d）\n", checked, failures);
  return failures == 0 ? 0 : 1;
}
