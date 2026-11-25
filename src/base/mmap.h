// Copyright 2010-2021, Google Inc.
// All rights reserved.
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

#ifndef MOZC_BASE_MMAP_H_
#define MOZC_BASE_MMAP_H_

#include <cstddef>
#include <memory>
#include <optional>
#include <string>

#include "nbase/status.h"
#include "nbase/string.h"
#include "nbase/span.h"

namespace mozc {

class Mmap final {
 public:
  enum Mode {
    READ_ONLY,
    READ_WRITE,
  };

  // Creates a mapping of an entire file into the address space.
  static nbase::status_or<Mmap> Map(nbase::string_view filename,
                                  Mode mode = READ_ONLY) {
    return Map(filename, 0, std::nullopt, mode);
  }

  // Creates a mapping of a partial region of a file into the address space. The
  // file region `[offset, offset + size)` is mapped to the returned instance.
  // If `size` is std::nullopt, the region from `offset` to the end of file is
  // mapped.
  static nbase::status_or<Mmap> Map(nbase::string_view filename, size_t offset,
                                  std::optional<size_t> size,
                                  Mode mode = READ_ONLY);

  Mmap() = default;

  Mmap(const Mmap&) = delete;
  Mmap& operator=(const Mmap&) = delete;

  Mmap(Mmap&& other) noexcept;
  Mmap& operator=(Mmap&& other) noexcept;

  ~Mmap() { Close(); }

  void Close();

  // Following mlock/munlock related functions work based on target environment.
  // In Android, Native Client, and Windows, we don't implement mlock, so these
  // functions returns false and -1. For other target platforms, these functions
  // call actual mlock/munlock functions and return it's result.
  // On Android, page-out is probably acceptable because
  // - Smaller RAM on the device.
  // - The storage is (usually) solid state thus page-in/out is expected to
  //   be faster.
  // On Linux, in the kernel version >= 2.6.9, user process can mlock. In older
  // kernel, it fails if the process is running in user privilege.
  // TODO(team): Check if mlock is really necessary for Mac.
  // Nocturne に mlock は無い（頁を留める口が無い）。だから「支えない」と言う。
  // 上流も Android と Windows では false を返していた（同じ扱い）。
  static constexpr bool IsMLockSupported() { return false; }
  static int MaybeMLock(const void* addr, size_t len);
  static int MaybeMUnlock(const void* addr, size_t len);

  constexpr char& operator[](size_t i) { return data_[i]; }
  constexpr char operator[](size_t i) const { return data_[i]; }
  constexpr char* begin() { return data_.begin(); }
  constexpr const char* begin() const { return data_.begin(); }
  constexpr char* end() { return data_.end(); }
  constexpr const char* end() const { return data_.end(); }
  constexpr char* data() { return data_.data(); }
  constexpr const char* data() const { return data_.data(); }
  constexpr nbase::span<char> span() { return data_; }
  constexpr nbase::span<const char> span() const { return data_; }
  constexpr nbase::string_view string_view() const {
    return nbase::string_view(data(), size());
  }

  constexpr bool empty() const { return data_.empty(); }
  constexpr size_t size() const { return data_.size(); }

 private:
  // Nocturne に「文書を番地に写す」は無い（base/file_platform.h の末尾を見よ）。
  // だから写像ではなく、**中身を全部読んで、その番地を見せる**。
  // 名前と意味（data() / size() / span() / []）は上流のままにしてあるので、
  // 100 箇所あまりの呼ぶ側は変わらない。
  //
  // 上流との違い：上流は装置の頁をそのまま見せる（大きな辞書でも記憶を使わない）。
  // こちらは中身と同じだけ記憶を使う。辞書は数十 MB なので、いまは許している。
  // 頁の共有（n_document_map）で置き換えられるようになったら、ここだけを差し替える。
  std::shared_ptr<std::string> storage_;
  nbase::span<char> data_;
  size_t adjust_ = 0;
};

}  // namespace mozc

#endif  // MOZC_BASE_MMAP_H_
