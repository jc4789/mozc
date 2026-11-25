// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

/* この機械の libprotobuf 36.1.0 で確かめた、移植の前提になる二つの事実（nproto の試験の前提）。
   どちらも nproto の側では正しく振る舞うので、Nocturne の像には影響しない。しかし **本物の
   protobuf と比べる試験を書く時に踏む**ので、ここに残す。

   1. map の直列化の順が、既定では起動ごとに変わる。
      protobuf は map を hash の順に書く。同じ object を同じ process で二度書けば同じバイト列だが、
      process を起こし直すと順序が変わる（実測：8 回の起動で順序が入れ替わった）。決まった順に
      するには SerializeToString の前に SetSerializationDeterministic(true) を要る。
      → mozc は `CityFingerprint(config.SerializeAsString())` のように **バイト列をハッシュして
      変化を見る**（config/config_handler.cc:201,218,226、engine/data_loader.cc:75）。上流の
      protobuf のままだと、この指紋は起動ごとに変わり得る。nproto は key の昇順に書くので、
      この問題が無い（nproto の試験が順序を固定している）。

   2. ParseFromString の後、map の find / count / at が当たらないことがある。
      実測：二つの entry を持つ map を parse した後、find(5) と count(5) が 1000 回の試行で
      1200 回とも外れた（count は 1 を返すべき所で 0、find は end() を返す）。反復は正しく
      両方の entry を出す。つまり **反復は正しく、添字の照合だけが壊れる**。
      → mozc の `config/character_form_manager.cc` は map に find / end / try_emplace /
      operator[] を使う（105, 120, 170, 178 行）。上流の protobuf の上では、この機械で
      同じ壊れ方をする可能性がある。nproto の Map は std::map なので、この問題が無い。

   どちらも「本物の protobuf の方が正しい」とは言えない類の不具合である。だから比較の試験は
   protobuf の側を決定的な書き出しに合わせ、照合は反復で行う（test/interop_real.cc）。
   Nocturne の実装（nproto）は、この二つのどちらも踏まない。 */