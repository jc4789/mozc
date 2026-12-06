// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// 文書の層（base/file_platform.h）の Nocturne 64 bit ネイティブ ABI 実装。
// 起動のフレーム（n_process_startup()->program）を根として、型付きノードとファイル
// （<nocturne/core/store.h>・<nocturne/core/queue.h>）をケイパビリティ付きハンドルで操作する。
// 失敗は負の結果コード（N_ERR_*）で返り、nbase::status に変換する。

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <nocturne/core.h>

#include "base/file_platform.h"

namespace mozc::file {
namespace {

constexpr uint64_t kStoreReadAccess = N_STORE_ACCESS_READ | N_ACCESS_COMMON;
constexpr uint64_t kStoreEditAccess = N_STORE_ACCESS_READ | N_STORE_ACCESS_WRITE | N_ACCESS_COMMON;

inline uint64_t Align8(uint64_t n) { return (n + 7ull) & ~7ull; }

inline n_text TextOf(nbase::string_view s) {
  return n_text{reinterpret_cast<const uint8_t*>(s.data()), static_cast<uint64_t>(s.size())};
}

inline n_text TextOfCStr(const char* s) {
  return n_text{reinterpret_cast<const uint8_t*>(s), static_cast<uint64_t>(std::strlen(s))};
}

std::string ResultText(n_result r) {
  uint8_t text[160];
  const n_result n = n_result_text(r, text, sizeof text);
  if (n <= 0) return nbase::str_cat("err(", r, ")");
  const size_t len = std::min<size_t>(sizeof text, static_cast<size_t>(n));
  return std::string(reinterpret_cast<const char*>(text), len);
}

nbase::status StatusOf(n_result r, nbase::string_view what) {
  if (r >= 0) return nbase::ok_status();
  std::string message = nbase::str_cat(what, ": ", ResultText(r));
  switch (-r) {
    case N_ERR_NOT_FOUND:
      return nbase::not_found_error(message);
    case N_ERR_EXISTS:
      return nbase::already_exists_error(message);
    case N_ERR_DENIED:
      return nbase::permission_denied_error(message);
    case N_ERR_NO_MEMORY:
    case N_ERR_NO_SPACE:
    case N_ERR_TOO_LARGE:
      return nbase::resource_exhausted_error(message);
    case N_ERR_INVALID:
    case N_ERR_NO_HANDLE:
    case N_ERR_BAD_ADDRESS:
      return nbase::invalid_argument_error(message);
    case N_ERR_WRONG_TYPE:
    case N_ERR_NOT_EMPTY:
    case N_ERR_STOPPED:
      return nbase::failed_precondition_error(message);
    case N_ERR_BUSY:
    case N_ERR_NOT_READY:
    case N_ERR_CLOSED:
    case N_ERR_SUSPENDED:
      return nbase::unavailable_error(message);
    case N_ERR_TIMEOUT:
      return nbase::deadline_exceeded_error(message);
    case N_ERR_CANCELLED:
      return nbase::cancelled_error(message);
    case N_ERR_UNSUPPORTED:
      return nbase::unimplemented_error(message);
    case N_ERR_IO:
    case N_ERR_CORRUPT:
      return nbase::data_loss_error(message);
    default:
      return nbase::internal_error(message);
  }
}

n_result IoCall(n_handle h, uint64_t op, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3,
                uint64_t* info = nullptr) {
  n_io_sqe sqe{};
  sqe.op = op;
  sqe.handle = h;
  sqe.args[0] = a0;
  sqe.args[1] = a1;
  sqe.args[2] = a2;
  sqe.args[3] = a3;
  return n_io_call(&sqe, info);
}

n_result QueryFrame(n_handle h, n_text name, n_schema schema, uint64_t min_payload, n_frame** out) {
  uint64_t cap = sizeof(n_frame) + min_payload + 256;
  for (;;) {
    void* mem = nullptr;
    n_result r = n_alloc(cap, 0, &mem);
    if (r < 0) return r;
    auto* frame = static_cast<n_frame*>(mem);
    r = n_handle_query(h, name, frame, cap);
    if (r >= 0 && static_cast<uint64_t>(r) > cap) {
      n_free(frame);
      cap = static_cast<uint64_t>(r);
      continue;
    }
    if (r < 0 || !n_frame_fits(frame, cap) || !n_frame_is(frame, schema) || frame->payload_bytes < min_payload) {
      n_free(frame);
      return r < 0 ? r : -N_ERR_CORRUPT;
    }
    *out = frame;
    return 0;
  }
}

bool QueryPathOf(n_handle h, std::string* out) {
  if (!h) return false;
  n_frame* frame = nullptr;
  if (QueryFrame(h, N_TEXT(N_STORE_QUERY_PATH), N_STORE_PATH_SCHEMA, sizeof(n_store_path), &frame) < 0) {
    return false;
  }
  const auto* ans = static_cast<const n_store_path*>(n_frame_payload(frame));
  bool ok = false;
  if (n_frame_slice_fits(frame, ans->path, 1)) {
    const n_text p = n_frame_text(frame, ans->path);
    if (p.utf8_ptr != nullptr && p.byte_len > 0) {
      out->assign(reinterpret_cast<const char*>(p.utf8_ptr), static_cast<size_t>(p.byte_len));
      ok = true;
    }
  }
  n_free(frame);
  return ok;
}

bool QueryInfoOf(n_handle h, n_store_info* info_out, std::string* type_out) {
  n_frame* frame = nullptr;
  if (QueryFrame(h, N_TEXT(N_STORE_QUERY_INFO), N_STORE_INFO_SCHEMA, sizeof(n_store_info), &frame) < 0) {
    return false;
  }
  const auto* info = static_cast<const n_store_info*>(n_frame_payload(frame));
  if (info_out != nullptr) *info_out = *info;
  if (type_out != nullptr) {
    if (n_frame_slice_fits(frame, info->type, 1)) {
      const n_text t = n_frame_text(frame, info->type);
      type_out->assign(reinterpret_cast<const char*>(t.utf8_ptr), static_cast<size_t>(t.byte_len));
    } else {
      type_out->clear();
    }
  }
  n_free(frame);
  return true;
}

inline char FoldAscii(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

bool SameAsciiFold(nbase::string_view a, nbase::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (FoldAscii(a[i]) != FoldAscii(b[i])) return false;
  }
  return true;
}

bool IsFullPath(nbase::string_view p) {
  if (p.size() < 3) return false;
  const char d = FoldAscii(p[0]);
  return d >= 'a' && d <= 'z' && p[1] == ':' && (p[2] == '\\' || p[2] == '/');
}

// 区切りを '\' に揃え、"." や冗長な区切りを取り除く。".." が根の外に出たら偽。
bool NormalizeRelative(nbase::string_view raw, std::string* out) {
  std::vector<nbase::string_view> parts;
  size_t at = 0;
  while (at < raw.size()) {
    while (at < raw.size() && (raw[at] == '\\' || raw[at] == '/')) ++at;
    if (at >= raw.size()) break;
    size_t end = at;
    while (end < raw.size() && raw[end] != '\\' && raw[end] != '/') ++end;
    const nbase::string_view part = raw.substr(at, end - at);
    if (part == ".") {
      // skip
    } else if (part == "..") {
      if (parts.empty()) return false;
      parts.pop_back();
    } else {
      parts.push_back(part);
    }
    at = end;
  }
  out->clear();
  for (size_t i = 0; i < parts.size(); ++i) {
    if (i > 0) out->push_back('\\');
    out->append(parts[i].data(), parts[i].size());
  }
  return true;
}

// base_path が full の接頭辞なら、残りの相対パスを *rest に書いて真を返す。
bool StripBasePrefix(nbase::string_view base_path, nbase::string_view full, nbase::string_view* rest) {
  if (base_path.empty()) return false;
  while (!base_path.empty() && (base_path.back() == '\\' || base_path.back() == '/')) {
    base_path.remove_suffix(1);
  }
  if (full.size() < base_path.size()) return false;
  if (!SameAsciiFold(full.substr(0, base_path.size()), base_path)) return false;
  if (full.size() == base_path.size()) {
    *rest = nbase::string_view();
    return true;
  }
  if (full[base_path.size()] != '\\' && full[base_path.size()] != '/') return false;
  *rest = full.substr(base_path.size() + 1);
  return true;
}

const std::string& ProgramRootPath() {
  static const std::string path = [] {
    const n_startup_frame* sf = n_process_startup();
    std::string p;
    if (sf != nullptr && sf->program != 0) QueryPathOf(sf->program, &p);
    return p;
  }();
  return path;
}

n_handle CommandCwdHandle(const n_startup_frame* sf) {
  if (sf == nullptr || sf->frame == nullptr || sf->handles == nullptr) return 0;
  const n_frame* f = sf->frame;
  if (!n_frame_fits(f, sf->frame_bytes) || !n_frame_is(f, N_COMMAND_START_SCHEMA) ||
      f->payload_bytes < sizeof(n_command_start)) {
    return 0;
  }
  const auto* s = static_cast<const n_command_start*>(n_frame_payload(f));
  if (s->cwd == 0 || s->cwd > sf->handle_count) return 0;
  return sf->handles[s->cwd - 1];
}

// パスを、プロセスが持つノードハンドル *base（借りた物で閉じない）と、そこからの相対パス *rel へ解く。
n_result ResolvePath(nbase::string_view raw, n_handle* base, std::string* rel) {
  const n_startup_frame* sf = n_process_startup();
  if (sf == nullptr || !sf->program) return -N_ERR_NO_HANDLE;

  if (!IsFullPath(raw)) {
    const n_handle cwd = CommandCwdHandle(sf);
    *base = cwd ? cwd : sf->program;
    if (!NormalizeRelative(raw, rel)) return -N_ERR_INVALID;
    return 0;
  }

  // 完全パスを正規化してから、sf->program → sf->system → sf->handles の最長一致を選ぶ。
  std::string normalized_tail;
  if (!NormalizeRelative(raw.substr(3), &normalized_tail)) return -N_ERR_INVALID;
  std::string full;
  full.reserve(3 + normalized_tail.size());
  full.push_back(raw[0]);
  full.push_back(':');
  full.push_back('\\');
  full.append(normalized_tail);

  n_handle best_handle = 0;
  size_t best_len = 0;
  nbase::string_view best_rest;

  auto consider = [&](n_handle h, nbase::string_view known_path) {
    if (!h || known_path.empty()) return;
    nbase::string_view r;
    if (StripBasePrefix(known_path, full, &r) && known_path.size() > best_len) {
      best_len = known_path.size();
      best_handle = h;
      best_rest = r;
    }
  };

  consider(sf->program, ProgramRootPath());
  if (sf->system != 0) {
    std::string sys_path;
    if (QueryPathOf(sf->system, &sys_path)) consider(sf->system, sys_path);
  }
  for (uint64_t i = 0; i < sf->handle_count; ++i) {
    if (!sf->handles || !sf->handles[i]) continue;
    std::string hp;
    if (QueryPathOf(sf->handles[i], &hp)) consider(sf->handles[i], hp);
  }
  if (!best_handle) return -N_ERR_NOT_FOUND;

  *base = best_handle;
  if (!NormalizeRelative(best_rest, rel)) return -N_ERR_INVALID;
  return 0;
}

n_result OpenRelative(n_handle base, nbase::string_view rel, uint64_t access, uint64_t open_flags,
                      const char* create_type, n_handle* out, bool* owned) {
  if (rel.empty()) {
    if (open_flags & N_STORE_OPEN_NEW) return -N_ERR_EXISTS;
    *out = base;
    *owned = false;
    return 0;
  }
  if (open_flags == 0) {
    const n_result r = n_handle_open(base, TextOf(rel), access, nullptr, out);
    if (r < 0) return r;
    *owned = true;
    return 0;
  }
  const uint64_t tlen = create_type ? static_cast<uint64_t>(std::strlen(create_type)) : 0;
  n_frame_build b{};
  auto* req = static_cast<n_store_open*>(n_frame_build_begin(&b, sizeof(n_store_open), Align8(tlen)));
  if (!req) return -N_ERR_NO_MEMORY;
  req->flags = open_flags;
  req->type = tlen ? n_frame_build_bytes(&b, create_type, tlen, tlen) : n_frame_slice{0, 0};
  req->lifetime = 0;
  req->id = 0;
  n_frame* params = nullptr;
  uint64_t pbytes = 0;
  n_result r = n_frame_build_end(&b, N_STORE_OPEN_SCHEMA, nullptr, 0, &params, &pbytes);
  if (r < 0) return r;
  n_frames frames{params, pbytes, nullptr, 0};
  r = n_handle_open(base, TextOf(rel), access, &frames, out);
  n_free(params);
  if (r < 0) return r;
  *owned = true;
  return 0;
}

n_result ResolveParent(nbase::string_view path, uint64_t parent_access, n_handle* parent, bool* owned,
                       std::string* leaf) {
  n_handle base = 0;
  std::string rel;
  n_result r = ResolvePath(path, &base, &rel);
  if (r < 0) return r;
  if (rel.empty()) return -N_ERR_INVALID;
  const size_t sep = rel.find_last_of('\\');
  if (sep == std::string::npos) {
    *parent = base;
    *owned = false;
    *leaf = std::move(rel);
    return 0;
  }
  const nbase::string_view dir = nbase::string_view(rel).substr(0, sep);
  const nbase::string_view name = nbase::string_view(rel).substr(sep + 1);
  if (name.empty()) return -N_ERR_INVALID;
  r = n_handle_open(base, TextOf(dir), parent_access, nullptr, parent);
  if (r < 0) return r;
  *owned = true;
  leaf->assign(name.data(), name.size());
  return 0;
}

n_result WriteAllAt(n_handle h, uint64_t offset, const void* buf, size_t n, size_t* written) {
  const auto* p = static_cast<const uint8_t*>(buf);
  size_t done = 0;
  while (done < n) {
    const n_result w = IoCall(h, N_STORE_WRITE, offset + done,
                              static_cast<uint64_t>(reinterpret_cast<uintptr_t>(p + done)),
                              static_cast<uint64_t>(n - done), 0);
    if (w < 0) {
      if (written) *written = done;
      return w;
    }
    if (w == 0) {
      if (written) *written = done;
      return -N_ERR_IO;
    }
    done += static_cast<size_t>(w);
  }
  if (written) *written = done;
  return 0;
}

}  // namespace

class DocumentHandle {
 public:
  n_handle handle = 0;
  bool commit_on_close = false;
};

Document::Document(Document&& other) noexcept : handle_(other.handle_) { other.handle_ = nullptr; }

Document& Document::operator=(Document&& other) noexcept {
  if (this != &other) {
    Close();
    handle_ = other.handle_;
    other.handle_ = nullptr;
  }
  return *this;
}

Document::~Document() { Close(); }

void Document::reset(DocumentHandle* handle) {
  Close();
  handle_ = handle;
}

nbase::status Document::ReadAt(uint64_t offset, void* buf, size_t n, size_t* read) const {
  if (handle_ == nullptr || !handle_->handle) return nbase::failed_precondition_error("document is not open");
  auto* p = static_cast<uint8_t*>(buf);
  size_t done = 0;
  while (done < n) {
    const n_result r = IoCall(handle_->handle, N_STORE_READ, offset + done,
                              static_cast<uint64_t>(reinterpret_cast<uintptr_t>(p + done)),
                              static_cast<uint64_t>(n - done), 0);
    if (r < 0) {
      *read = done;
      return StatusOf(r, "N_STORE_READ");
    }
    if (r == 0) break;
    done += static_cast<size_t>(r);
  }
  *read = done;
  return nbase::ok_status();
}

nbase::status Document::WriteAt(uint64_t offset, const void* buf, size_t n, size_t* written) {
  if (handle_ == nullptr || !handle_->handle) return nbase::failed_precondition_error("document is not open");
  const n_result r = WriteAllAt(handle_->handle, offset, buf, n, written);
  if (r < 0) return StatusOf(r, "N_STORE_WRITE");
  return nbase::ok_status();
}

nbase::status_or<uint64_t> Document::Size() const {
  if (handle_ == nullptr || !handle_->handle) return nbase::failed_precondition_error("document is not open");
  n_store_info info{};
  if (!QueryInfoOf(handle_->handle, &info, nullptr)) {
    return nbase::internal_error("N_STORE_QUERY_INFO failed");
  }
  return info.size;
}

nbase::status Document::SetSize(uint64_t size) {
  if (handle_ == nullptr || !handle_->handle) return nbase::failed_precondition_error("document is not open");
  return StatusOf(IoCall(handle_->handle, N_STORE_SET_SIZE, size, 0, 0, 0), "N_STORE_SET_SIZE");
}

void Document::Close() {
  if (handle_ == nullptr) return;
  if (handle_->handle != 0) {
    if (handle_->commit_on_close) {
      IoCall(handle_->handle, N_STORE_COMMIT, 0, 0, 0, 0);
    }
    n_handle_close(handle_->handle);
  }
  delete handle_;
  handle_ = nullptr;
}

nbase::status_or<Document> OpenDocument(nbase::string_view path, OpenMode mode) {
  n_handle base = 0;
  std::string rel;
  n_result r = ResolvePath(path, &base, &rel);
  if (r < 0) return StatusOf(r, nbase::str_cat("resolve: ", path));
  if (rel.empty()) return nbase::failed_precondition_error(nbase::str_cat("not a file: ", path));

  n_handle h = 0;
  bool owned = false;
  bool commit_on_close = false;
  switch (mode) {
    case OpenMode::kRead:
      r = OpenRelative(base, rel, kStoreReadAccess, 0, nullptr, &h, &owned);
      break;
    case OpenMode::kEdit:
      r = OpenRelative(base, rel, kStoreEditAccess, 0, nullptr, &h, &owned);
      break;
    case OpenMode::kCreate:
      r = OpenRelative(base, rel, kStoreEditAccess, N_STORE_OPEN_CREATE | N_STORE_OPEN_NEW, N_TYPE_FILE, &h, &owned);
      break;
    case OpenMode::kReplace: {
      n_handle target = 0;
      bool target_owned = false;
      r = OpenRelative(base, rel, kStoreEditAccess, N_STORE_OPEN_CREATE, N_TYPE_FILE, &target, &target_owned);
      if (r >= 0) {
        const n_result rw = n_handle_call(target, N_STORE_REWRITE, nullptr, 0);
        if (target_owned) n_handle_close(target);
        if (rw < 0) {
          r = rw;
        } else {
          h = static_cast<n_handle>(rw);
          owned = true;
          commit_on_close = true;
        }
      }
      break;
    }
  }
  if (r < 0) return StatusOf(r, nbase::str_cat("n_handle_open: ", path));

  if (mode == OpenMode::kRead || mode == OpenMode::kEdit) {
    std::string type;
    if (!QueryInfoOf(h, nullptr, &type) || type != N_TYPE_FILE) {
      if (owned) n_handle_close(h);
      return nbase::failed_precondition_error(nbase::str_cat("not a file: ", path));
    }
  }

  auto handle = std::make_unique<DocumentHandle>();
  handle->handle = h;
  handle->commit_on_close = commit_on_close;
  Document out;
  out.reset(handle.release());
  return out;
}

nbase::status_or<std::string> ReadWholeDocument(nbase::string_view path) {
  auto doc = OpenDocument(path, OpenMode::kRead);
  if (!doc.ok()) return std::move(doc).status();
  auto size = doc->Size();
  if (!size.ok()) return std::move(size).status();

  std::string data;
  if (*size > 0) {
    data.resize(static_cast<size_t>(*size));
    size_t got = 0;
    const nbase::status s = doc->ReadAt(0, data.data(), data.size(), &got);
    if (!s.ok()) return s;
    data.resize(got);
  }
  return data;
}

nbase::status WriteWholeDocument(nbase::string_view path, nbase::string_view data) {
  auto doc = OpenDocument(path, OpenMode::kReplace);
  if (!doc.ok()) return std::move(doc).status();
  size_t written = 0;
  const nbase::status s = doc->WriteAt(0, data.data(), data.size(), &written);
  if (!s.ok()) {
    // 失敗時はコミットせずハンドルを閉じて書き替えを破棄する。
    doc->raw()->commit_on_close = false;
    return s;
  }
  const n_result cm = IoCall(doc->raw()->handle, N_STORE_COMMIT, 0, 0, 0, 0);
  doc->raw()->commit_on_close = false;
  doc->Close();
  if (cm < 0) return StatusOf(cm, nbase::str_cat("N_STORE_COMMIT: ", path));
  return nbase::ok_status();
}

nbase::status AppendToDocument(nbase::string_view path, nbase::string_view data) {
  n_handle base = 0;
  std::string rel;
  n_result r = ResolvePath(path, &base, &rel);
  if (r < 0) return StatusOf(r, nbase::str_cat("resolve: ", path));
  if (rel.empty()) return nbase::failed_precondition_error(nbase::str_cat("not a file: ", path));

  n_handle h = 0;
  bool owned = false;
  r = OpenRelative(base, rel, N_STORE_ACCESS_WRITE | N_ACCESS_COMMON, N_STORE_OPEN_CREATE, N_TYPE_FILE, &h, &owned);
  if (r < 0) return StatusOf(r, nbase::str_cat("n_handle_open: ", path));

  if (!data.empty()) {
    r = IoCall(h, N_STORE_APPEND, static_cast<uint64_t>(reinterpret_cast<uintptr_t>(data.data())),
               static_cast<uint64_t>(data.size()), 0, 0);
  }
  if (owned) n_handle_close(h);
  return StatusOf(r, nbase::str_cat("N_STORE_APPEND: ", path));
}

nbase::status_or<EntryInfo> InfoOf(nbase::string_view path) {
  n_handle base = 0;
  std::string rel;
  n_result r = ResolvePath(path, &base, &rel);
  if (r == -N_ERR_NOT_FOUND) return EntryInfo{};
  if (r < 0) return StatusOf(r, nbase::str_cat("resolve: ", path));

  n_handle h = 0;
  bool owned = false;
  r = OpenRelative(base, rel, kStoreReadAccess, 0, nullptr, &h, &owned);
  if (r == -N_ERR_NOT_FOUND) return EntryInfo{};
  if (r < 0) return StatusOf(r, nbase::str_cat("n_handle_open: ", path));

  n_store_info st{};
  std::string type;
  const bool ok = QueryInfoOf(h, &st, &type);
  if (owned) n_handle_close(h);
  if (!ok) return nbase::internal_error(nbase::str_cat("N_STORE_QUERY_INFO: ", path));

  EntryInfo info;
  info.kind = (type == N_TYPE_FILE) ? EntryKind::kDocument : EntryKind::kFolder;
  info.size = st.size;
  info.modified_ns = st.modified;
  return info;
}

nbase::status_or<EntryKind> KindOf(nbase::string_view path) {
  auto info = InfoOf(path);
  if (!info.ok()) return std::move(info).status();
  return info->kind;
}

nbase::status RemoveEntry(nbase::string_view path) {
  n_handle parent = 0;
  bool owned = false;
  std::string leaf;
  n_result r = ResolveParent(path, kStoreEditAccess, &parent, &owned, &leaf);
  if (r < 0) return StatusOf(r, nbase::str_cat("resolve_parent: ", path));
  n_store_name args{TextOf(leaf)};
  r = n_handle_call(parent, N_STORE_REMOVE, &args, sizeof args);
  if (owned) n_handle_close(parent);
  return StatusOf(r, nbase::str_cat("N_STORE_REMOVE: ", path));
}

nbase::status MoveEntry(nbase::string_view from, nbase::string_view to) {
  n_handle from_parent = 0, to_parent = 0;
  bool from_owned = false, to_owned = false;
  std::string from_leaf, to_leaf;
  n_result r = ResolveParent(from, kStoreEditAccess, &from_parent, &from_owned, &from_leaf);
  if (r < 0) return StatusOf(r, nbase::str_cat("resolve_parent: ", from));
  r = ResolveParent(to, kStoreEditAccess, &to_parent, &to_owned, &to_leaf);
  if (r < 0) {
    if (from_owned) n_handle_close(from_parent);
    return StatusOf(r, nbase::str_cat("resolve_parent: ", to));
  }
  n_store_move args{TextOf(from_leaf), to_parent, TextOf(to_leaf)};
  r = n_handle_call(from_parent, N_STORE_MOVE, &args, sizeof args);
  if (to_owned) n_handle_close(to_parent);
  if (from_owned) n_handle_close(from_parent);
  return StatusOf(r, nbase::str_cat("N_STORE_MOVE: ", from, " -> ", to));
}

nbase::status ReplaceEntry(nbase::string_view from, nbase::string_view to) {
  n_handle from_parent = 0, to_parent = 0;
  bool from_owned = false, to_owned = false;
  std::string from_leaf, to_leaf;
  n_result r = ResolveParent(from, kStoreEditAccess, &from_parent, &from_owned, &from_leaf);
  if (r < 0) return StatusOf(r, nbase::str_cat("resolve_parent: ", from));
  r = ResolveParent(to, kStoreEditAccess, &to_parent, &to_owned, &to_leaf);
  if (r < 0) {
    if (from_owned) n_handle_close(from_parent);
    return StatusOf(r, nbase::str_cat("resolve_parent: ", to));
  }
  n_store_move args{TextOf(from_leaf), to_parent, TextOf(to_leaf)};
  r = n_handle_call(from_parent, N_STORE_REPLACE, &args, sizeof args);
  if (to_owned) n_handle_close(to_parent);
  if (from_owned) n_handle_close(from_parent);
  return StatusOf(r, nbase::str_cat("N_STORE_REPLACE: ", from, " -> ", to));
}

nbase::status CreateFolder(nbase::string_view path) {
  n_handle base = 0;
  std::string rel;
  n_result r = ResolvePath(path, &base, &rel);
  if (r < 0) return StatusOf(r, nbase::str_cat("resolve: ", path));
  if (rel.empty()) return nbase::ok_status();

  n_handle h = 0;
  bool owned = false;
  r = OpenRelative(base, rel, kStoreEditAccess, N_STORE_OPEN_CREATE, "node_general", &h, &owned);
  if (r >= 0) {
    if (owned) n_handle_close(h);
    return nbase::ok_status();
  }
  if (r == -N_ERR_EXISTS) return nbase::ok_status();
  return StatusOf(r, nbase::str_cat("create_folder: ", path));
}

nbase::status_or<std::vector<FolderEntry>> ListFolder(nbase::string_view path) {
  n_handle base = 0;
  std::string rel;
  n_result r = ResolvePath(path, &base, &rel);
  if (r < 0) return StatusOf(r, nbase::str_cat("resolve: ", path));

  n_handle node = 0;
  bool owned = false;
  r = OpenRelative(base, rel, kStoreReadAccess, 0, nullptr, &node, &owned);
  if (r < 0) return StatusOf(r, nbase::str_cat("n_handle_open: ", path));

  std::vector<FolderEntry> out;
  uint64_t cap = std::max<uint64_t>(n_memory_page_bytes(), 4096ull);
  std::vector<uint8_t> buf(static_cast<size_t>(cap));
  std::string after;

  for (;;) {
    uint64_t more = 0;
    const uint64_t after_ptr = after.empty() ? 0ull : static_cast<uint64_t>(reinterpret_cast<uintptr_t>(after.data()));
    r = IoCall(node, N_STORE_LIST, after_ptr, static_cast<uint64_t>(after.size()),
               static_cast<uint64_t>(reinterpret_cast<uintptr_t>(buf.data())),
               static_cast<uint64_t>(buf.size()), &more);
    if (r == -N_ERR_TOO_LARGE) {
      cap *= 2;
      buf.resize(static_cast<size_t>(cap));
      continue;
    }
    if (r < 0) {
      if (owned) n_handle_close(node);
      return StatusOf(r, nbase::str_cat("N_STORE_LIST: ", path));
    }
    if (r == 0) break;

    const auto* frame = reinterpret_cast<const n_frame*>(buf.data());
    const auto* children = n_frame_fits(frame, static_cast<uint64_t>(buf.size()))
                               ? static_cast<const n_store_child*>(
                                     n_frame_array(frame, n_frame_slice{sizeof(n_frame), static_cast<uint64_t>(r)},
                                                   sizeof(n_store_child)))
                               : nullptr;
    if (children == nullptr) {
      if (owned) n_handle_close(node);
      return nbase::data_loss_error(nbase::str_cat("N_STORE_LIST corrupt: ", path));
    }
    const uint64_t count = static_cast<uint64_t>(r);
    for (uint64_t i = 0; i < count; ++i) {
      if (!n_frame_slice_fits(frame, children[i].name, 1) || !n_frame_slice_fits(frame, children[i].type, 1)) {
        if (owned) n_handle_close(node);
        return nbase::data_loss_error(nbase::str_cat("N_STORE_LIST slice corrupt: ", path));
      }
      const n_text name = n_frame_text(frame, children[i].name);
      const n_text type = n_frame_text(frame, children[i].type);
      FolderEntry e;
      e.name.assign(reinterpret_cast<const char*>(name.utf8_ptr), static_cast<size_t>(name.byte_len));
      const nbase::string_view type_sv(reinterpret_cast<const char*>(type.utf8_ptr), static_cast<size_t>(type.byte_len));
      e.kind = (type_sv == N_TYPE_FILE) ? EntryKind::kDocument : EntryKind::kFolder;
      if (e.kind == EntryKind::kDocument) e.size = children[i].size;
      after = e.name;
      out.push_back(std::move(e));
    }
    if (!more) break;
  }

  if (owned) n_handle_close(node);
  return out;
}

nbase::status RemoveFolderRecursively(nbase::string_view path) {
  // N_STORE_REMOVE は子がノードなら下の全部も消す。無ければ成功扱い。
  const nbase::status s = RemoveEntry(path);
  if (s.code() == nbase::status_code::k_not_found) return nbase::ok_status();
  return s;
}

std::string TempFolder() {
  static const std::string folder = [] {
    const n_startup_frame* sf = n_process_startup();
    if (sf == nullptr || !sf->program) return std::string();
    // プログラムノードの下に node_temp ノード "tmp" を作る（プロセス終了・再起動で自動解放）。
    n_handle tmp_h = 0;
    bool owned = false;
    const n_result r = OpenRelative(sf->program, "tmp", kStoreEditAccess, N_STORE_OPEN_CREATE, "node_temp", &tmp_h, &owned);
    if (r >= 0 && owned) n_handle_close(tmp_h);
    const std::string& root = ProgramRootPath();
    return root.empty() ? std::string("tmp") : nbase::str_cat(root, "\\tmp");
  }();
  return folder;
}

}  // namespace mozc::file
