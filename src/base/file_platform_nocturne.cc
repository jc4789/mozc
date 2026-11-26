// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// 文書の層の、Nocturne の上で組む時の実装。
//
// 使う口は nocturne.h の文書とフォルダーの API だけ：
//
//   開く      n_document_open(path, N_DOCUMENT_READ / EDIT / CREATE / REPLACE)
//   読む      n_document_read_at(handle, offset, buf, n)
//   書く      n_document_write_at(handle, offset, buf, n)
//   大きさ    n_document_size(handle) / n_document_set_size(handle, size)
//   閉じる    n_handle_close(handle)（REPLACE はここで一気に入る）
//   丸ごと書く n_document_save(path, data, size)（一気に入る）
//   丸ごと読む n_document_load(path, &data, &size)（n_memory_release で返す）
//   足す      n_document_append(path, data, size)
//   種類      n_entry_info(path, &entry)
//   消す      n_entry_remove(path)
//   移す      n_entry_move(from, to) / n_entry_replace(from, to)
//   フォルダー n_folder_create(path) / n_folder_list(path, out, max, start)
//              n_folder_entries(path, &out)（全部を一度に）
//
// **形を変えない。** 文書は「名前で開く typed object と capability handle」で、
// 失敗は負の N_ERR_* で返る。errno は無い。fd も無い。ここで fd を作らない。
//
// この翻訳単位は Nocturne の組みにだけ入る（ホストの組みには入らない）。
// だから nocturne.h を読むのはこの file だけで済む。
#include "base/file_platform.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "nocturne.h"

namespace mozc::file {
namespace {

// N_ERR_* を nbase の status へ写す。Nocturne の失敗は負の数で返る。
nbase::status StatusFromResult(n_result r, nbase::string_view what) {
  if (r >= 0) return nbase::ok_status();
  std::string message(what);
  message.append(": ");
  message.append(n_result_text(static_cast<n_result>(r)));
  switch (-r) {
    case N_ERR_NOT_FOUND:
      return nbase::not_found_error(message);
    case N_ERR_EXISTS:
      return nbase::already_exists_error(message);
    case N_ERR_DENIED:
      return nbase::permission_denied_error(message);
    case N_ERR_NO_MEMORY:
      return nbase::resource_exhausted_error(message);
    case N_ERR_INVALID:
    case N_ERR_BAD_ADDRESS:
      return nbase::invalid_argument_error(message);
    case N_ERR_WRONG_KIND:
      return nbase::failed_precondition_error(message);
    case N_ERR_NO_HANDLE:
    case N_ERR_CLOSED:
      return nbase::aborted_error(message);
    case N_ERR_BUSY:
    case N_ERR_NOT_READY:
      return nbase::unavailable_error(message);
    case N_ERR_TIMEOUT:
      return nbase::deadline_exceeded_error(message);
    case N_ERR_CANCELLED:
      return nbase::cancelled_error(message);
    case N_ERR_TOO_LARGE:
      return nbase::resource_exhausted_error(message);
    case N_ERR_UNSUPPORTED:
      return nbase::unimplemented_error(message);
    case N_ERR_STOPPED:
      return nbase::aborted_error(message);
    case N_ERR_NOT_FOLDER:
    case N_ERR_IS_FOLDER:
      return nbase::failed_precondition_error(message);
    case N_ERR_IO:
    default:
      return nbase::internal_error(message);
  }
}

// 名前を NUL で終わった char の並びにする。Nocturne の道の口は const char* を取る。
std::string PathCString(nbase::string_view path) { return std::string(path); }

int AccessFor(OpenMode mode) {
  switch (mode) {
    case OpenMode::kRead:
      return N_DOCUMENT_READ;
    case OpenMode::kEdit:
      return N_DOCUMENT_EDIT;
    case OpenMode::kCreate:
      return N_DOCUMENT_CREATE;
    case OpenMode::kReplace:
      return N_DOCUMENT_REPLACE;
  }
  return N_DOCUMENT_READ;
}

}  // namespace

// 実装の中身。Nocturne の文書の handle をそのまま持つ。
class DocumentHandle {
 public:
  n_handle handle = -1;
  OpenMode mode = OpenMode::kRead;
};

Document::Document(Document&& other) noexcept : handle_(other.handle_) {
  other.handle_ = nullptr;
}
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

nbase::status Document::ReadAt(uint64_t offset, void* buf, size_t n,
                              size_t* read) const {
  if (handle_ == nullptr) {
    return nbase::failed_precondition_error("document is not open");
  }
  const n_result r =
      n_document_read_at(handle_->handle, offset, buf, n);
  if (r < 0) {
    return StatusFromResult(r, "n_document_read_at");
  }
  *read = static_cast<size_t>(r);
  return nbase::ok_status();
}

nbase::status Document::WriteAt(uint64_t offset, const void* buf, size_t n,
                                size_t* written) {
  if (handle_ == nullptr) {
    return nbase::failed_precondition_error("document is not open");
  }
  const n_result r =
      n_document_write_at(handle_->handle, offset, buf, n);
  if (r < 0) {
    return StatusFromResult(r, "n_document_write_at");
  }
  *written = static_cast<size_t>(r);
  return nbase::ok_status();
}

nbase::status_or<uint64_t> Document::Size() const {
  if (handle_ == nullptr) {
    return nbase::failed_precondition_error("document is not open");
  }
  const n_result r = n_document_size(handle_->handle);
  if (r < 0) {
    return StatusFromResult(r, "n_document_size");
  }
  return static_cast<uint64_t>(r);
}

nbase::status Document::SetSize(uint64_t size) {
  if (handle_ == nullptr) {
    return nbase::failed_precondition_error("document is not open");
  }
  return StatusFromResult(n_document_set_size(handle_->handle, size),
                          "n_document_set_size");
}

void Document::Close() {
  if (handle_ == nullptr) return;
  // REPLACE で開いた物は、ここで中身が一気に入る（n_handle_close の契約）。
  n_handle_close(handle_->handle);
  delete handle_;
  handle_ = nullptr;
}

nbase::status_or<Document> OpenDocument(nbase::string_view path,
                                        OpenMode mode) {
  const std::string c_path = PathCString(path);
  const n_handle h = n_document_open(c_path.c_str(), AccessFor(mode));
  if (h < 0) {
    return StatusFromResult(h, nbase::str_cat("n_document_open: ", path));
  }
  auto handle = std::make_unique<DocumentHandle>();
  handle->handle = h;
  handle->mode = mode;
  Document doc;
  doc.reset(handle.release());
  return doc;
}

nbase::status_or<std::string> ReadWholeDocument(nbase::string_view path) {
  // n_document_load は n_memory の頁に全部読む。受け取ったら必ず返す。
  const std::string c_path = PathCString(path);
  void* data = nullptr;
  size_t size = 0;
  const n_result r = n_document_load(c_path.c_str(), &data, &size);
  if (r < 0) {
    return StatusFromResult(r, nbase::str_cat("n_document_load: ", path));
  }
  std::string out(static_cast<const char*>(data), size);
  if (data != nullptr) {
    n_memory_release(data, size);
  }
  return out;
}

nbase::status WriteWholeDocument(nbase::string_view path,
                                 nbase::string_view data) {
  // n_document_save は丸ごと一気に入る（途中の状態を他の者に見せない）。
  const std::string c_path = PathCString(path);
  return StatusFromResult(n_document_save(c_path.c_str(), data.data(),
                                          data.size()),
                          nbase::str_cat("n_document_save: ", path));
}

nbase::status AppendToDocument(nbase::string_view path,
                               nbase::string_view data) {
  const std::string c_path = PathCString(path);
  return StatusFromResult(n_document_append(c_path.c_str(), data.data(),
                                            data.size()),
                          nbase::str_cat("n_document_append: ", path));
}

nbase::status_or<EntryKind> KindOf(nbase::string_view path) {
  const std::string c_path = PathCString(path);
  struct n_entry entry{};
  const n_result r = n_entry_info(c_path.c_str(), &entry);
  if (r == -N_ERR_NOT_FOUND) return EntryKind::kNotFound;
  if (r < 0) return StatusFromResult(r, "n_entry_info");
  if (entry.kind == N_KIND_FOLDER) return EntryKind::kFolder;
  return EntryKind::kDocument;
}

nbase::status_or<EntryInfo> InfoOf(nbase::string_view path) {
  const std::string c_path = PathCString(path);
  struct n_entry entry{};
  const n_result r = n_entry_info(c_path.c_str(), &entry);
  EntryInfo info;
  if (r == -N_ERR_NOT_FOUND) return info;
  if (r < 0) return StatusFromResult(r, "n_entry_info");
  info.kind = entry.kind == N_KIND_FOLDER ? EntryKind::kFolder
                                          : EntryKind::kDocument;
  info.size = entry.size;
  // n_entry の時は秒とその中のナノ秒に分かれている。一つにまとめる。
  info.modified_ns = entry.modified * 1000000000LL +
                     static_cast<int64_t>(entry.modified_ns);
  return info;
}

nbase::status RemoveEntry(nbase::string_view path) {
  const std::string c_path = PathCString(path);
  return StatusFromResult(n_entry_remove(c_path.c_str()),
                          nbase::str_cat("n_entry_remove: ", path));
}

nbase::status MoveEntry(nbase::string_view from, nbase::string_view to) {
  const std::string c_from = PathCString(from);
  const std::string c_to = PathCString(to);
  return StatusFromResult(n_entry_move(c_from.c_str(), c_to.c_str()),
                          nbase::str_cat("n_entry_move: ", from, " -> ", to));
}

nbase::status ReplaceEntry(nbase::string_view from, nbase::string_view to) {
  const std::string c_from = PathCString(from);
  const std::string c_to = PathCString(to);
  return StatusFromResult(n_entry_replace(c_from.c_str(), c_to.c_str()),
                          nbase::str_cat("n_entry_replace: ", from, " -> ", to));
}

nbase::status CreateFolder(nbase::string_view path) {
  const std::string c_path = PathCString(path);
  const n_result r = n_folder_create(c_path.c_str());
  // 既にあるのは失敗ではない（mozc の CreateDirectory と同じ意味）。
  if (r == -N_ERR_EXISTS) return nbase::ok_status();
  return StatusFromResult(r, nbase::str_cat("n_folder_create: ", path));
}

nbase::status_or<std::vector<FolderEntry>> ListFolder(
    nbase::string_view path) {
  const std::string c_path = PathCString(path);
  // フォルダーの全部を一度に取る。返るのは n_memory の頁なので必ず返す。
  struct n_entry* entries = nullptr;
  const n_result count = n_folder_entries(c_path.c_str(), &entries);
  if (count < 0) {
    return StatusFromResult(count, nbase::str_cat("n_folder_entries: ", path));
  }
  std::vector<FolderEntry> out;
  out.reserve(static_cast<size_t>(count));
  for (n_result i = 0; i < count; ++i) {
    FolderEntry e;
    e.name = entries[i].name;
    if (entries[i].kind == N_KIND_FOLDER) {
      e.kind = EntryKind::kFolder;
    } else {
      e.kind = EntryKind::kDocument;
      e.size = entries[i].size;
    }
    out.push_back(std::move(e));
  }
  if (entries != nullptr) {
    n_memory_release(entries, static_cast<size_t>(count) * sizeof(struct n_entry));
  }
  return out;
}

nbase::status RemoveFolderRecursively(nbase::string_view path) {
  // Nocturne に「中身ごと消す」一つの口は無い。中を並べて、先に中を消してから
  // 自分を消す。深い所はここで再帰する（mozc の一時フォルダーの掃除は浅い）。
  auto entries = ListFolder(path);
  if (!entries.ok()) {
    // 既に無いなら、消し終わっているのと同じ。
    if (entries.status().code() == nbase::status_code::k_not_found) {
      return nbase::ok_status();
    }
    return std::move(entries).status();
  }
  for (const FolderEntry& e : *entries) {
    const std::string child = nbase::str_cat(path, "\\", e.name);
    if (e.kind == EntryKind::kFolder) {
      if (const nbase::status s = RemoveFolderRecursively(child); !s.ok()) {
        return s;
      }
    } else {
      if (const nbase::status s = RemoveEntry(child); !s.ok()) {
        return s;
      }
    }
  }
  return RemoveEntry(path);
}

std::string TempFolder() {
  // Nocturne の一時の場所。利用者のフォルダーの下の AppData\Temp で、名前は libc の
  // n_temp_folder が身元から決める（このアプリの利用者の物だけが名乗る）。
  const char *folder = n_temp_folder();
  if (folder == nullptr || folder[0] == '\0') return "C:\\Temp";
  return std::string(folder);
}

}  // namespace mozc::file
