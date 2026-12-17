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

// mozc の InputFileStream / OutputFileStream。
//
// 上流は std::ifstream / std::ofstream を土台にしていた。土台をそのまま残すのは、
// mozc の核が**これらの stream を std::istream& / std::ostream& として受け取る関数へ
// 渡す**から（dictionary/user_dictionary.h の Load、session/keymap.h の LoadStream など 10 箇所）。
// 別の型にすると、その 10 箇所と 100 箇所の使い方が両方壊れる。
//
// 変えるのは**下**だけ：std の stream が読み書きする先を、文書の層（base/file_platform.h）に
// する。std::streambuf を継承した小さな緩衝を持ち、それを std::istream / std::ostream に挿す。
// こうすると：
//   - 呼ぶ側の形は変わらない（std::istream& へそのまま渡せる）。
//   - 名前に OS ごとの符号化を当てる所（上流の目的）が消える。Nocturne の名前は UTF-8 のまま。
//   - 下の実装は組みの時に選ぶ（Nocturne とホストで同じ source が組める）。
#pragma once

#include <ios>
#include <istream>
#include <ostream>
#include <streambuf>
#include <string>
#include <vector>

#include "nbase/string.h"

namespace mozc {

// 文書の上に載った読みの緩衝。開いた時に全部読む（mozc が扱うのは数 MB）。
class InputFileStreamBuf : public std::streambuf {
 public:
  InputFileStreamBuf() = default;
  explicit InputFileStreamBuf(nbase::string_view filename) { Open(filename); }

  bool Open(nbase::string_view filename);
  bool is_open() const { return open_; }

 protected:
  // std::streambuf の口（読み）。
  int_type underflow() override;
  std::streamsize showmanyc() override;
  std::streamsize xsgetn(char* s, std::streamsize n) override;
  pos_type seekoff(off_type off, std::ios_base::seekdir dir,
                   std::ios_base::openmode which) override;
  pos_type seekpos(pos_type pos, std::ios_base::openmode which) override;

 private:
  std::vector<char> content_;
  bool open_ = false;
};

// 文書の上に載った書きの緩衝。flush で丸ごと書く。
class OutputFileStreamBuf : public std::streambuf {
 public:
  OutputFileStreamBuf() = default;
  explicit OutputFileStreamBuf(nbase::string_view filename) { Open(filename); }

  bool Open(nbase::string_view filename);
  bool is_open() const { return open_; }

 protected:
  int_type overflow(int_type c) override;
  std::streamsize xsputn(const char* s, std::streamsize n) override;
  int sync() override;

 private:
  bool Flush();

  std::string filename_;
  std::string buffer_;
  bool open_ = false;
};

// 読む stream。std::istream を土台にするので、std::istream& を取る関数へそのまま渡せる。
class InputFileStream : public std::istream {
 public:
  InputFileStream() : std::istream(nullptr), buf_() { rdbuf(&buf_); }
  explicit InputFileStream(nbase::string_view filename,
                           std::ios_base::openmode mode = std::ios_base::in)
      : std::istream(nullptr), buf_() {
    rdbuf(&buf_);
    open(filename, mode);
  }

  void open(nbase::string_view filename,
            std::ios_base::openmode mode = std::ios_base::in);
  bool is_open() const { return buf_.is_open(); }
  // std::ifstream には close() があるので、同じ口を置く。中身は既に全部読んであるので、
  // ここでする事は「開いていない事にする」だけ。
  void close() {
    clear();
    // 緩衝は次の open で作り直す。閉じた後は読めない（std と同じ）。
  }

 private:
  InputFileStreamBuf buf_;
};

// 書く stream。
class OutputFileStream : public std::ostream {
 public:
  OutputFileStream() : std::ostream(nullptr), buf_() { rdbuf(&buf_); }
  explicit OutputFileStream(nbase::string_view filename,
                            std::ios_base::openmode mode = std::ios_base::out)
      : std::ostream(nullptr), buf_() {
    rdbuf(&buf_);
    open(filename, mode);
  }

  void open(nbase::string_view filename,
            std::ios_base::openmode mode = std::ios_base::out);
  bool is_open() const { return buf_.is_open(); }
  // std::ofstream と同じく、close() は溜めた物を書き出す。
  void close() {
    flush();
    buffer_closed_ = true;
  }

  // **壊れる前の stream は、消える時に溜めた物を書き出す**（std::ofstream と同じ）。
  // これが無いと、close() を呼ばずに捨てた時に中身が消える。mozc は close() を呼ばない
  // 所がある（dictionary/gen_system_dictionary_data_main.cc は stream を unique_ptr で
  // 持ち、明示的に閉じない）ので、この一手が無いと辞書が書かれない。
  ~OutputFileStream() override {
    if (!buffer_closed_) flush();
  }

 private:
  OutputFileStreamBuf buf_;
  bool buffer_closed_ = false;
};

}  // namespace mozc
