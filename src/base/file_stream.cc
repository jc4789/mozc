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

// mozc の InputFileStream / OutputFileStream の、文書の層の上の実装。
//
// 上流は std::ifstream / std::ofstream の open() を包んで、名前に OS ごとの符号化を
// 当てていた（Windows では UTF-16）。Nocturne の名前は UTF-8 のまま文書の API へ渡るので、
// 符号化を直す所が無い。だから緩衝（streambuf）だけを自前にして、
// 「開く・読む・書く・flush する」を文書の層へ写す。
//
// 読む側は開いた時に全部読む。mozc が扱うのは設定と辞書で数 MB なので、
// 「少しずつ読む」を写して毎回 API を呼ぶより素直で速い。
#include "base/file_stream.h"

#include <cstring>
#include <utility>

#include "nbase/status.h"
#include "base/file_platform.h"

namespace mozc {

// ---------------------------------------------------------------------------
// InputFileStreamBuf
// ---------------------------------------------------------------------------

bool InputFileStreamBuf::Open(nbase::string_view filename) {
  content_.clear();
  open_ = false;
  auto contents = file::ReadWholeDocument(filename);
  if (!contents.ok()) return false;
  content_.assign(contents->begin(), contents->end());
  open_ = true;
  setg(content_.data(), content_.data(), content_.data() + content_.size());
  return true;
}

InputFileStreamBuf::int_type InputFileStreamBuf::underflow() {
  if (!open_) return traits_type::eof();
  if (gptr() >= egptr()) return traits_type::eof();
  return traits_type::to_int_type(*gptr());
}

std::streamsize InputFileStreamBuf::showmanyc() {
  if (!open_) return 0;
  return static_cast<std::streamsize>(egptr() - gptr());
}

std::streamsize InputFileStreamBuf::xsgetn(char* s, std::streamsize n) {
  if (!open_ || n <= 0) return 0;
  const std::streamsize available = static_cast<std::streamsize>(egptr() - gptr());
  const std::streamsize take = n < available ? n : available;
  std::memcpy(s, gptr(), static_cast<size_t>(take));
  gbump(static_cast<int>(take));
  return take;
}

InputFileStreamBuf::pos_type InputFileStreamBuf::seekoff(
    off_type off, std::ios_base::seekdir dir, std::ios_base::openmode /*which*/) {
  if (!open_) return pos_type(off_type(-1));
  off_type base = 0;
  switch (dir) {
    case std::ios_base::beg:
      base = 0;
      break;
    case std::ios_base::cur:
      base = static_cast<off_type>(gptr() - eback());
      break;
    case std::ios_base::end:
      base = static_cast<off_type>(egptr() - eback());
      break;
    default:
      return pos_type(off_type(-1));
  }
  const off_type target = base + off;
  if (target < 0 || target > static_cast<off_type>(egptr() - eback())) {
    return pos_type(off_type(-1));
  }
  setg(eback(), eback() + target, egptr());
  return pos_type(target);
}

InputFileStreamBuf::pos_type InputFileStreamBuf::seekpos(
    pos_type pos, std::ios_base::openmode which) {
  return seekoff(static_cast<off_type>(pos), std::ios_base::beg, which);
}

// ---------------------------------------------------------------------------
// OutputFileStreamBuf
// ---------------------------------------------------------------------------

bool OutputFileStreamBuf::Open(nbase::string_view filename) {
  filename_ = std::string(filename);
  buffer_.clear();
  open_ = true;
  return true;
}

OutputFileStreamBuf::int_type OutputFileStreamBuf::overflow(int_type c) {
  if (!open_) return traits_type::eof();
  if (!traits_type::eq_int_type(c, traits_type::eof())) {
    buffer_.push_back(traits_type::to_char_type(c));
  }
  return traits_type::not_eof(c);
}

std::streamsize OutputFileStreamBuf::xsputn(const char* s, std::streamsize n) {
  if (!open_ || s == nullptr || n <= 0) return 0;
  buffer_.append(s, static_cast<size_t>(n));
  return n;
}

int OutputFileStreamBuf::sync() { return Flush() ? 0 : -1; }

bool OutputFileStreamBuf::Flush() {
  if (!open_) return false;
  const nbase::status s = file::WriteWholeDocument(filename_, buffer_);
  return s.ok();
}

// ---------------------------------------------------------------------------
// InputFileStream / OutputFileStream
// ---------------------------------------------------------------------------

void InputFileStream::open(nbase::string_view filename,
                           std::ios_base::openmode /*mode*/) {
  clear();
  if (!buf_.Open(filename)) {
    setstate(std::ios_base::failbit);
  }
}

void OutputFileStream::open(nbase::string_view filename,
                            std::ios_base::openmode /*mode*/) {
  clear();
  if (!buf_.Open(filename)) {
    setstate(std::ios_base::failbit);
  }
}

}  // namespace mozc
