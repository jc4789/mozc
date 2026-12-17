// Copyright 2010-2021, Google Inc.
// All rights reserved.
// Copyright (c) Nocturne contributors.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are
// met:
//
//     * Redistributions of source code must retain the above copyright
// notice, this list of conditions and the following disclaimer.
//     * Redistributions in binary form must reproduce the above
// copyright notice, this list of conditions and the following disclaimer
// in the documentation and/or other materials provided with the
// distribution.
//     * Neither the name of Google Inc. nor the names of its
// contributors may be used to endorse or promote products derived from
// this software without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
// "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
// LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
// A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
// OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
// SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
// LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
// DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
// THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
// (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
// OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

// mozc の FileUtil。名前はそのままに、中身を文書の層（base/file_platform.h）の上へ建て直した。
//
// 上流のこの file は、Windows の Win32 と、他の OS の POSIX の両方を #ifdef で持ち、
// 同じ働きを二度書いていた。Nocturne はそのどちらでもないので、両方を消して、
// 七つの意味（開く・読む・書く・大きさ・消す・移す・並べる）だけを持つ層へ写した。
//
// **この file に #ifdef は無い。** 組みの違い（Nocturne とホスト）は、下の層の
// 翻訳単位を選ぶ事で決まる（file_platform_nocturne.cc と file_platform_host.cc）。
// だから同じ source が両方で組める。
//
// 上流に在った物のうち、Nocturne に当たる物が無い物は、**偽の実装を置かずに落とした**。
// 落とした物と理由は base/file_platform.h の末尾にまとめてある。
#include "base/file_util.h"

#include <atomic>
#include <cstddef>
#include <iterator>
#include <string>
#include <utility>

#include "nbase/container.h"
#include "nbase/functional.h"
#include "nbase/log.h"
#include "nbase/span.h"
#include "nbase/status.h"
#include "nbase/string.h"
#include "base/file_platform.h"

namespace mozc {
namespace {

constinit std::atomic<FileUtilInterface*> g_mock = nullptr;

}  // namespace

// 試験の時に差し替える為の控え。呼ぶ側は変えない。
#define MAYBE_INVOKE_MOCK(method, ...)                                    \
  if (FileUtilInterface* mock = g_mock.load(std::memory_order_acquire)) { \
    return mock->method(__VA_ARGS__);                                     \
  }

// 名前の区切り。Nocturne の名前は \ と / のどちらでも書ける（nocturne.h の注記）。
// 組みで変えない：Nocturne の名前の層が両方を受けるので、ここで選ぶ必要が無い。
// 但し、mozc が組み立てる名前に混ざらないよう、こちらから書く時は \ にする。
namespace {
constexpr char kFileDelimiter = '\\';
}  // namespace

// ---------------------------------------------------------------------------
// 名前の組み立て（組みに依らない純粋な計算）
// ---------------------------------------------------------------------------

std::string FileUtil::JoinPath(
    const nbase::span<const nbase::string_view> components) {
  std::string output;
  for (const nbase::string_view component : components) {
    if (component.empty()) {
      continue;
    }
    if (!output.empty() && output.back() != kFileDelimiter &&
        output.back() != '/') {
      output.append(1, kFileDelimiter);
    }
    nbase::str_append(&output, component);
  }
  return output;
}

std::string FileUtil::Dirname(nbase::string_view filename) {
  const size_t p = filename.find_last_of("/\\");
  if (p == nbase::string_view::npos) {
    return "";
  }
  return std::string(filename.substr(0, p));
}

std::string FileUtil::Basename(nbase::string_view filename) {
  const size_t p = filename.find_last_of("/\\");
  if (p == nbase::string_view::npos) {
    return std::string(filename);
  }
  return std::string(filename.substr(p + 1));
}

std::string FileUtil::NormalizeDirectorySeparator(nbase::string_view path) {
  // Nocturne の名前の層は / と \ のどちらでも受けるので、直す必要が無い。
  // 上流は Windows でだけ / を \ に直していた（他の OS では何もしない）。
  return std::string(path);
}

// ---------------------------------------------------------------------------
// 名前が在るか
// ---------------------------------------------------------------------------

nbase::status FileUtil::FileExists(nbase::string_view filename) {
  MAYBE_INVOKE_MOCK(FileExists, filename);
  auto kind = file::KindOf(filename);
  if (!kind.ok()) return std::move(kind).status();
  if (*kind == file::EntryKind::kDocument) return nbase::ok_status();
  if (*kind == file::EntryKind::kFolder) {
    return nbase::failed_precondition_error(
        nbase::str_cat(filename, " is a folder"));
  }
  return nbase::not_found_error(nbase::str_cat("not found: ", filename));
}

nbase::status FileUtil::DirectoryExists(nbase::string_view dirname) {
  MAYBE_INVOKE_MOCK(DirectoryExists, dirname);
  auto kind = file::KindOf(dirname);
  if (!kind.ok()) return std::move(kind).status();
  if (*kind == file::EntryKind::kFolder) return nbase::ok_status();
  if (*kind == file::EntryKind::kDocument) {
    return nbase::failed_precondition_error(
        nbase::str_cat(dirname, " is a document"));
  }
  return nbase::not_found_error(nbase::str_cat("not found: ", dirname));
}

// ---------------------------------------------------------------------------
// フォルダー
// ---------------------------------------------------------------------------

nbase::status FileUtil::CreateDirectory(nbase::string_view path) {
  MAYBE_INVOKE_MOCK(CreateDirectory, path);
  // 既に在れば成功（上流と同じ意味）。
  return file::CreateFolder(path);
}

nbase::status FileUtil::RemoveDirectory(nbase::string_view dirname) {
  MAYBE_INVOKE_MOCK(RemoveDirectory, dirname);
  auto kind = file::KindOf(dirname);
  if (!kind.ok()) return std::move(kind).status();
  if (*kind != file::EntryKind::kFolder) {
    return nbase::failed_precondition_error(
        nbase::str_cat(dirname, " is not a folder"));
  }
  return file::RemoveEntry(dirname);
}

nbase::status FileUtil::RemoveDirectoryIfExists(nbase::string_view dirname) {
  auto kind = file::KindOf(dirname);
  if (!kind.ok()) return std::move(kind).status();
  if (*kind == file::EntryKind::kNotFound) return nbase::ok_status();
  return RemoveDirectory(dirname);
}

// ---------------------------------------------------------------------------
// 文書
// ---------------------------------------------------------------------------

nbase::status FileUtil::Unlink(nbase::string_view filename) {
  MAYBE_INVOKE_MOCK(Unlink, filename);
  return file::RemoveEntry(filename);
}

nbase::status FileUtil::UnlinkIfExists(nbase::string_view filename) {
  auto kind = file::KindOf(filename);
  if (!kind.ok()) return std::move(kind).status();
  if (*kind == file::EntryKind::kNotFound) return nbase::ok_status();
  return Unlink(filename);
}

void FileUtil::UnlinkOrLogError(nbase::string_view filename) {
  if (const nbase::status s = UnlinkIfExists(filename); !s.ok()) {
    LOG(ERROR) << "UnlinkIfExists failed for: " << filename << ": " << s;
  }
}

nbase::status FileUtil::CopyFile(nbase::string_view from,
                                 nbase::string_view to) {
  MAYBE_INVOKE_MOCK(CopyFile, from, to);
  auto contents = file::ReadWholeDocument(from);
  if (!contents.ok()) return std::move(contents).status();
  return file::WriteWholeDocument(to, *contents);
}

nbase::status_or<bool> FileUtil::IsEqualFile(nbase::string_view filename1,
                                             nbase::string_view filename2) {
  MAYBE_INVOKE_MOCK(IsEqualFile, filename1, filename2);
  auto a = file::ReadWholeDocument(filename1);
  if (!a.ok()) return std::move(a).status();
  auto b = file::ReadWholeDocument(filename2);
  if (!b.ok()) return std::move(b).status();
  return *a == *b;
}

nbase::status_or<bool> FileUtil::IsEquivalent(nbase::string_view filename1,
                                              nbase::string_view filename2) {
  MAYBE_INVOKE_MOCK(IsEquivalent, filename1, filename2);
  // Nocturne に hard link は無いので、「同じ中身なら同じ物」とみなす。
  // 上流の std::filesystem::equivalent は「同じ実体を指すか」を見る（別物）。
  // これは上流より強い（別の名前でも中身が同じなら真になる）ので、注意して使う。
  return IsEqualFile(filename1, filename2);
}

nbase::status FileUtil::AtomicRename(nbase::string_view from,
                                     nbase::string_view to) {
  MAYBE_INVOKE_MOCK(AtomicRename, from, to);
  // Nocturne の n_entry_replace は「移す先が文書なら置き換える（一気に入る）」。
  // 上流のこの関数の意味（途中の状態を他の者に見せない）と同じ。
  return file::ReplaceEntry(from, to);
}

nbase::status FileUtil::CreateHardLink(nbase::string_view from,
                                       nbase::string_view to) {
  MAYBE_INVOKE_MOCK(CreateHardLink, from, to);
  // Nocturne の名前の層に hard link は無い（同じ文書に二つの名前を持たせられない）。
  // 偽って「中身を写す」と、片方を書き換えた時にもう片方が変わらないので、
  // hard link を期待する呼ぶ側を静かに壊す。だから実装しない。
  return nbase::unimplemented_error(
      nbase::str_cat("hard links are not available on Nocturne: ", from, " -> ",
                     to));
}

// ---------------------------------------------------------------------------
// 時と中身
// ---------------------------------------------------------------------------

nbase::status_or<FileTimeStamp> FileUtil::GetModificationTime(
    nbase::string_view filename) {
  MAYBE_INVOKE_MOCK(GetModificationTime, filename);
  auto info = file::InfoOf(filename);
  if (!info.ok()) return std::move(info).status();
  if (info->kind == file::EntryKind::kNotFound) {
    return nbase::not_found_error(nbase::str_cat("not found: ", filename));
  }
  // FileTimeStamp はマイクロ秒の数（上流は time_t とマイクロ秒を別々に持っていた所を
  // この型にまとめてある）。Nocturne の n_entry は秒とその中のナノ秒なので、ここで直す。
  return static_cast<FileTimeStamp>(info->modified_ns / 1000);
}

nbase::status_or<std::string> FileUtil::ReadSymlink(
    nbase::string_view filename) {
  MAYBE_INVOKE_MOCK(ReadSymlink, filename);
  // Nocturne の名前の層に記号の輪（symlink）は無い。偽の道を返さない。
  return nbase::unimplemented_error(
      nbase::str_cat("symbolic links are not available on Nocturne: ", filename));
}

nbase::status_or<std::string> FileUtil::GetContents(
    nbase::string_view filename, std::ios_base::openmode /*mode*/) {
  // 上流は mode で binary と text を分けていた（Windows の改行の変換の為）。
  // Nocturne の文書はバイトの並びなので、分ける必要が無い。
  return file::ReadWholeDocument(filename);
}

nbase::status FileUtil::SetContents(nbase::string_view filename,
                                    nbase::string_view content,
                                    std::ios_base::openmode /*mode*/) {
  return file::WriteWholeDocument(filename, content);
}

// ---------------------------------------------------------------------------
// 隠す（上流は Windows の属性だけ）
// ---------------------------------------------------------------------------

bool FileUtil::HideFile(nbase::string_view filename) {
  // Nocturne の文書に「隠す」印は無い（見えるかどうかは capability と名前の層が決める）。
  // 上流も Windows 以外では true を返していた（何もしない）ので、ここも何もせず true。
  // 但し「隠した」と嘘は言わない：ファイルがある事だけ確かめて返す。
  return FileUtil::FileExists(filename).ok();
}

void FileUtil::SetMockForUnitTest(FileUtilInterface* mock) {
  g_mock.store(mock, std::memory_order_release);
}

}  // namespace mozc
