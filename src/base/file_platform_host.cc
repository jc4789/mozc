// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// 文書の層の、ホストで組む時の実装。
//
// 何の為にあるか：辞書と表を作る生成器（dictionary/gen_*.py が食う *_main）は
// **ホストで**組んで走らせる。ホストには本物のファイルがあるので、ここでは
// std::filesystem と std::fstream をそのまま使う。
//
// **Nocturne の組みにはこの翻訳単位を入れない。** 入れると、Nocturne の上に
// POSIX の形（fd・open/read/write）を置く事になる。組みの時に一方だけを選ぶので、
// mozc の核の側には #ifdef が一行も入らない（base/file_platform.h の注記を見よ）。
#include "base/file_platform.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

#include "nbase/string.h"

namespace mozc::file {
namespace {

// Nocturne の名前は「C:\a\b」で、区切りは \ と / のどちらでもよい。ホストでは
// その名前をそのまま使えないので、この実装の中だけで写す。
//
// 但し、ホストで組む時は mozc の道具がホストの道（/tmp/... など）を渡す。
// だからここでは「C:\ で始まる時だけ、先頭を落として区切りの \ を / に直す」。
// それ以外はそのまま渡す（ホストの道として正しい）。
std::filesystem::path ToHostPath(nbase::string_view path) {
  std::string p(path);
  if (p.size() >= 2 && (p[0] == 'C' || p[0] == 'c') && p[1] == ':') {
    p.erase(0, 2);
  }
  for (char& c : p) {
    if (c == '\\') c = '/';
  }
  return std::filesystem::path(p);
}

nbase::status StatusFromErrno(int error_number, nbase::string_view what) {
  return nbase::errno_to_status(error_number, what);
}

}  // namespace

// 実装の中身。この見出しの外には出さない。
class DocumentHandle {
 public:
  std::fstream stream;
  std::filesystem::path path;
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
  handle_->stream.clear();
  handle_->stream.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
  if (!handle_->stream) {
    return nbase::data_loss_error("seek failed");
  }
  handle_->stream.read(static_cast<char*>(buf), static_cast<std::streamsize>(n));
  *read = static_cast<size_t>(handle_->stream.gcount());
  return nbase::ok_status();
}

nbase::status Document::WriteAt(uint64_t offset, const void* buf, size_t n,
                                size_t* written) {
  if (handle_ == nullptr) {
    return nbase::failed_precondition_error("document is not open");
  }
  handle_->stream.clear();
  handle_->stream.seekp(static_cast<std::streamoff>(offset), std::ios::beg);
  if (!handle_->stream) {
    return nbase::data_loss_error("seek failed");
  }
  handle_->stream.write(static_cast<const char*>(buf),
                        static_cast<std::streamsize>(n));
  if (!handle_->stream) {
    return nbase::data_loss_error("write failed");
  }
  *written = n;
  return nbase::ok_status();
}

nbase::status_or<uint64_t> Document::Size() const {
  if (handle_ == nullptr) {
    return nbase::failed_precondition_error("document is not open");
  }
  std::error_code ec;
  const auto s = std::filesystem::file_size(handle_->path, ec);
  if (ec) {
    return nbase::errno_to_status(ec.value(), "file_size");
  }
  return static_cast<uint64_t>(s);
}

nbase::status Document::SetSize(uint64_t size) {
  if (handle_ == nullptr) {
    return nbase::failed_precondition_error("document is not open");
  }
  std::error_code ec;
  std::filesystem::resize_file(handle_->path, size, ec);
  if (ec) {
    return nbase::errno_to_status(ec.value(), "resize_file");
  }
  return nbase::ok_status();
}

void Document::Close() {
  if (handle_ == nullptr) return;
  handle_->stream.close();
  delete handle_;
  handle_ = nullptr;
}

nbase::status_or<Document> OpenDocument(nbase::string_view path,
                                        OpenMode mode) {
  auto handle = std::make_unique<DocumentHandle>();
  handle->path = ToHostPath(path);
  handle->mode = mode;
  std::ios::openmode m = std::ios::binary;
  switch (mode) {
    case OpenMode::kRead:
      m |= std::ios::in;
      break;
    case OpenMode::kEdit:
      m |= std::ios::in | std::ios::out;
      break;
    case OpenMode::kCreate:
      m |= std::ios::out | std::ios::trunc;
      break;
    case OpenMode::kReplace:
      m |= std::ios::out | std::ios::trunc;
      break;
  }
  handle->stream.open(handle->path, m);
  if (!handle->stream.is_open()) {
    return nbase::not_found_error(nbase::str_cat("cannot open: ", path));
  }
  Document doc;
  doc.reset(handle.release());
  return doc;
}

nbase::status_or<std::string> ReadWholeDocument(nbase::string_view path) {
  auto opened = OpenDocument(path, OpenMode::kRead);
  if (!opened.ok()) return std::move(opened).status();
  Document& doc = *opened;
  auto size = doc.Size();
  if (!size.ok()) return std::move(size).status();
  std::string out;
  out.resize(static_cast<size_t>(*size));
  if (*size > 0) {
    size_t read = 0;
    if (const nbase::status s =
            doc.ReadAt(0, out.data(), out.size(), &read);
        !s.ok()) {
      return s;
    }
    out.resize(read);
  }
  return out;
}

nbase::status WriteWholeDocument(nbase::string_view path,
                                 nbase::string_view data) {
  auto opened = OpenDocument(path, OpenMode::kReplace);
  if (!opened.ok()) return std::move(opened).status();
  Document& doc = *opened;
  size_t written = 0;
  if (const nbase::status s = doc.WriteAt(0, data.data(), data.size(), &written);
      !s.ok()) {
    return s;
  }
  doc.Close();
  return nbase::ok_status();
}

nbase::status AppendToDocument(nbase::string_view path,
                               nbase::string_view data) {
  std::ofstream ofs(ToHostPath(path), std::ios::binary | std::ios::app);
  if (!ofs) {
    return nbase::not_found_error(nbase::str_cat("cannot append: ", path));
  }
  ofs.write(data.data(), static_cast<std::streamsize>(data.size()));
  if (!ofs) return nbase::data_loss_error("append failed");
  return nbase::ok_status();
}

nbase::status_or<EntryKind> KindOf(nbase::string_view path) {
  std::error_code ec;
  const auto p = ToHostPath(path);
  const auto st = std::filesystem::status(p, ec);
  if (ec) return EntryKind::kNotFound;
  if (std::filesystem::is_directory(st)) return EntryKind::kFolder;
  if (std::filesystem::exists(st)) return EntryKind::kDocument;
  return EntryKind::kNotFound;
}

nbase::status_or<EntryInfo> InfoOf(nbase::string_view path) {
  EntryInfo info;
  auto kind = KindOf(path);
  if (!kind.ok()) return std::move(kind).status();
  info.kind = *kind;
  if (info.kind == EntryKind::kNotFound) return info;
  std::error_code ec;
  const auto p = ToHostPath(path);
  if (info.kind == EntryKind::kDocument) {
    info.size = static_cast<uint64_t>(std::filesystem::file_size(p, ec));
    if (ec) return nbase::errno_to_status(ec.value(), "file_size");
  }
  const auto ftime = std::filesystem::last_write_time(p, ec);
  if (!ec) {
    // ホストの file_time_type は「時計の元」が決まっていないので、1970 年からの
    // ナノ秒に直す。ここはホストで組む時だけの道（製品の道ではない）。
    const auto since_epoch =
        ftime.time_since_epoch() - std::filesystem::file_time_type::clock::now().time_since_epoch();
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    info.modified_ns = static_cast<int64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(now + since_epoch)
            .count());
  }
  return info;
}

nbase::status RemoveEntry(nbase::string_view path) {
  std::error_code ec;
  const auto p = ToHostPath(path);
  const auto st = std::filesystem::status(p, ec);
  if (ec || !std::filesystem::exists(st)) {
    return nbase::not_found_error(nbase::str_cat("not found: ", path));
  }
  if (std::filesystem::is_directory(st)) {
    std::filesystem::remove(p, ec);
  } else {
    std::filesystem::remove(p, ec);
  }
  if (ec) return nbase::errno_to_status(ec.value(), "remove");
  return nbase::ok_status();
}

nbase::status MoveEntry(nbase::string_view from, nbase::string_view to) {
  std::error_code ec;
  const auto dest = ToHostPath(to);
  if (std::filesystem::exists(dest, ec)) {
    return nbase::already_exists_error(nbase::str_cat("exists: ", to));
  }
  std::filesystem::rename(ToHostPath(from), dest, ec);
  if (ec) return nbase::errno_to_status(ec.value(), "rename");
  return nbase::ok_status();
}

nbase::status ReplaceEntry(nbase::string_view from, nbase::string_view to) {
  std::error_code ec;
  std::filesystem::rename(ToHostPath(from), ToHostPath(to), ec);
  if (ec) return nbase::errno_to_status(ec.value(), "rename");
  return nbase::ok_status();
}

nbase::status CreateFolder(nbase::string_view path) {
  std::error_code ec;
  std::filesystem::create_directories(ToHostPath(path), ec);
  if (ec) return nbase::errno_to_status(ec.value(), "create_directories");
  return nbase::ok_status();
}

nbase::status_or<std::vector<FolderEntry>> ListFolder(
    nbase::string_view path) {
  std::vector<FolderEntry> out;
  std::error_code ec;
  const auto p = ToHostPath(path);
  if (!std::filesystem::is_directory(p, ec)) {
    return nbase::not_found_error(nbase::str_cat("not a folder: ", path));
  }
  for (const auto& entry : std::filesystem::directory_iterator(p, ec)) {
    FolderEntry e;
    e.name = entry.path().filename().string();
    if (entry.is_directory()) {
      e.kind = EntryKind::kFolder;
    } else {
      e.kind = EntryKind::kDocument;
      std::error_code size_ec;
      e.size = static_cast<uint64_t>(entry.file_size(size_ec));
    }
    out.push_back(std::move(e));
  }
  if (ec) return nbase::errno_to_status(ec.value(), "directory_iterator");
  return out;
}

nbase::status RemoveFolderRecursively(nbase::string_view path) {
  std::error_code ec;
  std::filesystem::remove_all(ToHostPath(path), ec);
  if (ec) return nbase::errno_to_status(ec.value(), "remove_all");
  return nbase::ok_status();
}

std::string TempFolder() {
  // ホストの一時の場所。mozc の核の側は「C:\Temp」のような Nocturne の名前を
  // 持ち込まず、この口だけを呼ぶ（base/file/temp_dir.cc）。
  std::error_code ec;
  const std::filesystem::path p = std::filesystem::temp_directory_path(ec);
  if (ec || p.empty()) return "/tmp";
  // 名前は Nocturne の形（区切りは \）にせず、ホストのまま返す：ホストの道具が
  // そのまま FileUtil::JoinPath に渡すので、ToHostPath が通す。
  return p.string();
}

}  // namespace mozc::file