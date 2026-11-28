// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// Mozc の文書の操作（開く、全部読む、書く、大きさ、消す、移す、並べる）の層。実装は次のどちらか一つだけをビルドに入れる。
//   file_platform_nocturne.cc  中核の契約（<nocturne/core.h>）の document と path の関数。エンジンのビルド。
//   file_platform_host.cc      ホストの std::filesystem。データを作るホストの道具のビルド。
// 呼ぶ側に #ifdef を置かない。Nocturne に無い操作（文書のメモリーへの割り当て、hard link、symlink、実行の権利、PATH、
// 標準の入出力）は、この層に置かない。base/mmap.cc はこの層で全部を読んでメモリーに置く。
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "nbase/span.h"
#include "nbase/status.h"
#include "nbase/string.h"

namespace mozc::file {

// 開いた文書の実装の中身。
class DocumentHandle;

// 文書を開く時の意味。
enum class OpenMode {
  kRead,     // 読むだけ。無ければ失敗する。
  kEdit,     // 読み書き。無ければ失敗する。
  kCreate,   // 新しく作る。名前が使われていれば失敗する。
  kReplace,  // 新しい中身を丸ごと入れ替える（閉じた時に一気に入る）。
};

// 開いた文書。失敗は status で返す。コピーできず、破棄で閉じる。
class Document {
 public:
  Document() = default;
  Document(const Document&) = delete;
  Document& operator=(const Document&) = delete;
  Document(Document&& other) noexcept;
  Document& operator=(Document&& other) noexcept;
  ~Document();

  // 使えるか。開くのに失敗した文書は false。
  bool is_open() const { return handle_ != nullptr; }

  // offset から n バイトを読み、読めたバイト数を read に書く（終わりなら 0）。
  [[nodiscard]] nbase::status ReadAt(uint64_t offset, void* buf, size_t n,
                                     size_t* read) const;

  // offset から n バイトを書き、書けたバイト数を written に書く。
  [[nodiscard]] nbase::status WriteAt(uint64_t offset, const void* buf,
                                      size_t n, size_t* written);

  // 中身の大きさ。
  [[nodiscard]] nbase::status_or<uint64_t> Size() const;

  // 中身の大きさを変える。新しく増えた所は 0 として読める。
  [[nodiscard]] nbase::status SetSize(uint64_t size);

  // 閉じる。既に閉じていれば何もしない。kReplace で開いた物はここで中身が入る。
  void Close();

  // 実装が使う。呼ぶ側は触らない。
  DocumentHandle* raw() const { return handle_; }
  void reset(DocumentHandle* handle);

 private:
  DocumentHandle* handle_ = nullptr;
};

// 文書を開く。
[[nodiscard]] nbase::status_or<Document> OpenDocument(nbase::string_view path,
                                                      OpenMode mode);

// 文書を丸ごと読む。大きさが分からない物（パイプなど）は無い前提。
[[nodiscard]] nbase::status_or<std::string> ReadWholeDocument(
    nbase::string_view path);

// 文書を丸ごと書く（一気に入る。途中の状態を他の者に見せない）。
[[nodiscard]] nbase::status WriteWholeDocument(nbase::string_view path,
                                               nbase::string_view data);

// 文書の末尾へ足す。
[[nodiscard]] nbase::status AppendToDocument(nbase::string_view path,
                                             nbase::string_view data);

// 名前の種類。
enum class EntryKind {
  kNotFound,
  kDocument,
  kFolder,
};

// 名前が何かを言う。
[[nodiscard]] nbase::status_or<EntryKind> KindOf(nbase::string_view path);

// 一つの名前の情報。
struct EntryInfo {
  EntryKind kind = EntryKind::kNotFound;
  uint64_t size = 0;
  // 最後に変わった時（壁時計のナノ秒。1970 年より前にはならない）。
  int64_t modified_ns = 0;
};

[[nodiscard]] nbase::status_or<EntryInfo> InfoOf(nbase::string_view path);

// 名前を消す。
[[nodiscard]] nbase::status RemoveEntry(nbase::string_view path);

// 名前を移す。移す先が使われていれば失敗する（置き換えない）。
[[nodiscard]] nbase::status MoveEntry(nbase::string_view from,
                                      nbase::string_view to);

// 移す先が文書なら置き換える（一気に入る）。
[[nodiscard]] nbase::status ReplaceEntry(nbase::string_view from,
                                         nbase::string_view to);

// フォルダーを作る。既にあれば成功（mozc の CreateDirectory と同じ意味）。
[[nodiscard]] nbase::status CreateFolder(nbase::string_view path);

// フォルダーの中の名前を並べる。一つ分の名前と種類を返す。
struct FolderEntry {
  std::string name;
  EntryKind kind = EntryKind::kNotFound;
  uint64_t size = 0;
};

[[nodiscard]] nbase::status_or<std::vector<FolderEntry>> ListFolder(
    nbase::string_view path);

// フォルダーを中身ごと消す。
[[nodiscard]] nbase::status RemoveFolderRecursively(nbase::string_view path);

// 一時のファイルを置くフォルダー。
[[nodiscard]] std::string TempFolder();

}  // namespace mozc::file