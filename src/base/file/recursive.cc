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

// フォルダーを中身ごと消す。mozc の file::DeleteRecursively。
//
// 上流は二つの道を持っていた：他の OS では fts(3)（FTS_PHYSICAL で記号の輪を辿らず、
// FTS_XDEV で別の装置へ渡らず）、Windows では IFileOperation。どちらも Nocturne に無い。
//
// Nocturne の名前の層は「フォルダー」と「文書」の二つしか持たず、記号の輪も無い。
// だから「中を並べて、フォルダーなら潜り、文書なら消し、最後に自分を消す」だけで足りる。
// この形は文書の層（base/file_platform.h）の上に書けるので、組みの違いが無い。
//
// 上流と意味が同じ所：
//   - 記号の輪を辿らない（Nocturne に記号の輪が無いので、辿りようが無い）。
//   - 消せなかった時に途中で止まり、その status を返す。
#include "base/file/recursive.h"

#include <string>
#include <utility>

#include "nbase/log.h"
#include "nbase/status.h"
#include "nbase/string.h"
#include "base/file_platform.h"

namespace mozc::file {
namespace {

// 深さの上限。上流の fts も、深すぎる所は現実には無い。ここでは
// 「壊れた入れ子で止まらなくならない」為だけに置く（正常な木は到底届かない）。
constexpr int kMaxDepth = 256;

nbase::status DeleteRecursivelyInternal(nbase::string_view path, int depth) {
  if (depth > kMaxDepth) {
    return nbase::resource_exhausted_error(
        nbase::str_cat("folder nesting is too deep: ", path));
  }

  const auto kind = KindOf(path);
  if (!kind.ok()) return std::move(kind).status();
  if (*kind == EntryKind::kNotFound) {
    // 既に無いなら、消し終わっているのと同じ（上流の fts も同じ扱い）。
    return nbase::ok_status();
  }
  if (*kind == EntryKind::kDocument) {
    return RemoveEntry(path);
  }

  // フォルダー。中を先に消してから自分を消す。
  auto entries = ListFolder(path);
  if (!entries.ok()) return std::move(entries).status();
  for (const FolderEntry& entry : *entries) {
    const std::string child = nbase::str_cat(path, "\\", entry.name);
    const nbase::status s = DeleteRecursivelyInternal(child, depth + 1);
    if (!s.ok()) return s;
  }
  return RemoveEntry(path);
}

}  // namespace

nbase::status DeleteRecursively(nbase::string_view path) {
  return DeleteRecursivelyInternal(path, 0);
}

}  // namespace mozc::file
