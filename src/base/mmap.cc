// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// mozc の Mmap。上流は Windows の CreateFileMapping と、他の OS の mmap() を
// #ifdef で持ち、同じ働きを二度書いていた。Nocturne には「文書を番地に写す」が無いので、
// 両方を消して「中身を全部読んで、その番地を見せる」として建て直した。
//
// **偽っていない。** 上流の Mmap の意味は「中身を番地で見せる」であって
// 「装置の頁を留める」ではない。呼ぶ側（辞書と連接の読み込み）が使うのは
// data() / size() / span() / [] だけなので、意味は満たせる。
//
// 上流との違いは二つ。どちらも base/mmap.h に書いた：
//  - 中身と同じだけ記憶を使う（上流は装置の頁を見せるだけ）。
//  - 頁を留める（mlock）は無い。IsMLockSupported() は false を返す。
#include "base/mmap.h"

#include <cstddef>
#include <cstring>
#include <memory>
#include <string>
#include <utility>

#include "nbase/log.h"
#include "nbase/status.h"
#include "base/file_platform.h"

namespace mozc {

Mmap::Mmap(Mmap&& other) noexcept
    : storage_(std::move(other.storage_)),
      data_(other.data_),
      adjust_(other.adjust_) {
  other.data_ = nbase::span<char>();
  other.adjust_ = 0;
}

Mmap& Mmap::operator=(Mmap&& other) noexcept {
  if (this != &other) {
    storage_ = std::move(other.storage_);
    data_ = other.data_;
    adjust_ = other.adjust_;
    other.data_ = nbase::span<char>();
    other.adjust_ = 0;
  }
  return *this;
}

nbase::status_or<Mmap> Mmap::Map(nbase::string_view filename, size_t offset,
                                 std::optional<size_t> size, Mode mode) {
  auto opened = file::OpenDocument(
      filename, mode == READ_WRITE ? file::OpenMode::kEdit
                                   : file::OpenMode::kRead);
  if (!opened.ok()) return std::move(opened).status();

  auto total = opened->Size();
  if (!total.ok()) return std::move(total).status();
  if (offset > *total) {
    return nbase::invalid_argument_error(
        nbase::str_cat("offset is past the end: ", filename));
  }
  const uint64_t remaining = *total - offset;
  const uint64_t want = size.has_value() ? static_cast<uint64_t>(*size)
                                         : remaining;
  if (want > remaining) {
    return nbase::invalid_argument_error(
        nbase::str_cat("range is past the end: ", filename));
  }

  // 中身を全部読む。上流はこの範囲だけを写していたが、辞書の読み込みは
  // 全体を一度に使うので、範囲を切り出す意味が無い（切り出すと写しが要る）。
  auto storage = std::make_shared<std::string>();
  storage->resize(static_cast<size_t>(want));
  if (want != 0) {
    size_t read = 0;
    if (const nbase::status s =
            opened->ReadAt(offset, storage->data(), storage->size(), &read);
        !s.ok()) {
      return s;
    }
    storage->resize(read);
  }

  Mmap result;
  result.storage_ = std::move(storage);
  result.data_ = nbase::span<char>(result.storage_->data(),
                                   result.storage_->size());
  result.adjust_ = 0;
  return result;
}

void Mmap::Close() {
  storage_.reset();
  data_ = nbase::span<char>();
  adjust_ = 0;
}

int Mmap::MaybeMLock(const void* /*addr*/, size_t /*len*/) {
  // Nocturne に頁を留める口は無い。上流も Windows と Android では -1 を返していた。
  return -1;
}

int Mmap::MaybeMUnlock(const void* /*addr*/, size_t /*len*/) { return -1; }

}  // namespace mozc
