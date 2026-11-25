// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

/* Mozc の呼ぶ側が実際に使う形を、生成物にそのまま書いてみる試験。
   ここが通れば、呼ぶ側を書き換えずに nproto へ載せられる。

   field 番号の定数、class の中の enum 定数、平坦な enum の helper、repeated の
   容器、map、既定値、負の enum、自己再帰、group、ForEachStringField、
   DebugString、必須 field の検査を一通り触る。

   走らせ方（リポジトリの根で）:
     src/nproto/test/run_contract.sh */
// 実際の Mozc の呼ぶ側の形を、生成物に対してそのまま書いてみる試験。
// ここが通れば、呼ぶ側の書き換えが要らない。
#include <cstdio>
#include <string>
#include <vector>

#include "prediction/user_history_predictor.nproto.h"
#include "protocol/candidate_window.nproto.h"
#include "protocol/commands.nproto.h"
#include "protocol/config.nproto.h"
#include "protocol/user_dictionary_storage.nproto.h"
#include "protocol/state.nproto.h"

using namespace mozc;
int failures = 0;
void Check(bool ok, const char* what) {
  if (!ok) { std::printf("FAIL: %s\n", what); ++failures; }
}

int main() {
  // 1) file scope の enum 定数を非修飾で使う（commands::CONVERSION など）
  Check(commands::CONVERSION == 0, "commands::CONVERSION");
  Check(commands::PREDICTION == 1, "commands::PREDICTION");
  Check(commands::MAIN == 0, "commands::MAIN");
  Check(commands::CASCADE == 1, "commands::CASCADE");
  Check(commands::USER_DICTIONARY == 1, "commands::USER_DICTIONARY");

  // 2) class scope の enum 定数
  Check(config::Config::FULL_WIDTH == 1, "Config::FULL_WIDTH");
  Check(commands::CandidateAttribute::DEFAULT_ATTRIBUTE == 0, "file scope enum 定数");
  Check(commands::SessionCommand::SUBMIT == 2, "class の中の enum 定数");
  Check(commands::SessionCommand::NONE == 0, "class の中の enum 定数 (0)");

  // 3) enum helper を非修飾でも class 経由でも呼ぶ
  Check(config::Config::CharacterForm_IsValid(1), "CharacterForm_IsValid");
  Check(user_dictionary::UserDictionary_PosType_IsValid(3), "flattened IsValid");
  Check(user_dictionary::UserDictionary_PosType_PosType_MAX == 44, "flattened MAX");
  Check(user_dictionary::UserDictionary::PosType_MAX == user_dictionary::UserDictionary_PosType_PosType_MAX,
        "class scope MAX == flattened MAX");
  Check(user_dictionary::UserDictionary::SUGGESTION_ONLY == 3, "UserDictionary::SUGGESTION_ONLY");

  config::Config::CharacterForm mode = config::Config::FULL_WIDTH;
  Check(config::Config::CharacterForm_Parse("FULL_WIDTH", &mode), "CharacterForm_Parse");
  Check(mode == config::Config::FULL_WIDTH, "Parse の結果");
  const std::string name = commands::KeyEvent::SpecialKey_Name(1);
  Check(!name.empty(), "SpecialKey_Name が std::string に入る");

  // 4) repeated の容器（Add(std::move(...)) と DeleteSubrange と Reserve）
  user_dictionary::UserDictionaryStorage storage;
  storage.mutable_dictionaries()->Reserve(4);
  user_dictionary::UserDictionary dict;
  dict.set_id(1);
  user_dictionary::UserDictionary::Entry entry;
  entry.set_key("key");
  entry.set_value("value");
  dict.mutable_entries()->Add(std::move(entry));
  dict.mutable_entries()->Add();
  *storage.add_dictionaries() = dict;
  Check(storage.dictionaries_size() == 1, "dictionaries_size");
  Check(storage.dictionaries(0).entries_size() == 2, "entries_size");
  storage.mutable_dictionaries()->DeleteSubrange(0, 1);
  Check(storage.dictionaries_size() == 0, "DeleteSubrange");

  // 5) map（find / try_emplace / operator[] / 反復）
  user_history_predictor::UserHistory history;
  auto* map = history.mutable_character_form_history()->mutable_character_form_map();
  auto [it, inserted] = map->try_emplace(0x30, 1);
  Check(inserted, "map try_emplace");
  it->second = 2;
  Check(map->find(0x30) != map->end(), "map find");
  Check(map->find(0x30)->second == 2, "map find の値");
  int seen = 0;
  for (const auto& [key, value] : *map) { (void)key; (void)value; ++seen; }
  Check(seen == 1, "map 反復");
  (*map)[0x31] = 3;
  Check(map->size() == 2, "map operator[]");

  // map の反復順は key の昇順に固定してある（Mozc は直列化した byte 列を hash
  // するので、順序が揺れると config の再読み込みが起きる）。
  nproto::Map<uint32_t, uint32_t> ordered;
  for (uint32_t k : {9u, 3u, 40u, 1u, 17u, 5u}) ordered.try_emplace(k, k * 2);
  std::string order;
  for (const auto& [key, value] : ordered) {
    (void)value;
    order += std::to_string(key) + " ";
  }
  Check(order == "1 3 5 9 17 40 ", "map の反復は key の昇順");

  // 6) 既定値と negative enum
  config::Config fresh;
  Check(fresh.session_keymap() == config::Config::NONE, "session_keymap の既定値は NONE");
  Check(!fresh.has_session_keymap(), "既定では present でない");
  fresh.set_session_keymap(config::Config::NONE);
  Check(fresh.has_session_keymap(), "設定すると present");
  std::string bytes = fresh.SerializeAsString();
  Check(bytes.size() >= 11, "NONE(-1) は 10 byte の varint");

  // 7) 自己再帰
  commands::CandidateWindow window;
  window.set_size(0);
  window.set_position(0);
  window.mutable_sub_candidate_window()->mutable_sub_candidate_window();
  Check(window.has_sub_candidate_window(), "sub_candidate_window");
  Check(window.sub_candidate_window().has_sub_candidate_window(), "二段の sub_candidate_window");

  // 8) group
  commands::Output output;
  auto* segment = output.mutable_preedit()->add_segment();
  segment->set_annotation(commands::Preedit::Segment::UNDERLINE);
  segment->set_value("x");
  segment->set_value_length(1);
  output.mutable_preedit()->set_cursor(1);
  Check(output.preedit().segment_size() == 1, "group(segment) の追加");
  Check(output.IsInitialized(), "Output は初期化済み");

  // 9) ForEachStringField
  int strings = 0;
  ForEachStringField(&output, [&](std::string& s) { (void)s; ++strings; });
  Check(strings == 1, "ForEachStringField が segment.value を拾う");

  // 10) DebugString / operator<<
  const std::string debug = output.DebugString();
  Check(!debug.empty(), "DebugString");
  Check(debug.find("Segment") != std::string::npos, "group は大文字名で出る");

  // 11) 必須 field が欠けたら直列化しない
  commands::CandidateWindow incomplete;
  std::string out;
  Check(!incomplete.SerializeToString(&out), "必須が欠けたら失敗する");
  Check(!incomplete.IsInitialized(), "IsInitialized が false");

  if (failures == 0) std::printf("contract test: all passed\n%s", debug.c_str());
  return failures == 0 ? 0 : 1;
}
