#!/bin/sh
# SPDX-FileCopyrightText: Nocturne contributors
#
# SPDX-License-Identifier: Apache-2.0
#
# Mozc の呼ぶ側の形がそのまま通るかを、生成物に対して確かめる。
#
# 使い方（リポジトリの根で）:
#   src/nproto/test/run_contract.sh
set -e

root=$(cd "$(dirname "$0")/../../.." && pwd)
work=${TMPDIR:-/tmp}/nproto_contract
rm -rf "$work"
mkdir -p "$work/gen"

echo "== 記述子を吐く"
protoc -I"$root/src" --descriptor_set_out="$work/mozc.desc" --include_imports \
  "$root/src/protocol/candidate_window.proto" \
  "$root/src/protocol/commands.proto" \
  "$root/src/protocol/config.proto" \
  "$root/src/protocol/engine_builder.proto" \
  "$root/src/protocol/renderer_command.proto" \
  "$root/src/protocol/renderer_style.proto" \
  "$root/src/protocol/segmenter_data.proto" \
  "$root/src/protocol/state.proto" \
  "$root/src/protocol/user_dictionary_storage.proto" \
  "$root/src/prediction/user_history_predictor.proto" \
  "$root/src/data_manager/dataset.proto"

echo "== C++ を吐く"
python3 "$root/tools/nproto_gen.py" \
  --descriptor_set "$work/mozc.desc" --output_dir "$work/gen" >/dev/null

echo "== 組む"
clang++ -std=c++23 -fno-exceptions -fno-rtti -Wall -Wextra \
  -I"$root/src" -I"$work/gen" \
  "$root/src/nproto/test/contract_test.cc" \
  "$work"/gen/protocol/*.nproto.cc \
  "$work"/gen/prediction/*.nproto.cc \
  -o "$work/contract_test"

echo "== 走らせる"
"$work/contract_test"
