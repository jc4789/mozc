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

#include "base/file/temp_dir.h"

#include <cerrno>
#include <optional>
#include <string>
#include <utility>

#include "nbase/log.h"
#include "nbase/status.h"
#include "nbase/status.h"
#include <optional>
#include <string>
#include <utility>

#include "nbase/random.h"
#include "nbase/status.h"
#include "nbase/string.h"
#include "base/environ.h"
#include "base/file/recursive.h"
#include "base/file_util.h"
#include "base/file_platform.h"

namespace mozc {
namespace {

bool TryTempDirectory(const std::string &dir) {
  return FileUtil::DirectoryExists(dir).ok();
}

std::optional<std::string> TryTempEnv(const char *envname) {
  std::string env = Environ::GetEnv(envname);
  if (env.empty()) {
    return std::nullopt;
  }
  if (TryTempDirectory(env)) {
    return env;
  }
  return std::nullopt;
}

}  // namespace

TempFile::~TempFile() {
  if (keep_) {
    return;
  }
  const nbase::status s = FileUtil::UnlinkIfExists(path_);
  if (!s.ok()) {
    LOG(WARNING) << "Failed to remove temporary file (" << path_ << ") :" << s;
  }
}

namespace {
#ifdef _WIN32

DWORD GetTempPath(const nbase::span<wchar_t> buf) {
  // Use GetTempPath2 if it's available (Windows 10 Build 20348 or later).
  // DWORD GetTempPath2W([in]  DWORD  BufferLength, [out] LPWSTR Buffer));
  using Func = DWORD(WINAPI *)(DWORD, LPWSTR);
  Func get_temp_path_2_w = reinterpret_cast<Func>(
      GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetTempPath2W"));
  if (get_temp_path_2_w) {
    return get_temp_path_2_w(buf.size(), buf.data());
  }
  return ::GetTempPathW(buf.size(), buf.data());
}

UINT GetTempFileNameW(const nbase::string_view path, const wchar_t *prefix,
                      wchar_t *output) {
  return ::GetTempFileNameW(win32::Utf8ToWide(path).c_str(), prefix, 0, output);
}

#endif  // _WIN32
}  // namespace

TempDirectory::~TempDirectory() {
  if (keep_) {
    return;
  }
  const nbase::status s = file::DeleteRecursively(path_);
  if (!s.ok()) {
    LOG(WARNING) << "Failed to remove temporary directory (" << path_
                 << ") :" << s;
  }
}

TempDirectory TempDirectory::Default() {
  // 上流は TEST_TMPDIR・TMPDIR・TEMP の環境変数と、/tmp・/sdcard・現在の
  // フォルダーを順に試していた。どれも「他の OS の流儀」である。
  //
  // **一時の場所は実装が決める**（この file は mozc の核の中にあり、ホストの
  // 道具にも Nocturne のプログラムにも組まれる）。境は base/file_platform.h の
  // TempFolder() で、組みが選んだ側だけが実装を持つ：
  //   file_platform_host.cc     ホストの一時の場所（std::filesystem::temp_directory_path）
  //   file_platform_nocturne.cc Nocturne の利用者の一時のフォルダー（n_temp_folder）
  // ここで OS の道を書かない。書くと、ホストの道具が Nocturne の道を開こうとして
  // 落ちる（C:\\Temp はホストに無い）。
  //
  // 上流の「環境変数で上書きできる」は残す：TEST_TMPDIR だけは受ける
  // （試験の為の物で、Nocturne のプログラムも設定で渡す）。
  //
  // この道が無い場合は、呼ぶ側が作る（CreateTempDirectory が作る）。
  if (std::optional<std::string> tmpdir = TryTempEnv("TEST_TMPDIR"); tmpdir) {
    return TempDirectory(*std::move(tmpdir));
  }
  return TempDirectory(file::TempFolder());
}

nbase::status_or<TempFile> TempDirectory::CreateTempFile() const {
  // 上流は mkstemp（POSIX）と GetTempFileNameW（Windows）を使っていた。
  // Nocturne に「名前を予約して開く」口は無いので、名前を作って
  // 「既にあれば作り直す」を自分で回す（CreateFolder と同じ考え方）。
  //
  // 乱数は nbase の物を使う（種は組みごとに違う）。
  nbase::bit_gen gen;
  for (int attempt = 0; attempt < 32; ++attempt) {
    const std::string name =
        nbase::str_cat("mozc-", nbase::str_format("%08x", nbase::uniform(
                                                              gen, 0u, 0xffffffffu)));
    const std::string path = FileUtil::JoinPath(path_, name);
    // 既にあるなら次の名前にする（上流の mkstemp と同じく、作れるまで回す）。
    if (file::KindOf(path).value_or(file::EntryKind::kNotFound) !=
        file::EntryKind::kNotFound) {
      continue;
    }
    if (const nbase::status s = FileUtil::SetContents(path, ""); !s.ok()) {
      return s;
    }
    return TempFile(path);
  }
  return nbase::unavailable_error(
      nbase::str_cat("Can't create a temporary file in ", path_));
}

nbase::status_or<TempDirectory> TempDirectory::CreateTempDirectory() const {
  // 上流は mkdtemp（POSIX）と Win32 の組み合わせだった。Nocturne では
  // 名前を作って CreateDirectory を試し、既にあれば次の名前にする。
  nbase::bit_gen gen;
  for (int attempt = 0; attempt < 32; ++attempt) {
    const std::string name =
        nbase::str_cat("mozc-", nbase::str_format("%08x", nbase::uniform(
                                                              gen, 0u, 0xffffffffu)));
    const std::string path = FileUtil::JoinPath(path_, name);
    if (file::KindOf(path).value_or(file::EntryKind::kNotFound) !=
        file::EntryKind::kNotFound) {
      continue;
    }
    const nbase::status s = file::CreateFolder(path);
    if (!s.ok()) return s;
    return TempDirectory(path, false);
  }
  return nbase::unavailable_error(
      nbase::str_cat("Can't create a temporary directory in ", path_));
}

}  // namespace mozc
