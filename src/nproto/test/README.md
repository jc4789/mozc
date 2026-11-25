<!--
SPDX-FileCopyrightText: Nocturne contributors

SPDX-License-Identifier: Apache-2.0
-->

# nproto の試験

`nproto` は Mozc の proto2 を `protoc --cpp_out` 無しで使うための runtime と生成器。
ここには、その三つを確かめる試験がある。どれもリポジトリの根から走らせる。

| 試験 | 何を見るか | 走らせ方 |
| --- | --- | --- |
| wire と容器 | varint（負数の 10 byte を含む）、fixed、group の読み飛ばし、知らない field、`RepeatedField` / `RepeatedPtrField` / `Map` の口 | `src/nproto/test/run_wire.sh` |
| 契約 | Mozc の呼ぶ側がそのまま書ける形（enum 定数、helper、repeated、map、既定値、自己再帰、group、`ForEachStringField`、`DebugString`、必須 field） | `src/nproto/test/run_contract.sh` |
| 本物との相互運用 | 生成物と本物の protobuf が同じ byte 列を読み書きできるか。`SessionCommand`（入れ子）、`Output`（`Preedit` の group、自己再帰する `CandidateWindow`）、`Config`（既定値と `NONE`）、`UserHistory`（packed の `fixed64`、unpacked の `fixed32`、map）、`DataSetMetadata` | `src/nproto/test/run_interop.sh` |
| text format | 本物の `.textproto`（`src/data/test/renderer/win32`）を読んで書き戻し、もう一度読む | `src/nproto/test/run_textproto.sh` |

## 本物の protobuf との相互運用について

生成物は本物の protobuf と **同じ名前・同じ名前空間** の class を出す（Mozc の
呼ぶ側を書き換えないため）。そのため両方を一つの program に link できない。
`run_interop.sh` は二つの program を作り、file を介して byte 列を渡し合う。

`map` field の書き出し順は、nproto が **key の昇順**、本物の protobuf の既定は
**その場の hash 順**（起動ごとに変わる）。nproto は Mozc が直列化した byte 列を
hash する（`config/config_handler.cc`、`engine/data_loader.cc`）ので、順序を
固定する。試験では本物の protobuf の決定的な書き出し
（`SetSerializationDeterministic`）と比べる。これは key の昇順を作る正規の形。

## この機械の protobuf について

`libprotobuf 36.1.0` は、parse した `map` の `find` / `count` / `at` が当たらない
ことがある（反復は正しい）。`src/nproto/test/interop_real.cc` はそのため、map の
中身を反復で集めて比べている。
