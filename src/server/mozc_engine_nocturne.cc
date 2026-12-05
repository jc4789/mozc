// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// Nocturne の入力方式のエンジンとしての Mozc（C:\Programs\Mozc\Mozc.NOS）。
//
// サービス textinput がこのプログラムを利用者ごとにその利用者の身元で起動し、UI の契約の input_method の関数
// （<nocturne/ui.h>）で求めを渡す。
// 求めは Mozc の SessionHandler の命令（commands::Command）に変え、答えの commands::Output を組成、区切り、
// 確定の文、消す範囲、候補の一覧の頁、直接入力の状態にして返す。サービスの session 一つに Mozc の session 一つを
// 作る。データセットは .NOS と同じフォルダーの mozc.data、利用者のデータはアプリのデータのフォルダーに置く
// （base/system_util_nocturne.cc）。
//
// 文字の数で表す Mozc の位置（preedit の cursor、区切りの value_length、deletion_range）は、UTF-8 の byte に
// 変えて返す。

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <nocturne/core.h>
#include <nocturne/ui.h>

#include "nbase/log.h"
#include "nbase/status.h"
#include "nbase/string.h"
#include "base/system_util.h"
#include "composer/key_event_util.h"
#include "config/config_handler.h"
#include "data_manager/data_manager.h"
#include "engine/engine.h"
#include "protocol/candidate_window.nproto.h"
#include "protocol/commands.nproto.h"
#include "session/key_info_util.h"
#include "session/session_handler.h"

namespace mozc {
namespace {

using commands::KeyEvent;
using commands::Output;
using commands::SessionCommand;

// 保存していない最初の確定から、利用者のデータ（変換の履歴など）を保存するまでの時間。
constexpr uint64_t kSyncAfterNs = 30ull * 1000000000ull;

// ---------------------------------------------------------------------------
// UTF-8 の文字の数と byte の数
// ---------------------------------------------------------------------------

// text の先頭から chars 文字の byte の数（text が短ければ全部）。
size_t BytesOfLeadingChars(nbase::string_view text, size_t chars) {
  size_t at = 0;
  while (chars > 0 && at < text.size()) {
    ++at;
    while (at < text.size() && (static_cast<uint8_t>(text[at]) & 0xC0) == 0x80) ++at;
    --chars;
  }
  return at;
}

// text の終わりから chars 文字の byte の数（text が短ければ全部）。
size_t BytesOfTrailingChars(nbase::string_view text, size_t chars) {
  size_t at = text.size();
  while (chars > 0 && at > 0) {
    --at;
    while (at > 0 && (static_cast<uint8_t>(text[at]) & 0xC0) == 0x80) --at;
    --chars;
  }
  return text.size() - at;
}

// ---------------------------------------------------------------------------
// キー
// ---------------------------------------------------------------------------

struct SpecialKeyName {
  uint32_t ui;
  KeyEvent::SpecialKey mozc;
};

// UI の名のキーと Mozc の特別なキー。同じ物が両方にあるものだけ。
constexpr SpecialKeyName kSpecialKeys[] = {
    {UI_KEY_BACKSPACE, KeyEvent::BACKSPACE},
    {UI_KEY_TAB, KeyEvent::TAB},
    {UI_KEY_ENTER, KeyEvent::ENTER},
    {UI_KEY_ESC, KeyEvent::ESCAPE},
    {' ', KeyEvent::SPACE},
    {UI_KEY_UP, KeyEvent::UP},
    {UI_KEY_DOWN, KeyEvent::DOWN},
    {UI_KEY_LEFT, KeyEvent::LEFT},
    {UI_KEY_RIGHT, KeyEvent::RIGHT},
    {UI_KEY_HOME, KeyEvent::HOME},
    {UI_KEY_END, KeyEvent::END},
    {UI_KEY_PGUP, KeyEvent::PAGE_UP},
    {UI_KEY_PGDN, KeyEvent::PAGE_DOWN},
    {UI_KEY_INSERT, KeyEvent::INSERT},
    {UI_KEY_DELETE, KeyEvent::DEL},
    {UI_KEY_F1, KeyEvent::F1},
    {UI_KEY_F2, KeyEvent::F2},
    {UI_KEY_F3, KeyEvent::F3},
    {UI_KEY_F4, KeyEvent::F4},
    {UI_KEY_F5, KeyEvent::F5},
    {UI_KEY_F6, KeyEvent::F6},
    {UI_KEY_F7, KeyEvent::F7},
    {UI_KEY_F8, KeyEvent::F8},
    {UI_KEY_F9, KeyEvent::F9},
    {UI_KEY_F10, KeyEvent::F10},
    {UI_KEY_F11, KeyEvent::F11},
    {UI_KEY_F12, KeyEvent::F12},
    {UI_KEY_F13, KeyEvent::F13},
    {UI_KEY_F14, KeyEvent::F14},
    {UI_KEY_F15, KeyEvent::F15},
    {UI_KEY_F16, KeyEvent::F16},
    {UI_KEY_F17, KeyEvent::F17},
    {UI_KEY_F18, KeyEvent::F18},
    {UI_KEY_F19, KeyEvent::F19},
    {UI_KEY_F20, KeyEvent::F20},
    {UI_KEY_F21, KeyEvent::F21},
    {UI_KEY_F22, KeyEvent::F22},
    {UI_KEY_F23, KeyEvent::F23},
    {UI_KEY_F24, KeyEvent::F24},
    {UI_KEY_HANKAKU_ZENKAKU, KeyEvent::HANKAKU},
    {UI_KEY_KANA, KeyEvent::KANA},
    {UI_KEY_HENKAN, KeyEvent::HENKAN},
    {UI_KEY_MUHENKAN, KeyEvent::MUHENKAN},
    {UI_KEY_CAPS, KeyEvent::CAPS_LOCK},
};

// 英語の配列の Alt+`。漢字キーの無い配列で入力方式を切り替えるキーで、Mozc の漢字キー（KANJI）として渡す。
constexpr ui_key_chord kKanjiChord = {'`', N_KEY_MODIFIER_ALT};

constexpr uint32_t kAppModifiers =
    N_KEY_MODIFIER_SHIFT | N_KEY_MODIFIER_CTRL | N_KEY_MODIFIER_ALT | N_KEY_MODIFIER_SUPER;

// 押したキーを Mozc のキーにする。Mozc が扱わないキー（修飾キーだけ、音量など）は偽。
bool ToMozcKey(const ui_method_key& key, KeyEvent* out) {
  const uint32_t modifiers = key.modifiers & kAppModifiers;
  if (key.key == kKanjiChord.key && modifiers == kKanjiChord.modifiers) {
    out->set_special_key(KeyEvent::KANJI);
    return true;
  }
  bool special = false;
  for (const SpecialKeyName& name : kSpecialKeys) {
    if (name.ui == key.key) {
      out->set_special_key(name.mozc);
      special = true;
      break;
    }
  }
  const bool control = (modifiers & (N_KEY_MODIFIER_CTRL | N_KEY_MODIFIER_ALT)) != 0;
  if (!special) {
    if (key.key < 0x20 || key.key >= UI_KEY_NAMED_FIRST) return false;
    if (key.key < 0x80) {
      out->set_key_code(key.key);
    } else {
      // ASCII の外の字（JIS 配列の ¥ など）は、そのまま組成に入る文として渡す。
      char text[4];
      size_t n = 0;
      const uint32_t c = key.key;
      if (c < 0x800) {
        text[n++] = static_cast<char>(0xC0 | (c >> 6));
      } else if (c < 0x10000) {
        text[n++] = static_cast<char>(0xE0 | (c >> 12));
        text[n++] = static_cast<char>(0x80 | ((c >> 6) & 0x3F));
      } else {
        text[n++] = static_cast<char>(0xF0 | (c >> 18));
        text[n++] = static_cast<char>(0x80 | ((c >> 12) & 0x3F));
        text[n++] = static_cast<char>(0x80 | ((c >> 6) & 0x3F));
      }
      text[n++] = static_cast<char>(0x80 | (c & 0x3F));
      out->set_key_string(std::string(text, n));
    }
  }
  if (modifiers & N_KEY_MODIFIER_CTRL) out->add_modifier_keys(KeyEvent::CTRL);
  if (modifiers & N_KEY_MODIFIER_ALT) out->add_modifier_keys(KeyEvent::ALT);
  // 字のキーのシフトは配列が字に入れてある（Shift+a は 'A'）。Mozc へは字だけを渡す。
  if ((modifiers & N_KEY_MODIFIER_SHIFT) && (special || control)) out->add_modifier_keys(KeyEvent::SHIFT);
  return true;
}

// Mozc の設定のキーマップで、直接入力の状態でも Mozc が使うキー（入力方式を入れるキーなど）を UI のキーにする。
std::vector<ui_key_chord> WakeChords(const config::Config& config) {
  std::vector<ui_key_chord> out;
  for (const KeyInformation info : KeyInfoUtil::ExtractSortedDirectModeKeys(config)) {
    const uint32_t mozc_modifiers = static_cast<uint32_t>(info >> 48);
    const auto special = static_cast<KeyEvent::SpecialKey>((info >> 32) & 0xFFFF);
    const uint32_t code = static_cast<uint32_t>(info & 0xFFFFFFFFu);
    uint32_t modifiers = 0;
    if (mozc_modifiers & (KeyEvent::CTRL | KeyEvent::LEFT_CTRL | KeyEvent::RIGHT_CTRL)) modifiers |= N_KEY_MODIFIER_CTRL;
    if (mozc_modifiers & (KeyEvent::ALT | KeyEvent::LEFT_ALT | KeyEvent::RIGHT_ALT)) modifiers |= N_KEY_MODIFIER_ALT;
    if (mozc_modifiers & (KeyEvent::SHIFT | KeyEvent::LEFT_SHIFT | KeyEvent::RIGHT_SHIFT)) modifiers |= N_KEY_MODIFIER_SHIFT;
    if (special == KeyEvent::KANJI) {
      out.push_back(kKanjiChord);
      continue;
    }
    if (special == KeyEvent::NO_SPECIALKEY) {
      if (code >= 0x20 && code < 0x7F) out.push_back({code, modifiers});
      continue;
    }
    for (const SpecialKeyName& name : kSpecialKeys) {
      if (name.mozc == special) {
        out.push_back({name.ui, modifiers});
        break;
      }
    }
  }
  return out;
}

commands::Context::InputFieldType FieldTypeOf(ui_input_content content) {
  return content == UI_INPUT_CONTENT_NUMBER ? commands::Context::NUMBER : commands::Context::NORMAL;
}

// ---------------------------------------------------------------------------
// session の状態
// ---------------------------------------------------------------------------

struct Candidate {
  uint32_t id;
  std::string label, text, about;
};

// 一つの session の、最後に答えた状態。Mozc を呼ばずに答える求め（離したキー）は、これをそのまま返す。
struct View {
  std::string preedit;
  uint32_t caret = 0;
  std::vector<ui_preedit_segment> segments;
  std::vector<Candidate> candidates;
  int32_t focused = -1;
  uint32_t total = 0;
  uint32_t first = 0;
  bool direct = false;
};

struct Session {
  uint64_t mozc = 0;
  std::string before, after;  // 最後のキーの caret の前後の文
  View view;
};

// Output の組成と候補の一覧を view に写す。
void ReadOutput(const Output& output, View* view) {
  view->preedit.clear();
  view->segments.clear();
  view->caret = 0;
  if (output.has_preedit()) {
    const commands::Preedit& preedit = output.preedit();
    for (int i = 0; i < preedit.segment_size(); ++i) {
      const commands::Preedit::Segment& segment = preedit.segment(i);
      ui_preedit_segment s{};
      s.offset = static_cast<uint32_t>(view->preedit.size());
      s.bytes = static_cast<uint32_t>(segment.value().size());
      switch (segment.annotation()) {
        case commands::Preedit::Segment::HIGHLIGHT:
          s.style = UI_SEGMENT_STYLE_HIGHLIGHT;
          break;
        case commands::Preedit::Segment::UNDERLINE:
          s.style = UI_SEGMENT_STYLE_UNDERLINE;
          break;
        default:
          s.style = UI_SEGMENT_STYLE_PLAIN;
          break;
      }
      view->segments.push_back(s);
      view->preedit += segment.value();
    }
    view->caret = static_cast<uint32_t>(BytesOfLeadingChars(view->preedit, preedit.cursor()));
  }

  view->candidates.clear();
  view->focused = -1;
  view->total = 0;
  view->first = 0;
  if (output.has_candidate_window()) {
    const commands::CandidateWindow& window = output.candidate_window();
    for (int i = 0; i < window.candidate_size(); ++i) {
      const commands::CandidateWindow::Candidate& c = window.candidate(i);
      Candidate out{static_cast<uint32_t>(c.id()), {}, c.value(), {}};
      if (c.has_annotation()) {
        out.label = c.annotation().shortcut();
        out.about = c.annotation().description();
      }
      if (window.has_focused_index() && c.index() == window.focused_index()) {
        view->focused = static_cast<int32_t>(i);
      }
      view->candidates.push_back(std::move(out));
    }
    view->total = window.size();
    view->first = window.candidate_size() > 0 ? window.candidate(0).index() : 0;
  }

  if (output.has_status()) view->direct = !output.status().activated();
}

// ---------------------------------------------------------------------------
// エンジン
// ---------------------------------------------------------------------------

class MozcEngine {
 public:
  ~MozcEngine() {
    if (method_ != nullptr) {
      ui_input_method_close(method_);
      method_ = nullptr;
    }
  }
  nbase::status Init(const n_startup_frame* sf);
  // 求めを一つ受けて答える。サービスが接続を閉じたら偽。
  bool Step();

 private:
  struct Answer {
    bool consumed = false;
    std::string commit;
    ui_deletion deletion{};
  };

  bool Eval(commands::Command* command);
  void Open(uint64_t field, ui_input_content content);
  void Close(uint64_t field);
  Answer Key(Session& session, const ui_method_request& request);
  Answer Send(Session& session, commands::Command* command);
  Answer Run(Session& session, SessionCommand::CommandType type, int32_t id);
  void Reply(const View* view, const Answer& answer);
  void Sync();

  ui_input_method* method_ = nullptr;
  std::unique_ptr<SessionHandler> handler_;
  std::unordered_map<uint64_t, Session> sessions_;
  std::vector<ui_key_chord> wake_;
  // 保存していない確定がある時の、保存する時刻（無ければ N_CLOCK_NEVER）。
  uint64_t sync_at_ = N_CLOCK_NEVER;
};

nbase::status MozcEngine::Init(const n_startup_frame* sf) {
  if (sf == nullptr || !sf->program) {
    return nbase::failed_precondition_error("startup frame has no program handle");
  }
  const std::string server_dir = SystemUtil::GetServerDirectory();
  const std::string data =
      server_dir.empty() ? std::string("mozc.data") : nbase::str_cat(server_dir, "\\mozc.data");
  DataManager::DMStatusOr manager = DataManager::CreateFromFile(data, DataManager::GetDataSetMagicNumber("oss"));
  if (!manager.ok()) {
    return nbase::status(manager.status().code(), nbase::str_cat(data, ": ", manager.status().message()));
  }
  nbase::status_or<std::unique_ptr<Engine>> engine = Engine::CreateEngine(*std::move(manager));
  if (!engine.ok()) return std::move(engine).status();
  handler_ = std::make_unique<SessionHandler>(*std::move(engine));
  wake_ = WakeChords(*config::ConfigHandler::GetSharedConfig());
  const ui_result opened = ui_input_method_open(&method_);
  if (opened < 0) return nbase::failed_precondition_error(nbase::str_cat("ui_input_method_open: ", opened));
  return nbase::ok_status();
}

bool MozcEngine::Eval(commands::Command* command) {
  if (handler_->EvalCommand(command)) return command->output().error_code() == Output::SESSION_SUCCESS;
  LOG(ERROR) << "SessionHandler::EvalCommand が止まった";
  return false;
}

void MozcEngine::Open(uint64_t field, ui_input_content content) {
  if (sessions_.contains(field)) return;
  commands::Command command;
  command.mutable_input()->set_type(commands::Input::CREATE_SESSION);
  command.mutable_input()->mutable_context()->set_input_field_type(FieldTypeOf(content));
  if (!Eval(&command)) return;
  Session& session = sessions_[field];
  session.mozc = command.output().id();
  ReadOutput(command.output(), &session.view);
  // CREATE_SESSION は欄の種類を見ないので、ここで渡す。
  if (content != UI_INPUT_CONTENT_NORMAL) {
    commands::Command field_type;
    field_type.mutable_input()->set_type(commands::Input::SEND_COMMAND);
    field_type.mutable_input()->set_id(session.mozc);
    field_type.mutable_input()->mutable_command()->set_type(SessionCommand::SWITCH_INPUT_FIELD_TYPE);
    field_type.mutable_input()->mutable_context()->set_input_field_type(FieldTypeOf(content));
    if (Eval(&field_type)) ReadOutput(field_type.output(), &session.view);
  }
}

void MozcEngine::Close(uint64_t field) {
  const auto found = sessions_.find(field);
  if (found == sessions_.end()) return;
  // DELETE_SESSION は利用者のデータを保存する。
  commands::Command command;
  command.mutable_input()->set_type(commands::Input::DELETE_SESSION);
  command.mutable_input()->set_id(found->second.mozc);
  Eval(&command);
  sessions_.erase(found);
  sync_at_ = N_CLOCK_NEVER;
}

MozcEngine::Answer MozcEngine::Send(Session& session, commands::Command* command) {
  Answer answer;
  command->mutable_input()->set_id(session.mozc);
  if (!Eval(command)) return answer;
  const Output& output = command->output();
  answer.consumed = output.has_consumed() && output.consumed();
  ReadOutput(output, &session.view);
  if (output.has_result() && output.result().type() == commands::Result::STRING) {
    answer.commit = output.result().value();
    if (sync_at_ == N_CLOCK_NEVER) sync_at_ = n_clock_after(kSyncAfterNs);
  }
  if (output.has_deletion_range() && output.deletion_range().offset() < 0) {
    // deletion_range は組成の始まり（caret）から数えた文字の範囲。前後の文の byte に変える。
    const size_t back = static_cast<size_t>(-static_cast<int64_t>(output.deletion_range().offset()));
    const size_t length = static_cast<size_t>(std::max<int32_t>(0, output.deletion_range().length()));
    answer.deletion.before = static_cast<uint32_t>(BytesOfTrailingChars(session.before, back));
    if (length > back) {
      answer.deletion.after = static_cast<uint32_t>(BytesOfLeadingChars(session.after, length - back));
    }
  }
  return answer;
}

MozcEngine::Answer MozcEngine::Key(Session& session, const ui_method_request& request) {
  if (!(request.key.flags & UI_METHOD_KEY_FLAGS_PRESSED)) return {};
  commands::Command command;
  command.mutable_input()->set_type(commands::Input::SEND_KEY);
  if (!ToMozcKey(request.key, command.mutable_input()->mutable_key())) return {};
  session.before.assign(request.before, request.before_bytes);
  session.after.assign(request.after, request.after_bytes);
  // 前後の文は変換の文脈になる（Mozc は SEND_KEY の context だけを見る）。
  commands::Context* context = command.mutable_input()->mutable_context();
  context->set_preceding_text(session.before);
  context->set_following_text(session.after);
  return Send(session, &command);
}

MozcEngine::Answer MozcEngine::Run(Session& session, SessionCommand::CommandType type, int32_t id) {
  commands::Command command;
  command.mutable_input()->set_type(commands::Input::SEND_COMMAND);
  command.mutable_input()->mutable_command()->set_type(type);
  if (type == SessionCommand::SUBMIT_CANDIDATE) command.mutable_input()->mutable_command()->set_id(id);
  return Send(session, &command);
}

void MozcEngine::Reply(const View* view, const Answer& answer) {
  ui_method_state state{};
  state.bytes = sizeof state;
  state.consumed = answer.consumed;
  state.commit = answer.commit.data();
  state.commit_bytes = answer.commit.size();
  state.deletion = answer.deletion;
  state.focused = -1;
  std::vector<ui_method_candidate> candidates;
  if (view != nullptr) {
    state.direct = view->direct;
    state.caret = view->caret;
    state.preedit = view->preedit.data();
    state.preedit_bytes = view->preedit.size();
    state.segments = view->segments.data();
    state.segments_count = view->segments.size();
    state.focused = view->focused;
    state.total = view->total;
    state.first = view->first;
    for (const Candidate& c : view->candidates) {
      ui_method_candidate out{};
      out.bytes = sizeof out;
      out.id = c.id;
      out.label = c.label.data();
      out.label_bytes = c.label.size();
      out.text = c.text.data();
      out.text_bytes = c.text.size();
      out.about = c.about.data();
      out.about_bytes = c.about.size();
      candidates.push_back(out);
    }
  }
  state.wake = wake_.data();
  state.wake_count = wake_.size();
  const ui_result r =
      ui_input_method_answer(method_, &state, candidates.data(), candidates.size(), sizeof(ui_method_candidate));
  LOG_IF(ERROR, r < 0) << "ui_input_method_answer: " << r;
}

void MozcEngine::Sync() {
  commands::Command command;
  command.mutable_input()->set_type(commands::Input::SYNC_DATA);
  Eval(&command);
  sync_at_ = N_CLOCK_NEVER;
}

bool MozcEngine::Step() {
  ui_method_request request{};
  request.bytes = sizeof request;
  const ui_result got = ui_input_method_take(method_, &request, sync_at_);
  if (got == -N_ERR_TIMEOUT) {
    Sync();
    return true;
  }
  if (got < 0) {
    if (got != -N_ERR_CLOSED) LOG(ERROR) << "ui_input_method_take: " << got;
    // サービスが接続を閉じた（利用者の最後のアプリが閉じた、入力方式が替わった）。保存してから終わる。
    Sync();
    return false;
  }

  if (request.kind == UI_METHOD_REQUEST_KIND_OPEN) Open(request.session, request.content);
  if (request.kind == UI_METHOD_REQUEST_KIND_CLOSE) {
    Close(request.session);
    Reply(nullptr, {});
    return true;
  }
  const auto found = sessions_.find(request.session);
  if (found == sessions_.end()) {
    Reply(nullptr, {});
    return true;
  }
  Session& session = found->second;
  Answer answer;
  switch (request.kind) {
    case UI_METHOD_REQUEST_KIND_KEY:
      answer = Key(session, request);
      break;
    case UI_METHOD_REQUEST_KIND_SUBMIT:
      answer = Run(session, SessionCommand::SUBMIT, 0);
      break;
    case UI_METHOD_REQUEST_KIND_CANCEL:
      answer = Run(session, SessionCommand::REVERT, 0);
      break;
    case UI_METHOD_REQUEST_KIND_CHOOSE:
      // id は Mozc の候補の id（負の数も使う）をそのまま渡したもの。
      answer = Run(session, SessionCommand::SUBMIT_CANDIDATE, static_cast<int32_t>(request.candidate));
      break;
    case UI_METHOD_REQUEST_KIND_CONTENT: {
      commands::Command command;
      command.mutable_input()->set_type(commands::Input::SEND_COMMAND);
      command.mutable_input()->mutable_command()->set_type(SessionCommand::SWITCH_INPUT_FIELD_TYPE);
      command.mutable_input()->mutable_context()->set_input_field_type(FieldTypeOf(request.content));
      Send(session, &command);
      break;
    }
    default:
      break;
  }
  Reply(&session.view, answer);
  return true;
}

}  // namespace
}  // namespace mozc

extern "C" int64_t n_process_entry(const n_startup_frame* sf) {
  mozc::MozcEngine engine;
  const nbase::status s = engine.Init(sf);
  if (!s.ok()) {
    LOG(ERROR) << "Mozc のエンジンを起動できない: " << s;
    return 1;
  }
  while (engine.Step()) {
  }
  return 0;
}
