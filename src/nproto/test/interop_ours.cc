// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

/* nproto の生成物が本物の protobuf と同じ byte 列を読み書きできることを確かめる、
   nproto 側の program。走らせ方は src/nproto/test/run_interop.sh。 */
// nproto 側。本物の protobuf と同じ翻訳単位に置けない（名前が同じ）ので別の program。
#include <cstdio>
#include <string>
#include <vector>

#include "data_manager/dataset.nproto.h"
#include "prediction/user_history_predictor.nproto.h"
#include "protocol/candidate_window.nproto.h"
#include "protocol/commands.nproto.h"
#include "protocol/config.nproto.h"

namespace {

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

int failures = 0;
void Check(bool ok, const char* what) {
  if (!ok) {
    std::printf("FAIL ours: %s\n", what);
    ++failures;
  }
}

// SessionCommand（nested composition_events を持つ）
std::string MakeSessionCommand() {
  ::mozc::commands::SessionCommand command;
  command.set_type(::mozc::commands::SessionCommand::SUBMIT);
  command.set_id(123);
  auto* event = command.add_composition_events();
  event->set_composition_string("a");
  event->set_probability(0.5);
  auto* event2 = command.add_composition_events();
  event2->set_composition_string("b");
  std::string bytes;
  Check(command.SerializeToString(&bytes), "SessionCommand serialize");
  return bytes;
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

// Output + Preedit(group) + CandidateWindow(group, 自己再帰) + Config(既定値, NONE)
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

  std::string bytes;
  Check(output.SerializeToString(&bytes), "Output serialize");
  return bytes;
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

// UserHistory: packed fixed64、unpacked fixed32、map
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
  (*form->mutable_character_form_map()->mutable_values())[5] = 7;
  (*form->mutable_character_form_map()->mutable_values())[9] = 2;
  std::string bytes;
  Check(history.SerializeToString(&bytes), "UserHistory serialize");
  return bytes;
}

bool CheckUserHistory(const std::string& bytes) {
  ::mozc::user_history_predictor::UserHistory history;
  if (!history.ParseFromString(bytes)) return false;
  const auto& entry = history.entries(0);
  return entry.key() == "key" && entry.next_entry_fps_size() == 2 &&
         entry.next_entry_fps(0) == 0x1122334455667788ull &&
         entry.inner_segment_boundary_size() == 2 &&
         entry.inner_segment_boundary(1) == 2 &&
         history.character_form_history().character_form_map().find(5)->second == 7;
}

std::string MakeDataset() {
  ::mozc::DataSetMetadata metadata;
  metadata.add_entries()->set_name("a");
  metadata.mutable_entries(0)->set_offset(10);
  metadata.mutable_entries(0)->set_size(20);
  metadata.add_entries()->set_name("b");
  metadata.mutable_entries(1)->set_offset(30);
  std::string bytes;
  Check(metadata.SerializeToString(&bytes), "DataSetMetadata serialize");
  return bytes;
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
    if (!Write(dir + "/session_command.bin", MakeSessionCommand())) return 1;
    if (!Write(dir + "/output.bin", MakeOutput())) return 1;
    if (!Write(dir + "/user_history.bin", MakeUserHistory())) return 1;
    if (!Write(dir + "/dataset.bin", MakeDataset())) return 1;
    std::printf("nproto 側: byte 列を書いた\n");
    return 0;
  }
  if (mode != "read") return 2;

  std::string bytes;
  bytes.clear();
  if (!Read(dir + "/session_command.bin.real", &bytes) ||
      !CheckSessionCommand(bytes)) {
    std::printf("FAIL ours: SessionCommand from real protobuf\n");
    ++failures;
  }
  if (!Read(dir + "/output.bin.real", &bytes) || !CheckOutput(bytes)) {
    std::printf("FAIL ours: Output from real protobuf\n");
    ++failures;
  }
  bytes.clear();
  if (!Read(dir + "/user_history.bin.real", &bytes) ||
      !CheckUserHistory(bytes)) {
    std::printf("FAIL ours: UserHistory from real protobuf\n");
    ++failures;
  }
  if (!Read(dir + "/dataset.bin.real", &bytes) || !CheckDataset(bytes)) {
    std::printf("FAIL ours: DataSetMetadata from real protobuf\n");
    ++failures;
  }
  if (failures != 0) return 1;
  std::printf("nproto 側: 本物の protobuf の byte 列を全部読めた\n");
  return 0;
}
