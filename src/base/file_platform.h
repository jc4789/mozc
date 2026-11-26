// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// 文書の層（mozc の file の呼び出しを受ける所）。
//
// **この見出しが境を持つ。** mozc の核は file を「名前で開く」「全部読む」「書く」
// 「大きさを言う」「消す」「移す」「並べる」の七つの意味でしか使わない。その七つを
// この層の口にして、下の実装を組みの時に選ぶ：
//
//   file_platform_nocturne.cc  Nocturne の文書の API（nocturne.h の n_document_* /
//                              n_entry_* / n_folder_*）で実装する。製品の組み。
//   file_platform_host.cc      ホストの道具（辞書と表を作る Python の生成器が食う物）を
//                              組む時の実装。ホストの std::filesystem を使う。
//
// **どちらか一方だけが組みに入る。** 二つを同時に組むと、同じ名前の関数が二つになって
// 組めない（それが狙いで、取り違えを組む時に気付ける）。呼ぶ側（mozc の核）には
// #ifdef を置かない：境はこの見出しの後ろにだけある。
//
// Nocturne の上に POSIX の形（fd・open/read/write・mmap・/・PATH）を作らない。
// 上の七つの意味を、Nocturne の文書の意味へそのまま写す。写せない物は写せないと書く
// （下の「Nocturne に無い物」を見よ）。
#pragma once

#include <cstddef>
#include <cstdint>

#include "nbase/span.h"
#include "nbase/status.h"
#include "nbase/string.h"

namespace mozc::file {

// 開いた文書。中身は実装が決める（この見出しは中身を持たない）。
// 呼ぶ側は「開いたら閉じる」だけを守る。
class DocumentHandle;

// 文書を開く時の意味。
enum class OpenMode {
  kRead,     // 読むだけ。無ければ失敗する。
  kEdit,     // 読み書き。無ければ失敗する。
  kCreate,   // 新しく作る。名前が使われていれば失敗する。
  kReplace,  // 新しい中身を丸ごと入れ替える（閉じた時に一気に入る）。
};

// 開いた文書。失敗は status で返す（例外は使わない）。
//
// 持ち主はこの型で、コピーできない（MoveDocument で移す）。閉じ忘れは落とし手で閉じる。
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

  // 読む。offset から n バイト。読めたバイト数を返す（終端なら 0）。
  // 失敗は負の値ではなく status で返したいので、呼ぶ側は ReadAt を使う。
  [[nodiscard]] nbase::status ReadAt(uint64_t offset, void* buf, size_t n,
                                     size_t* read) const;

  // 書く。offset から n バイト。書けたバイト数を返す。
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

// 一時の物を置くフォルダー。**この口も境を持つ**：実装は二つの翻訳単位の
// それぞれが一つずつ持ち、組みはどちらか一方だけを入れる（二つ入れると組めない）。
//   file_platform_host.cc     ホストの一時の場所（std::filesystem::temp_directory_path()）。
//                             データを作る道具をホストで走らせる時に使う。
//   file_platform_nocturne.cc Nocturne の一時の場所（利用者のフォルダーの下の AppData\Temp、
//                             n_temp_folder が名前を決める）。
// 呼ぶ側（base/file/temp_dir.cc）には #ifdef を置かない。
[[nodiscard]] std::string TempFolder();

// ---------------------------------------------------------------------------
// Nocturne に無い物（**stub を作らない**。呼ぶ側を直すか、この機能を落とす）
// ---------------------------------------------------------------------------
//
// 次の物は Nocturne の文書の API に当たる物が無い。ここに偽の実装を置かない：
//
//  - **写像（mmap）**。Nocturne に「文書を番地に写す」は無い。近い物は
//    n_document_map（読むだけ・頁の倍数・読んだ時に文書から読む共有の頁）で、
//    「番地を触った時に装置から読む」ではない。base/mmap.cc はこの層の上に
//    「全部読んで、その番地を見せる」として建て直す（下の Mmap を見よ）。
//  - **名前を付け替えずに同じ中身を指す二つ目の名前（hard link）**。
//    n_entry_move / n_entry_replace は名前を移すだけで、同じ文書に二つの名前を
//    持たせられない。FileUtil::CreateHardLink は呼ぶ側が無くなれば落とす。
//  - **記号の輪（symlink）**。Nocturne の名前の層に無い。ReadSymlink は落とす。
//  - **実行の権利・所有者の変更**。Nocturne は capability で決めるので、
//    文書に「実行できる」印は無い。ファイルの属性で分岐する所は落とす。
//  - **PATH の探索**。Nocturne に PATH は無い。プログラムの道は完全な名前で渡す。
//  - **標準の入力と出力（fd 0/1/2）**。Nocturne のプログラムは channel で渡す。
//    base/process.cc はこの層の外（Tier C）に落とす。

}  // namespace mozc::file