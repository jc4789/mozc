#!/bin/sh
# SPDX-FileCopyrightText: Nocturne contributors
#
# SPDX-License-Identifier: Apache-2.0
#
# 本物の .textproto（src/data/test/renderer/win32/*.textproto）を、
# nproto の text format の読み書きで往復させる。
#
# 使い方（リポジトリの根で）:
#   src/nproto/test/run_textproto.sh
set -e

root=$(cd "$(dirname "$0")/../../.." && pwd)
work=${TMPDIR:-/tmp}/nproto_textproto
rm -rf "$work"
mkdir -p "$work/gen"

echo "== 記述子を吐く"
protoc -I"$root/src" --descriptor_set_out="$work/test_spec.desc" \
  "$root/src/data/test/renderer/win32/test_spec.proto"

echo "== C++ を吐く"
python3 "$root/tools/nproto_gen.py" \
  --descriptor_set "$work/test_spec.desc" --output_dir "$work/gen" >/dev/null

echo "== 組む"
clang++ -std=c++23 -fno-exceptions -fno-rtti -Wall -Wextra \
  -I"$root/src" -I"$work/gen" \
  "$root/src/nproto/test/textproto_test.cc" \
  "$work/gen/data/test/renderer/win32/test_spec.nproto.cc" \
  -o "$work/textproto_test"

echo "== 往復"
"$work/textproto_test" "$root"/src/data/test/renderer/win32/*.textproto
