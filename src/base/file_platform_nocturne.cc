// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// 文書の層（base/file_platform.h）の Nocturne の実装。中核の契約（<nocturne/core.h>）の document と path の関数だけを使う。
// 失敗は負の結果コード（N_ERR_*）で返り、nbase の status に変える。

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

std::string ResultText(n_result r) {
  char text[160];
  const n_result n = n_result_text(r, text, sizeof text);
  return std::string(text, n < 0 ? 0 : std::min(sizeof text, static_cast<size_t>(n)));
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
    case N_ERR_READ_ONLY:
      return nbase::permission_denied_error(message);
    case N_ERR_NO_MEMORY:
    case N_ERR_NO_SPACE:
    case N_ERR_TOO_LARGE:
      return nbase::resource_exhausted_error(message);
    case N_ERR_INVALID:
    case N_ERR_NAME_TOO_LONG:
      return nbase::invalid_argument_error(message);
    case N_ERR_WRONG_KIND:
    case N_ERR_NOT_FOLDER:
    case N_ERR_IS_FOLDER:
    case N_ERR_NOT_EMPTY:
      return nbase::failed_precondition_error(message);
    case N_ERR_BUSY:
    case N_ERR_NOT_READY:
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

enum n_document_access AccessOf(OpenMode mode) {
  switch (mode) {
    case OpenMode::kRead:
      return N_DOCUMENT_ACCESS_READ;
    case OpenMode::kEdit:
      return N_DOCUMENT_ACCESS_EDIT;
    case OpenMode::kCreate:
      return N_DOCUMENT_ACCESS_CREATE;
    case OpenMode::kReplace:
      return N_DOCUMENT_ACCESS_REPLACE;
  }
  return N_DOCUMENT_ACCESS_READ;
}

EntryKind KindOfEntry(const n_entry& entry) {
  return entry.kind == N_KIND_FOLDER ? EntryKind::kFolder : EntryKind::kDocument;
}

std::string NameOf(const n_entry& entry) {
  const void* end = std::memchr(entry.name, 0, sizeof entry.name);
  return std::string(entry.name, end ? static_cast<const char*>(end) - entry.name : sizeof entry.name);
}

}  // namespace

class DocumentHandle {
 public:
  n_document document{-1};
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
  if (handle_ == nullptr) return nbase::failed_precondition_error("document is not open");
  const n_result r = n_document_read_at(handle_->document, offset, static_cast<uint8_t*>(buf), n);
  if (r < 0) return StatusOf(r, "n_document_read_at");
  *read = static_cast<size_t>(r);
  return nbase::ok_status();
}

nbase::status Document::WriteAt(uint64_t offset, const void* buf, size_t n, size_t* written) {
  if (handle_ == nullptr) return nbase::failed_precondition_error("document is not open");
  const n_result r = n_document_write_at(handle_->document, offset, static_cast<const uint8_t*>(buf), n);
  if (r < 0) return StatusOf(r, "n_document_write_at");
  *written = static_cast<size_t>(r);
  return nbase::ok_status();
}

nbase::status_or<uint64_t> Document::Size() const {
  if (handle_ == nullptr) return nbase::failed_precondition_error("document is not open");
  uint64_t size = 0;
  const n_result r = n_document_size(handle_->document, &size);
  if (r < 0) return StatusOf(r, "n_document_size");
  return size;
}

nbase::status Document::SetSize(uint64_t size) {
  if (handle_ == nullptr) return nbase::failed_precondition_error("document is not open");
  return StatusOf(n_document_set_size(handle_->document, size), "n_document_set_size");
}

void Document::Close() {
  if (handle_ == nullptr) return;
  // REPLACE で開いた文書は、ここで中身が全部入れ替わる。
  n_handle_close(n_handle{handle_->document.handle});
  delete handle_;
  handle_ = nullptr;
}

nbase::status_or<Document> OpenDocument(nbase::string_view path, OpenMode mode) {
  n_document document{-1};
  const n_result r = n_document_open(path.data(), path.size(), AccessOf(mode), &document);
  if (r < 0) return StatusOf(r, nbase::str_cat("n_document_open: ", path));
  auto handle = std::make_unique<DocumentHandle>();
  handle->document = document;
  Document out;
  out.reset(handle.release());
  return out;
}

nbase::status_or<std::string> ReadWholeDocument(nbase::string_view path) {
  // 大きさを見て読み、読む間に伸びていれば読み直す。
  std::string data;
  for (;;) {
    const n_result size = n_document_load(path.data(), path.size(), reinterpret_cast<uint8_t*>(data.data()), data.size());
    if (size < 0) return StatusOf(size, nbase::str_cat("n_document_load: ", path));
    if (static_cast<size_t>(size) <= data.size()) {
      data.resize(static_cast<size_t>(size));
      return data;
    }
    data.resize(static_cast<size_t>(size));
  }
}

nbase::status WriteWholeDocument(nbase::string_view path, nbase::string_view data) {
  // 全部を一度に入れ替える（途中の中身をほかに見せない）。
  return StatusOf(n_document_save(path.data(), path.size(), reinterpret_cast<const uint8_t*>(data.data()), data.size()),
                  nbase::str_cat("n_document_save: ", path));
}

nbase::status AppendToDocument(nbase::string_view path, nbase::string_view data) {
  return StatusOf(n_document_append(path.data(), path.size(), reinterpret_cast<const uint8_t*>(data.data()), data.size()),
                  nbase::str_cat("n_document_append: ", path));
}

nbase::status_or<EntryKind> KindOf(nbase::string_view path) {
  n_entry entry{};
  entry.bytes = sizeof entry;
  const n_result r = n_entry_info(path.data(), path.size(), &entry);
  if (r == -N_ERR_NOT_FOUND) return EntryKind::kNotFound;
  if (r < 0) return StatusOf(r, nbase::str_cat("n_entry_info: ", path));
  return KindOfEntry(entry);
}

nbase::status_or<EntryInfo> InfoOf(nbase::string_view path) {
  n_entry entry{};
  entry.bytes = sizeof entry;
  const n_result r = n_entry_info(path.data(), path.size(), &entry);
  EntryInfo info;
  if (r == -N_ERR_NOT_FOUND) return info;
  if (r < 0) return StatusOf(r, nbase::str_cat("n_entry_info: ", path));
  info.kind = KindOfEntry(entry);
  info.size = entry.size;
  info.modified_ns = entry.modified * 1000000000LL + static_cast<int64_t>(entry.modified_ns);
  return info;
}

nbase::status RemoveEntry(nbase::string_view path) {
  return StatusOf(n_entry_remove(path.data(), path.size()), nbase::str_cat("n_entry_remove: ", path));
}

nbase::status MoveEntry(nbase::string_view from, nbase::string_view to) {
  return StatusOf(n_entry_move(from.data(), from.size(), to.data(), to.size()),
                  nbase::str_cat("n_entry_move: ", from, " -> ", to));
}

nbase::status ReplaceEntry(nbase::string_view from, nbase::string_view to) {
  return StatusOf(n_entry_replace(from.data(), from.size(), to.data(), to.size()),
                  nbase::str_cat("n_entry_replace: ", from, " -> ", to));
}

nbase::status CreateFolder(nbase::string_view path) {
  const n_result r = n_folder_create(path.data(), path.size());
  if (r == -N_ERR_EXISTS) return nbase::ok_status();  // あるのは失敗でない（上流の CreateDirectory と同じ）
  return StatusOf(r, nbase::str_cat("n_folder_create: ", path));
}

nbase::status_or<std::vector<FolderEntry>> ListFolder(nbase::string_view path) {
  std::vector<FolderEntry> out;
  std::vector<n_entry> page(64);
  uint64_t start = 0;
  for (;;) {
    for (n_entry& e : page) e.bytes = sizeof e;
    const n_result left = n_folder_list(path.data(), path.size(), page.data(), page.size(), sizeof(n_entry), start);
    if (left < 0) return StatusOf(left, nbase::str_cat("n_folder_list: ", path));
    const size_t got = std::min(page.size(), static_cast<size_t>(left));
    for (size_t i = 0; i < got; ++i) {
      FolderEntry e;
      e.name = NameOf(page[i]);
      e.kind = KindOfEntry(page[i]);
      if (e.kind == EntryKind::kDocument) e.size = page[i].size;
      out.push_back(std::move(e));
    }
    if (static_cast<size_t>(left) <= page.size()) return out;
    start += got;
  }
}

nbase::status RemoveFolderRecursively(nbase::string_view path) {
  // 中を先に消してから自分を消す。
  auto entries = ListFolder(path);
  if (!entries.ok()) {
    if (entries.status().code() == nbase::status_code::k_not_found) return nbase::ok_status();
    return std::move(entries).status();
  }
  for (const FolderEntry& e : *entries) {
    const std::string child = nbase::str_cat(path, "\\", e.name);
    const nbase::status s = e.kind == EntryKind::kFolder ? RemoveFolderRecursively(child) : RemoveEntry(child);
    if (!s.ok()) return s;
  }
  return RemoveEntry(path);
}

std::string TempFolder() {
  // 呼ぶプロセスの利用者の一時のフォルダー（中核のライブラリーが身元から決める）。
  std::string folder(260, '\0');
  for (;;) {
    const n_result n = n_temp_folder(folder.data(), folder.size());
    if (n < 0) return {};
    if (static_cast<size_t>(n) <= folder.size()) {
      folder.resize(static_cast<size_t>(n));
      return folder;
    }
    folder.resize(static_cast<size_t>(n));
  }
}

}  // namespace mozc::file
