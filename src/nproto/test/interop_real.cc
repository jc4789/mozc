// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

/* nproto の生成物と本物の protobuf が同じ byte 列を読み書きできることを確かめる、
   本物の protobuf 側の program。両者は class の名前も名前空間も同じなので、同じ
   翻訳単位にも同じ program にも置けない。二つの program が file を介して byte 列を
   渡し合う形にしてある。

   走らせ方は src/nproto/test/run_interop.sh。 */
#include <cstdio>
#include <map>
#include <string>

#include "data_manager/dataset.pb.h"
#include "prediction/user_history_predictor.pb.h"
#include "protocol/candidate_window.pb.h"
#include "protocol/commands.pb.h"
#include "protocol/config.pb.h"

#include "google/protobuf/io/coded_stream.h"
#include "google/protobuf/io/zero_copy_stream_impl_lite.h"

namespace {

int failures = 0;

void Check(bool ok, const char* what) {
  if (!ok) {
    std::printf("FAIL real: %s\n", what);
    ++failures;
  }
}

bool Write(const std::string& path, const std::string& bytes) {
  FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) return false;
  std::fwrite(bytes.data(), 1, bytes.size(), f);
  std::fclose(f);
  return true;
}

bool Read(const std::string& path, std::string* bytes) {
  FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return false;
  char buf[8192];
  size_t n;
  while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) bytes->append(buf, n);
  std::fclose(f);
  return true;
}

// 本物の protobuf で同じ内容を組んで書き戻す。byte 列が nproto と一致するか見る。
std::string MakeSessionCommand() {
  ::mozc::commands::SessionCommand command;
  command.set_type(::mozc::commands::SessionCommand::SUBMIT);
  command.set_id(123);
  auto* event = command.add_composition_events();
  event->set_composition_string("a");
  event->set_probability(0.5);
  command.add_composition_events()->set_composition_string("b");
  return command.SerializeAsString();
}

bool CheckSessionCommand(const std::string& bytes) {
  ::mozc::commands::SessionCommand command;
  if (!command.ParseFromString(bytes)) return false;
  return command.type() == ::mozc::commands::SessionCommand::SUBMIT &&
         command.id() == 123 && command.composition_events_size() == 2 &&
         command.composition_events(0).composition_string() == "a" &&
         command.composition_events(0).probability() == 0.5 &&
         command.composition_events(1).composition_string() == "b";
}

std::string MakeOutput() {
  ::mozc::commands::Output output;
  output.set_id(5);
  output.set_mode(::mozc::commands::HIRAGANA);
  auto* preedit = output.mutable_preedit();
  preedit->set_cursor(3);
  auto* segment = preedit->add_segment();
  segment->set_annotation(::mozc::commands::Preedit::Segment::UNDERLINE);
  segment->set_value("あい");
  segment->set_value_length(2);
  auto* segment2 = preedit->add_segment();
  segment2->set_annotation(::mozc::commands::Preedit::Segment::HIGHLIGHT);
  segment2->set_value("う");
  segment2->set_value_length(1);

  auto* window = output.mutable_candidate_window();
  window->set_size(1);
  window->set_position(0);
  window->mutable_sub_candidate_window()->set_size(1);
  window->mutable_sub_candidate_window()->set_position(2);
  window->mutable_sub_candidate_window()->mutable_sub_candidate_window()->set_size(0);
  window->mutable_sub_candidate_window()->mutable_sub_candidate_window()->set_position(0);
  auto* candidate = window->add_candidate();
  candidate->set_index(0);
  candidate->set_value("候補");
  candidate->set_id(11);

  auto* config = output.mutable_config();
  config->set_verbose_level(0);
  config->set_session_keymap(::mozc::config::Config::NONE);
  config->set_preedit_method(::mozc::config::Config::ROMAN);
  return output.SerializeAsString();
}

bool CheckOutput(const std::string& bytes) {
  ::mozc::commands::Output output;
  if (!output.ParseFromString(bytes)) return false;
  const auto& window = output.candidate_window();
  return output.id() == 5 && output.preedit().segment_size() == 2 &&
         output.preedit().segment(0).value() == "あい" &&
         window.candidate_size() == 1 && window.candidate(0).value() == "候補" &&
         window.sub_candidate_window().size() == 1 &&
         window.sub_candidate_window().position() == 2 &&
         output.config().session_keymap() == ::mozc::config::Config::NONE;
}

// 決定的な書き出し。map の entry を key の昇順に並べる、protobuf の正規の形。
std::string SerializeDeterministic(const google::protobuf::MessageLite& message) {
  std::string bytes;
  google::protobuf::io::StringOutputStream stream(&bytes);
  google::protobuf::io::CodedOutputStream coded(&stream);
  coded.SetSerializationDeterministic(true);
  message.SerializeToCodedStream(&coded);
  coded.Trim();
  return bytes;
}

std::string MakeUserHistoryDeterministic() {
  ::mozc::user_history_predictor::UserHistory history;
  auto* entry = history.add_entries();
  entry->set_key("key");
  entry->set_value("value");
  entry->add_next_entry_fps(0x1122334455667788ull);
  entry->add_next_entry_fps(0x99aabbccddeeff00ull);
  entry->add_inner_segment_boundary(1);
  entry->add_inner_segment_boundary(2);
  auto* form = history.mutable_character_form_history();
  form->set_last_number_form(3);
  (*form->mutable_character_form_map())[5] = 7;
  (*form->mutable_character_form_map())[9] = 2;
  return SerializeDeterministic(history);
}

std::string MakeUserHistory() {
  ::mozc::user_history_predictor::UserHistory history;
  auto* entry = history.add_entries();
  entry->set_key("key");
  entry->set_value("value");
  entry->add_next_entry_fps(0x1122334455667788ull);
  entry->add_next_entry_fps(0x99aabbccddeeff00ull);
  entry->add_inner_segment_boundary(1);
  entry->add_inner_segment_boundary(2);
  auto* form = history.mutable_character_form_history();
  form->set_last_number_form(3);
  (*form->mutable_character_form_map())[5] = 7;
  (*form->mutable_character_form_map())[9] = 2;
  return history.SerializeAsString();
}

bool CheckUserHistory(const std::string& bytes) {
  ::mozc::user_history_predictor::UserHistory history;
  if (!history.ParseFromString(bytes)) return false;
  const auto& entry = history.entries(0);
  if (!(entry.key() == "key" && entry.next_entry_fps_size() == 2 &&
        entry.next_entry_fps(0) == 0x1122334455667788ull &&
        entry.inner_segment_boundary_size() == 2 &&
        entry.inner_segment_boundary(1) == 2)) {
    return false;
  }
  /* この機械の libprotobuf 36.1.0 は、parse した map の find/count/at が
     当たらないことがある（同じ host の最小の再現で 500 回中 500 回外れた）。
     反復は正しいので、反復で中身を集めて比べる。 */
  ::std::map<uint32_t, uint32_t> form_map;
  for (const auto& [key, value] :
       history.character_form_history().character_form_map()) {
    form_map[key] = value;
  }
  return form_map.size() == 2 && form_map[5] == 7 && form_map[9] == 2;
}

std::string MakeDataset() {
  ::mozc::DataSetMetadata metadata;
  metadata.add_entries()->set_name("a");
  metadata.mutable_entries(0)->set_offset(10);
  metadata.mutable_entries(0)->set_size(20);
  metadata.add_entries()->set_name("b");
  metadata.mutable_entries(1)->set_offset(30);
  return metadata.SerializeAsString();
}

bool CheckDataset(const std::string& bytes) {
  ::mozc::DataSetMetadata metadata;
  if (!metadata.ParseFromString(bytes)) return false;
  return metadata.entries_size() == 2 && metadata.entries(0).name() == "a" &&
         metadata.entries(0).offset() == 10 && metadata.entries(1).offset() == 30;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) return 2;
  const std::string mode = argv[1];
  const std::string dir = argv[2];
  if (mode == "write") {
    if (!Write(dir + "/session_command.bin.real", MakeSessionCommand())) return 1;
    if (!Write(dir + "/output.bin.real", MakeOutput())) return 1;
    if (!Write(dir + "/user_history.bin.real", MakeUserHistory())) return 1;
    if (!Write(dir + "/user_history.bin.deterministic",
               MakeUserHistoryDeterministic())) {
      return 1;
    }
    if (!Write(dir + "/dataset.bin.real", MakeDataset())) return 1;
    std::printf("本物の protobuf 側: byte 列を書いた\n");
    return 0;
  }
  if (mode != "read") return 2;

  std::string bytes;
  bytes.clear();
  if (!Read(dir + "/session_command.bin", &bytes) ||
      !CheckSessionCommand(bytes)) {
    std::printf("FAIL real: SessionCommand from nproto\n");
    ++failures;
  }
  bytes.clear();
  if (!Read(dir + "/output.bin", &bytes) || !CheckOutput(bytes)) {
    std::printf("FAIL real: Output from nproto\n");
    ++failures;
  }
  bytes.clear();
  if (!Read(dir + "/user_history.bin", &bytes) || !CheckUserHistory(bytes)) {
    std::printf("FAIL real: UserHistory from nproto\n");
    ++failures;
  }
  bytes.clear();
  if (!Read(dir + "/dataset.bin", &bytes) || !CheckDataset(bytes)) {
    std::printf("FAIL real: DataSetMetadata from nproto\n");
    ++failures;
  }
  if (failures != 0) return 1;
  std::printf("本物の protobuf 側: nproto の byte 列を全部読めた\n");
  return 0;
}
