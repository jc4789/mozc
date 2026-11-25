#!/bin/sh
# SPDX-FileCopyrightText: Nocturne contributors
#
# SPDX-License-Identifier: Apache-2.0
#
# wire と容器の試験。生成器を挟まない。
#
# 使い方（リポジトリの根で）:
#   src/nproto/test/run_wire.sh
set -e

root=$(cd "$(dirname "$0")/../../.." && pwd)
work=${TMPDIR:-/tmp}/nproto_wire
rm -rf "$work"
mkdir -p "$work"

clang++ -std=c++23 -fno-exceptions -fno-rtti -Wall -Wextra \
  -I"$root/src" "$root/src/nproto/test/wire_test.cc" -o "$work/wire_test"
"$work/wire_test"
