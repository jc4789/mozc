#!/bin/sh
# SPDX-FileCopyrightText: Nocturne contributors
#
# SPDX-License-Identifier: Apache-2.0
#
# nproto の生成物が本物の protobuf と同じ byte 列を読み書きできることを確かめる。
#
# 本物の protobuf の class は nproto の生成物と同じ名前・同じ名前空間なので、
# 一つの program に両方を link できない。二つの program を作り、file を介して
# byte 列を渡し合う。
#
# 使い方（リポジトリの根で）:
#   src/nproto/test/run_interop.sh
#
# 要るもの：protoc、pkg-config の protobuf、clang++。
set -e

root=$(cd "$(dirname "$0")/../../.." && pwd)
work=${TMPDIR:-/tmp}/nproto_interop
rm -rf "$work"
mkdir -p "$work/gen" "$work/data"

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

echo "== nproto 側を組む"
clang++ -std=c++23 -fno-exceptions -fno-rtti -Wall -Wextra \
  -I"$root/src" -I"$work/gen" \
  "$root/src/nproto/test/interop_ours.cc" \
  "$work"/gen/protocol/*.nproto.cc \
  "$work"/gen/prediction/*.nproto.cc \
  "$work"/gen/data_manager/*.nproto.cc \
  -o "$work/ours"

echo "== 本物の protobuf 側を組む"
mkdir -p "$work/real"
protoc -I"$root/src" --cpp_out="$work/real" \
  "$root/src/protocol/candidate_window.proto" \
  "$root/src/protocol/commands.proto" \
  "$root/src/protocol/config.proto" \
  "$root/src/protocol/engine_builder.proto" \
  "$root/src/prediction/user_history_predictor.proto" \
  "$root/src/data_manager/dataset.proto"
# shellcheck disable=SC2046
clang++ -std=c++17 -DPROTOBUF_USE_DLLS $(pkg-config --cflags protobuf) \
  -I"$work/real" \
  "$root/src/nproto/test/interop_real.cc" \
  "$work"/real/protocol/*.pb.cc \
  "$work"/real/prediction/*.pb.cc \
  "$work"/real/data_manager/*.pb.cc \
  -o "$work/real_protobuf" $(pkg-config --libs protobuf)

echo "== 往復"
"$work/ours" write "$work/data"
"$work/real_protobuf" write "$work/data"
"$work/ours" read "$work/data"
"$work/real_protobuf" read "$work/data"

echo "== byte 列が同じか"
status=0
for name in session_command output dataset; do
  if cmp -s "$work/data/$name.bin" "$work/data/$name.bin.real"; then
    echo "  $name: 同じ"
  else
    echo "  $name: byte 列が違う"
    status=1
  fi
done

# map を持つ message は、本物の protobuf の既定の書き出しが map の entry を
# 走査順（この機械では起動ごとに変わる hash 順）に並べる。nproto は key の昇順に
# 並べるので、比べる相手は protobuf の決定的な書き出し（SetSerializationDeterministic）
# にする。これが「key の昇順」という正規の形。
if cmp -s "$work/data/user_history.bin" \
          "$work/data/user_history.bin.deterministic"; then
  echo "  user_history: 同じ（protobuf の決定的な書き出しと一致）"
else
  echo "  user_history: byte 列が違う（決定的な書き出しと比べて）"
  status=1
fi

if [ "$status" -ne 0 ]; then
  echo "interop: FAILED"
  exit 1
fi
echo "interop: all passed"
