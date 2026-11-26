// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// Nocturne のテキストの入力のエンジン（Mozc）。common/textinput_abi.h の
// エンジンの側で、上流の server/mozc_server_main.cc の代わり。
//
// 上流の形（server/mozc_server.cc と session/session_handler.cc）：
//   IPC（named pipe）で commands::Input を受け、SessionHandler::EvalCommand へ
//   渡し、commands::Output を直列化して返す。Session は欄ごとにあり、
//   CREATE_SESSION と DELETE_SESSION で SessionHandler の LRU に出し入れする。
//
// Nocturne の形（common/textinput_abi.h）：
//   サービス textinput が channel の端を handle 0 に渡して起こし、
//   struct n_textinput_engine_request を受け、struct n_textinput_engine_reply の
//   後ろに状態の記録（struct n_textinput_state）を返す。上流の proto は外へ出さない。
//
// 上流との対応（この file が持つ物）：
//   MozcServer::Run()                 → main() の loop
//   MozcServer::Process(request, out) → Eval()（要求 → commands::Command → 状態）
//   InitMozcAndMozcServer              → 無い（旗も IPC も無い）
//   EngineFactory::Create              → CreateEngine()（データは C:\Programs\Mozc\mozc.data）

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <utility>

#include "nbase/log.h"
#include "nbase/span.h"
#include "nbase/status.h"
#include "nbase/string.h"
#include "base/system_util.h"
#include "data_manager/data_manager.h"
#include "engine/engine.h"
#include "engine/engine_interface.h"
#include "protocol/commands.nproto.h"
#include "session/session_handler.h"
#include "textinput_abi.h"

// Nocturne の口。上流の見出しと名前がぶつからないよう、この file でだけ読む。
#include "nocturne.h"

namespace mozc {
namespace {

// 状態の記録の上限。common/textinput_abi.h の上限を全部足した物（ABI はこの名前を
// 持たないので、ここで ABI の値から作る。値を二つ持たない）。
constexpr size_t kStateMax = sizeof(n_textinput_state) + N_TEXTINPUT_PREEDIT_MAX +
                             N_TEXTINPUT_SEGMENT_MAX * sizeof(n_textinput_segment) +
                             N_TEXTINPUT_CANDIDATE_MAX *
                                 (N_TEXTINPUT_CANDIDATE_TEXT_MAX + N_TEXTINPUT_CANDIDATE_ABOUT_MAX +
                                  sizeof(n_textinput_candidate) + 7) +
                             N_TEXTINPUT_COMMIT_MAX + 16;

// ---------------------------------------------------------------------------
// 状態の記録（struct n_textinput_state とその後ろ）
// ---------------------------------------------------------------------------

// 一つの状態の記録の置き場。kStateMax を超えないように書き、超える物は
// 切る（切ったことを隠さない：黙って文を落とすより、上限に合わせて切る方が良い）。
//
// 記録の形（common/textinput_abi.h）：
//   頭（struct n_textinput_state）
//   組成の文（preedit_bytes）
//   区切り（segments 個の struct n_textinput_segment）
//   候補（candidates 個の struct n_textinput_candidate。それぞれの後ろに名と説明）
//   確定の文（commit_bytes）
class StateWriter {
 public:
  explicit StateWriter(nbase::span<uint8_t> out) : out_(out), used_(sizeof(n_textinput_state)) {
    std::memset(out_.data(), 0, out_.size());
    head()->flags = 0;
  }

  n_textinput_state* head() const {
    return reinterpret_cast<n_textinput_state*>(out_.data());
  }

  void SetPreedit(const commands::Output& output);
  void SetCandidates(const commands::CandidateWindow& window);
  void SetCommit(nbase::string_view text);

  // 記録の大きさを確定する。返りは 8 に揃えた次の記録の先。
  uint32_t Finish() {
    head()->bytes = static_cast<uint32_t>(used_);
    return N_TEXTINPUT_STATE_NEXT(used_);
  }

 private:
  bool Room(size_t bytes) const { return used_ + bytes <= out_.size(); }
  uint8_t* Reserve(size_t bytes) {
    uint8_t* at = out_.data() + used_;
    used_ += bytes;
    return at;
  }

  nbase::span<uint8_t> out_;
  size_t used_;
};

// UTF-8 の文を max_bytes まで（字の途中で切らない）に切る。
nbase::string_view ClipUtf8(nbase::string_view text, size_t max_bytes) {
  if (text.size() <= max_bytes) return text;
  size_t end = max_bytes;
  while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) {
    --end;
  }
  return text.substr(0, end);
}

void StateWriter::SetPreedit(const commands::Output& output) {
  if (!output.has_preedit()) {
    return;
  }
  const commands::Preedit& preedit = output.preedit();

  // 組成の文は Segment の value を繋いだ物（上流の Preedit に文そのものの欄は無い）。
  std::string text;
  for (int i = 0; i < preedit.segment_size(); ++i) {
    nbase::str_append(&text, preedit.segment(i).value());
  }
  const nbase::string_view clipped = ClipUtf8(text, N_TEXTINPUT_PREEDIT_MAX);
  if (!clipped.empty() && Room(clipped.size())) {
    std::memcpy(Reserve(clipped.size()), clipped.data(), clipped.size());
    head()->preedit_bytes = static_cast<uint32_t>(clipped.size());
  }

  // 区切り。Segment の value のバイトの位置を、切った文の中で数える。
  uint32_t count = 0;
  size_t offset = 0;
  n_textinput_segment* segments = nullptr;
  if (const size_t room = (out_.size() - used_) / sizeof(n_textinput_segment); room > 0) {
    segments = reinterpret_cast<n_textinput_segment*>(out_.data() + used_);
    for (int i = 0; i < preedit.segment_size() && count < N_TEXTINPUT_SEGMENT_MAX && count < room; ++i) {
      const nbase::string_view value(preedit.segment(i).value());
      if (offset + value.size() > head()->preedit_bytes) {
        break;  // 切った文の外を指す区切りは置かない
      }
      n_textinput_segment& segment = segments[count];
      segment.offset = static_cast<uint32_t>(offset);
      segment.bytes = static_cast<uint32_t>(value.size());
      switch (preedit.segment(i).annotation()) {
        case commands::Preedit::Segment::HIGHLIGHT:
          segment.annotation = N_TEXTINPUT_SEGMENT_HIGHLIGHT;
          break;
        case commands::Preedit::Segment::UNDERLINE:
          segment.annotation = N_TEXTINPUT_SEGMENT_UNDERLINE;
          break;
        case commands::Preedit::Segment::NONE:
        default:
          segment.annotation = N_TEXTINPUT_SEGMENT_PLAIN;
          break;
      }
      segment.reserved = 0;
      offset += value.size();
      ++count;
    }
  }
  if (count) {
    Reserve(count * sizeof(n_textinput_segment));
    head()->segments = count;
  }
  if (preedit.segment_size() > 0) {
    head()->flags |= N_TEXTINPUT_COMPOSING;
  }

  // caret。上流の cursor は文字（Unicode のスカラー値）の数なので、バイトへ直す。
  const uint32_t characters = preedit.has_cursor() ? preedit.cursor() : 0;
  size_t caret = 0;
  uint32_t seen = 0;
  while (caret < head()->preedit_bytes && seen < characters) {
    ++caret;
    while (caret < head()->preedit_bytes &&
           (static_cast<unsigned char>(text[caret]) & 0xC0) == 0x80) {
      ++caret;
    }
    ++seen;
  }
  head()->caret = static_cast<uint32_t>(caret);
}

void StateWriter::SetCandidates(const commands::CandidateWindow& window) {
  if (window.candidate_size() == 0) {
    return;  // 候補の窓を閉じる。flags は立てない。
  }
  head()->flags |= N_TEXTINPUT_CANDIDATES;
  head()->focused = window.has_focused_index() ? window.focused_index() : 0;

  uint32_t count = 0;
  for (int i = 0; i < window.candidate_size() && count < N_TEXTINPUT_CANDIDATE_MAX; ++i) {
    const commands::CandidateWindow::Candidate& candidate = window.candidate(i);
    const nbase::string_view name = ClipUtf8(candidate.value(), N_TEXTINPUT_CANDIDATE_TEXT_MAX);
    nbase::string_view about;
    if (candidate.has_annotation() && !candidate.annotation().description().empty()) {
      about = ClipUtf8(candidate.annotation().description(), N_TEXTINPUT_CANDIDATE_ABOUT_MAX);
    }
    const size_t bytes = sizeof(n_textinput_candidate) + name.size() + about.size();
    const size_t padded = N_TEXTINPUT_CANDIDATE_NEXT(bytes);
    if (!Room(padded)) break;
    n_textinput_candidate* out = reinterpret_cast<n_textinput_candidate*>(Reserve(padded));
    std::memset(out, 0, padded);
    out->bytes = static_cast<uint32_t>(bytes);
    // SELECT が返す id。上流の候補の id を使う（無ければ並びの番号）。
    out->id = candidate.has_id() ? static_cast<uint32_t>(candidate.id())
                                 : static_cast<uint32_t>(count);
    out->about_bytes = static_cast<uint32_t>(about.size());
    std::memcpy(out + 1, name.data(), name.size());
    std::memcpy(reinterpret_cast<uint8_t*>(out + 1) + name.size(), about.data(), about.size());
    ++count;
  }
  head()->candidates = count;
  if (count == 0) {
    head()->flags &= ~N_TEXTINPUT_CANDIDATES;
  }
}

void StateWriter::SetCommit(nbase::string_view text) {
  if (text.empty()) return;
  const nbase::string_view clipped = ClipUtf8(text, N_TEXTINPUT_COMMIT_MAX);
  if (!Room(clipped.size())) return;
  std::memcpy(Reserve(clipped.size()), clipped.data(), clipped.size());
  head()->commit_bytes = static_cast<uint32_t>(clipped.size());
  head()->flags |= N_TEXTINPUT_COMMIT;
}

// ---------------------------------------------------------------------------
// 鍵：struct n_textinput_key → commands::KeyEvent
// ---------------------------------------------------------------------------
//
// Nocturne の鍵は usage と layout と mods だけを持つ（common/textinput_abi.h の
// struct n_textinput_key）。**文字は載らない**：字を決めるのは libc の
// n_key_translate（user/runtime/src/native/keymap.c）である。エンジンは配列を持たず、
// ここで libc に字を作らせる（配列の持ち主を二つにしない）。
//
// 上流の KeyEvent は key_code（Unicode のスカラー値）か special_key（名前のキー）で
// 決まる。だから：
//   - 字ができた（N_KEY_IS_TEXT）→ key_code
//   - 名前のキー（NKEY_*）→ special_key
// 修飾は NMOD_* → ModifierKey の組。

// 修飾：NMOD_* → 上流の ModifierKey の組。上流は「汎用の CTRL」と左右の両方を受け、
// 判断では汎用を使う（commands.proto の ModifierKey の注記）。Nocturne の事象は左右を
// 区別しない（NMOD_SHIFT など）ので、汎用だけを立てる。
uint32_t ModifierOf(uint32_t mods) {
  uint32_t out = 0;
  if (mods & NMOD_CTRL) out |= commands::KeyEvent::CTRL;
  if (mods & NMOD_ALT) out |= commands::KeyEvent::ALT;
  if (mods & NMOD_SHIFT) out |= commands::KeyEvent::SHIFT;
  if (mods & NMOD_CAPS) out |= commands::KeyEvent::CAPS;
  return out;
}

// 名前のキー（NKEY_*）→ 上流の KeyEvent::SpecialKey。上流に当たりの無い物は
// NO_SPECIALKEY（核は何もしない鍵として扱う）。
commands::KeyEvent::SpecialKey SpecialKeyOf(uint32_t key) {
  switch (key) {
    case NKEY_ESC: return commands::KeyEvent::ESCAPE;
    case NKEY_BACKSPACE: return commands::KeyEvent::BACKSPACE;
    case NKEY_TAB: return commands::KeyEvent::TAB;
    case NKEY_ENTER: return commands::KeyEvent::ENTER;
    case NKEY_UP: return commands::KeyEvent::UP;
    case NKEY_DOWN: return commands::KeyEvent::DOWN;
    case NKEY_LEFT: return commands::KeyEvent::LEFT;
    case NKEY_RIGHT: return commands::KeyEvent::RIGHT;
    case NKEY_HOME: return commands::KeyEvent::HOME;
    case NKEY_END: return commands::KeyEvent::END;
    case NKEY_PGUP: return commands::KeyEvent::PAGE_UP;
    case NKEY_PGDN: return commands::KeyEvent::PAGE_DOWN;
    case NKEY_INSERT: return commands::KeyEvent::INSERT;
    case NKEY_DELETE: return commands::KeyEvent::DEL;
    case NKEY_F1: return commands::KeyEvent::F1;
    case NKEY_F2: return commands::KeyEvent::F2;
    case NKEY_F3: return commands::KeyEvent::F3;
    case NKEY_F4: return commands::KeyEvent::F4;
    case NKEY_F5: return commands::KeyEvent::F5;
    case NKEY_F6: return commands::KeyEvent::F6;
    case NKEY_F7: return commands::KeyEvent::F7;
    case NKEY_F8: return commands::KeyEvent::F8;
    case NKEY_F9: return commands::KeyEvent::F9;
    case NKEY_F10: return commands::KeyEvent::F10;
    case NKEY_F11: return commands::KeyEvent::F11;
    case NKEY_F12: return commands::KeyEvent::F12;
    case NKEY_F13: return commands::KeyEvent::F13;
    case NKEY_F14: return commands::KeyEvent::F14;
    case NKEY_F15: return commands::KeyEvent::F15;
    case NKEY_F16: return commands::KeyEvent::F16;
    case NKEY_F17: return commands::KeyEvent::F17;
    case NKEY_F18: return commands::KeyEvent::F18;
    case NKEY_F19: return commands::KeyEvent::F19;
    case NKEY_F20: return commands::KeyEvent::F20;
    case NKEY_F21: return commands::KeyEvent::F21;
    case NKEY_F22: return commands::KeyEvent::F22;
    case NKEY_F23: return commands::KeyEvent::F23;
    case NKEY_F24: return commands::KeyEvent::F24;
    // 日本語の配列の鍵（common/input_abi.h の NKEY_*）。
    case NKEY_HENKAN: return commands::KeyEvent::HENKAN;
    case NKEY_MUHENKAN: return commands::KeyEvent::MUHENKAN;
    case NKEY_HANKAKU_ZENKAKU: return commands::KeyEvent::HANKAKU;
    case NKEY_KANA: return commands::KeyEvent::KANA;
    case NKEY_LANG1: return commands::KeyEvent::EISU;
    case NKEY_LANG2: return commands::KeyEvent::KANJI;
    case NKEY_CAPS: return commands::KeyEvent::CAPS_LOCK;
    default: return commands::KeyEvent::NO_SPECIALKEY;
  }
}

// 一つの struct n_textinput_key を commands::KeyEvent にする。戻りは「核へ渡すか」。
//
// 押していない鍵（pressed 0）は渡さない：上流の核は押下を扱い、修飾はカーネルが
// 押されている間だけ事象に載せるので、離しは要らない。
//
// 字は libc の n_key_translate に作らせる（エンジンは配列を持たない）。
bool KeyEventFromNocturne(const n_textinput_key& key, commands::KeyEvent* event) {
  if (!key.pressed) return false;
  if (const uint32_t mods = ModifierOf(key.mods); mods) {
    event->set_modifiers(mods);
  }
  // 字を作る。n_key_translate は usage と mods と layout から e->key を決め、
  // e->mods にプログラムが読む修飾だけを残す。
  struct gui_event translated;
  std::memset(&translated, 0, sizeof translated);
  translated.usage = key.usage;
  translated.layout = key.layout;
  translated.mods = key.mods;
  n_key_translate(&translated);

  if (N_KEY_IS_TEXT(translated.key)) {
    // 字ができた。上流には key_code（Unicode のスカラー値）として渡す。
    event->set_key_code(translated.key);
    return true;
  }
  if (translated.key == NKEY_UNKNOWN) {
    // 字も名前も無い鍵。核へ渡さない（アプリが配列の字をそのまま使う）。
    return false;
  }
  event->set_special_key(SpecialKeyOf(translated.key));
  return true;
}

// ---------------------------------------------------------------------------
// 核
// ---------------------------------------------------------------------------

// このプログラムのデータセットの道。C:\Programs\Mozc\mozc.data（.NOS と同じフォルダー）。
std::string DataSetPath() {
  return nbase::str_cat(SystemUtil::GetServerDirectory(), "\\mozc.data");
}

// エンジンを作る。データが無ければ失敗する。
nbase::status_or<std::unique_ptr<EngineInterface>> CreateEngine() {
  nbase::status_or<std::unique_ptr<const DataManager>> data_manager =
      DataManager::CreateFromFile(DataSetPath(), DataManager::GetDataSetMagicNumber("oss"));
  if (!data_manager.ok()) {
    return std::move(data_manager).status();
  }
  nbase::status_or<std::unique_ptr<Engine>> engine = Engine::CreateEngine(*std::move(data_manager));
  if (!engine.ok()) {
    return std::move(engine).status();
  }
  return std::unique_ptr<EngineInterface>(*std::move(engine));
}

// 一つの channel の端を回す。要求を受けて答えを返す。
//
// 上流の MozcServer::Process と同じ順：Input を組み、SessionHandler へ渡し、
// Output を状態の記録にする。上流と違うのは、Input/Output をバイト列にせず、
// この関数の中でだけ使うこと（ABI に proto を出さない）。
class Engine {
 public:
  Engine() = default;
  ~Engine() = default;
  Engine(const Engine&) = delete;
  Engine& operator=(const Engine&) = delete;

  // 核を作る。失敗した理由を status で返す。
  nbase::status Init();

  // 一つの要求を扱い、答え（reply とその後ろの状態）を書く。
  // 戻りは書いたバイト数（0 は答えを書かない）。
  size_t Eval(const n_textinput_engine_request& request, bool reply_too_large,
              nbase::span<uint8_t> answer);

 private:
  std::unique_ptr<SessionHandler> handler_;
  // 欄（ABI の session 番号）→ 上流の SessionHandler の session 番号。OPEN が作り、CLOSE が消す。
  std::map<uint64_t, SessionID> sessions_;
  // 欄ごとの caret の前後の文（SURROUND が置き、次の鍵に載せる）。
  struct Surround {
    std::string before, after;
  };
  std::map<uint64_t, Surround> surrounds_;
  // エンジンを作った時のデータの版（答えに載せないが、失敗の文に使う）。
  std::string data_version_;
};

nbase::status Engine::Init() {
  nbase::status_or<std::unique_ptr<EngineInterface>> engine = CreateEngine();
  if (!engine.ok()) {
    return std::move(engine).status();
  }
  data_version_ = std::string((*engine)->GetDataVersion());
  handler_ = std::make_unique<SessionHandler>(*std::move(engine));
  if (!handler_->IsAvailable()) {
    return nbase::failed_precondition_error("SessionHandler is not available");
  }
  return nbase::ok_status();
}

size_t Engine::Eval(const n_textinput_engine_request& request, bool reply_too_large,
                    nbase::span<uint8_t> answer) {
  // 答えの頭は N_ERR_* を返すためにも使う。
  n_textinput_engine_reply* reply = reinterpret_cast<n_textinput_engine_reply*>(answer.data());
  std::memset(reply, 0, sizeof *reply);
  reply->serial = request.serial;
  if (reply_too_large) {
    reply->result = -N_ERR_TOO_LARGE;
    return sizeof *reply;
  }

  // 答える状態の記録を書く。output（核が作った物）から、ABI の記録にする。
  auto answer_with = [&](const commands::Output& output, bool consumed, bool cancelled) -> size_t {
    size_t used = sizeof *reply;
    StateWriter writer(answer.subspan(used));
    writer.SetPreedit(output);
    if (output.has_candidate_window()) {
      writer.SetCandidates(output.candidate_window());
    }
    if (output.has_result() && output.result().type() == commands::Result::STRING) {
      writer.SetCommit(output.result().value());
    }
    if (consumed) {
      writer.head()->flags |= N_TEXTINPUT_CONSUMED;
    }
    if (cancelled) {
      writer.head()->flags |= N_TEXTINPUT_CANCEL;
    }
    const uint32_t record = writer.Finish();
    reply->length = record;
    return used + record;
  };
  auto answer_empty = [&]() -> size_t {
    StateWriter writer(answer.subspan(sizeof *reply));
    reply->length = writer.Finish();
    return sizeof *reply + reply->length;
  };

  // 欄（ABI の session）→ 上流の SessionHandler の session 番号。OPEN が作り、CLOSE が消す。
  const uint64_t field = request.session;
  auto found = sessions_.find(field);

  // caret の前後の文は、上流では commands::Context として **SEND_KEY に載る**
  // （session.cc:635 が input().context() を client_context に写す。SEND_COMMAND では写さない）。
  // だから SURROUND は覚えておき、次の鍵に載せる。
  auto context_of = [&](commands::Input* input) {
    const auto it = surrounds_.find(field);
    if (it == surrounds_.end()) return;
    commands::Context* context = input->mutable_context();
    context->set_preceding_text(it->second.before);
    context->set_following_text(it->second.after);
    context->set_revision(static_cast<int32_t>(field));
  };

  if (request.op == N_TEXTINPUT_ENGINE_OPEN) {
    // 欄の session を始める。上流の CREATE_SESSION。既にあれば作り直さない。
    if (found != sessions_.end()) {
      return answer_empty();
    }
    commands::Command command;
    command.Clear();
    command.mutable_input()->set_type(commands::Input::CREATE_SESSION);
    // 欄の番号を context の revision に置く（欄ごとに変換の履歴を分ける）。
    command.mutable_input()->mutable_context()->set_revision(static_cast<int32_t>(field));
    if (!handler_->EvalCommand(&command)) {
      reply->result = -N_ERR_PROTOCOL;
      return sizeof *reply;
    }
    sessions_.emplace(field, command.output().id());
    return answer_with(command.output(), false, false);
  }

  if (request.op == N_TEXTINPUT_ENGINE_CLOSE) {
    if (found != sessions_.end()) {
      commands::Command command;
      command.Clear();
      command.mutable_input()->set_type(commands::Input::DELETE_SESSION);
      command.mutable_input()->set_id(found->second);
      handler_->EvalCommand(&command);
      sessions_.erase(found);
    }
    surrounds_.erase(field);
    return answer_empty();
  }

  if (request.op == N_TEXTINPUT_ENGINE_CARET) {
    // caret の矩形。上流の核は窓の位置を知らない（候補の窓をどこに出すかは上流の UI が決める）。
    // Nocturne ではサービスが描く（common/textinput_abi.h）ので、エンジンは何もしない。
    return answer_empty();
  }

  if (request.op == N_TEXTINPUT_ENGINE_SURROUND) {
    // caret の前後の文。上流の核はこれを commands::Context の preceding_text・following_text
    // として受け、文脈の推定（雨か飴か、など）に使う。要求の後ろは
    // struct n_textinput_surround と、その後に前後の文（UTF-8）。
    const uint8_t* body = reinterpret_cast<const uint8_t*>(&request) + sizeof request;
    if (request.length < sizeof(n_textinput_surround)) {
      reply->result = -N_ERR_INVALID;
      return sizeof *reply;
    }
    n_textinput_surround surround;
    std::memcpy(&surround, body, sizeof surround);
    const size_t text_bytes = request.length - sizeof surround;
    const size_t before = std::min<size_t>(surround.before_bytes, text_bytes);
    const size_t after = std::min<size_t>(surround.after_bytes, text_bytes - before);
    const char* text = reinterpret_cast<const char*>(body + sizeof surround);
    if (found == sessions_.end()) {
      return answer_empty();
    }
    surrounds_[field] = Surround{std::string(text, before), std::string(text + before, after)};
    // 状態は変わらない。今の組成をそのまま返す。
    return answer_empty();
  }

  if (found == sessions_.end()) {
    // CLOSE の後に来た要求。失敗ではなく「何もしない」として返す（アプリを止めない）。
    reply->result = -N_ERR_NOT_FOUND;
    return sizeof *reply;
  }
  const SessionID id = found->second;

  if (request.op == N_TEXTINPUT_ENGINE_KEY) {
    // 鍵の並びは要求の後ろ。N_TEXTINPUT_KEYS_MAX まで。
    const size_t count = request.count <= N_TEXTINPUT_KEYS_MAX ? request.count : N_TEXTINPUT_KEYS_MAX;
    if (request.length < count * sizeof(n_textinput_key)) {
      reply->result = -N_ERR_INVALID;
      return sizeof *reply;
    }
    const n_textinput_key* keys = reinterpret_cast<const n_textinput_key*>(
        reinterpret_cast<const uint8_t*>(&request) + sizeof request);
    bool consumed = false;
    commands::Command last;
    last.Clear();
    for (size_t i = 0; i < count; ++i) {
      commands::Command command;
      command.Clear();
      command.mutable_input()->set_type(commands::Input::SEND_KEY);
      command.mutable_input()->set_id(id);
      context_of(command.mutable_input());
      if (!command.mutable_input()->has_context()) {
        command.mutable_input()->mutable_context()->set_revision(static_cast<int32_t>(field));
      }
      commands::KeyEvent* event = command.mutable_input()->mutable_key();
      if (!KeyEventFromNocturne(keys[i], event)) {
        continue;
      }
      if (!handler_->EvalCommand(&command)) {
        reply->result = -N_ERR_PROTOCOL;
        return sizeof *reply;
      }
      // 状態は最後の鍵の答え。食べたかは、食べた鍵が一つでもあれば立てる。
      last.Swap(&command);
      if (last.has_output() && last.output().has_consumed() && last.output().consumed()) {
        consumed = true;
      }
    }
    if (!last.has_output()) {
      return answer_empty();
    }
    return answer_with(last.output(), consumed, false);
  }

  commands::Command command;
  command.Clear();
  bool cancelled = false;
  switch (request.op) {
    case N_TEXTINPUT_ENGINE_SELECT: {
      // 候補の id（argument）を選ぶ。上流の SELECT_CANDIDATE。
      command.mutable_input()->set_type(commands::Input::SEND_COMMAND);
      command.mutable_input()->set_id(id);
      command.mutable_input()->mutable_context()->set_revision(static_cast<int32_t>(field));
      commands::SessionCommand* selected = command.mutable_input()->mutable_command();
      selected->set_type(commands::SessionCommand::SELECT_CANDIDATE);
      selected->set_id(static_cast<int32_t>(request.argument));
      break;
    }
    case N_TEXTINPUT_ENGINE_CANCEL: {
      // 組成を捨てる。上流の REVERT。
      command.mutable_input()->set_type(commands::Input::SEND_COMMAND);
      command.mutable_input()->set_id(id);
      command.mutable_input()->mutable_context()->set_revision(static_cast<int32_t>(field));
      command.mutable_input()->mutable_command()->set_type(commands::SessionCommand::REVERT);
      cancelled = true;
      break;
    }
    case N_TEXTINPUT_ENGINE_FOCUS: {
      // 焦点を失ったら組成を捨てる（common/textinput_abi.h の FOCUS）。
      command.mutable_input()->set_type(commands::Input::SEND_COMMAND);
      command.mutable_input()->set_id(id);
      command.mutable_input()->mutable_context()->set_revision(static_cast<int32_t>(field));
      if (request.flags) {
        command.mutable_input()->mutable_command()->set_type(commands::SessionCommand::NONE);
      } else {
        command.mutable_input()->mutable_command()->set_type(commands::SessionCommand::REVERT);
        cancelled = true;
      }
      break;
    }
    default:
      reply->result = -N_ERR_INVALID;
      return sizeof *reply;
  }

  if (!handler_->EvalCommand(&command)) {
    reply->result = -N_ERR_PROTOCOL;
    return sizeof *reply;
  }
  const bool consumed = command.has_output() && command.output().has_consumed() &&
                        command.output().consumed();
  return answer_with(command.output(), consumed, cancelled);
}

// ---------------------------------------------------------------------------
// channel の loop
// ---------------------------------------------------------------------------

// 一通の要求の、頭の後ろの最大のバイト数。種類ごとに違う：
//   KEY      struct n_textinput_key が N_TEXTINPUT_KEYS_MAX 個
//   SURROUND struct n_textinput_surround と、前後の文が N_TEXTINPUT_SURROUND_MAX
// 一番大きい物に合わせる（前は KEY だけで、SURROUND の文が切れていた）。
constexpr size_t kRequestBodyMax =
    N_TEXTINPUT_KEYS_MAX * sizeof(n_textinput_key) > sizeof(n_textinput_surround) + N_TEXTINPUT_SURROUND_MAX
        ? N_TEXTINPUT_KEYS_MAX * sizeof(n_textinput_key)
        : sizeof(n_textinput_surround) + N_TEXTINPUT_SURROUND_MAX;

// エンジンの要求の後ろの記録を読む。返りは要求の型ごとの中身の先。
bool ReadRequest(const uint8_t* message, size_t bytes, n_textinput_engine_request* request,
                 size_t* body_bytes) {
  if (bytes < sizeof *request) return false;
  std::memcpy(request, message, sizeof *request);
  *body_bytes = bytes - sizeof *request;
  if (request->length > *body_bytes) {
    // length は要求の後ろのバイト数。宣言より短い要求は壊れている。
    return false;
  }
  return true;
}

// channel を回す。サービスが channel を閉じたら終わる。
nbase::status Run(n_handle channel) {
  std::unique_ptr<uint8_t[]> message(new (std::nothrow) uint8_t[sizeof(n_textinput_engine_request) +
                                                               kRequestBodyMax]);
  std::unique_ptr<uint8_t[]> answer(new (std::nothrow) uint8_t[sizeof(n_textinput_engine_reply) +
                                                              kStateMax]);
  if (!message || !answer) {
    return nbase::resource_exhausted_error("Cannot allocate the engine's buffers");
  }
  Engine engine;
  if (nbase::status s = engine.Init(); !s.ok()) {
    LOG(ERROR) << "Cannot start the engine: " << s;
    return s;
  }
  for (;;) {
    const n_result received = n_channel_receive(
        channel, message.get(), sizeof(n_textinput_engine_request) + kRequestBodyMax, N_CHANNEL_WAIT, nullptr);
    if (received < 0) {
      // サービスが去った（N_ERR_CLOSED）か、止められた。終わる。
      if (received == -N_ERR_CLOSED) return nbase::ok_status();
      LOG(WARNING) << "n_channel_receive: " << n_result_text(received);
      return nbase::unavailable_error("channel receive failed");
    }
    n_textinput_engine_request request;
    size_t body = 0;
    if (!ReadRequest(message.get(), static_cast<size_t>(received), &request, &body)) {
      LOG(WARNING) << "Broken engine request (" << received << " bytes)";
      continue;
    }
    const size_t wrote = engine.Eval(request, false, nbase::span<uint8_t>(answer.get(),
                                                                         sizeof(n_textinput_engine_reply) +
                                                                             kStateMax));
    if (wrote == 0) continue;
    const n_result sent = n_channel_send(channel, answer.get(), wrote, -1);
    if (sent < 0) {
      LOG(WARNING) << "n_channel_send: " << n_result_text(sent);
      return nbase::unavailable_error("channel send failed");
    }
  }
}

}  // namespace
}  // namespace mozc

// プログラムの入口。サービス textinput が handle 0 に channel の端を渡して起こす
// （common/textinput_abi.h の「サービスからエンジンへの要求」）。
int main(int argc, char** argv) {
  // handle 0 は起動の handles の 0 番目（services_abi.h と textinput_abi.h の約束）。
  const n_handle channel = 0;
  if (n_handle_kind(channel) != N_KIND_CHANNEL) {
    std::fprintf(stderr, "Mozc: handle 0 is not a channel\n");
    return 1;
  }
  const nbase::status s = mozc::Run(channel);
  if (!s.ok()) {
    std::fprintf(stderr, "Mozc: %s\n", std::string(s.ToString()).c_str());
    return 1;
  }
  return 0;
}
