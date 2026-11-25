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

#include "base/file_util.h"

#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstring>
// Use <filesystem> for multi-platform compatibility.
#include <filesystem>  // NOLINT(build/c++17)
#include <ios>
#include <iterator>
#include <string>
// Use <system_error> for std::filesystem::equivalent.
#include <system_error>  // NOLINT(build/c++11)
#include <utility>

#include "nbase/functional.h"
#include "nbase/log.h"
#include "nbase/status.h"
#include "nbase/status.h"
#include "nbase/string.h"
#include "nbase/string.h"
#include "nbase/string.h"
#include "nbase/string.h"
#include "nbase/string.h"
#include "nbase/span.h"
#include "base/file_stream.h"
#include "base/mmap.h"
#include "base/port.h"
#include "base/strings/pfchar.h"

#ifdef _WIN32
#include <wil/resource.h>
#include <windows.h>

#include "base/util.h"
#include "base/win32/wide_char.h"

#else  // _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif  // _WIN32

namespace {

#ifdef _WIN32
constexpr char kFileDelimiter = '\\';
#else   // _WIN32
constexpr char kFileDelimiter = '/';
#endif  // _WIN32

}  // namespace

// Ad-hoc workaround against macro problem on Windows.
// On Windows, following macros, defined when you include <windows.h>,
// should be removed here because they affects the method name definition of
// Util class.
// TODO(yukawa): Use different method name if applicable.
#undef CreateDirectory
#undef RemoveDirectory
#undef CopyFile

namespace mozc {
namespace {

constinit static std::atomic<FileUtilInterface*> g_mock = nullptr;

}  // namespace

// Macro to reduce boilerplate for mock delegation.
// Each mockable method checks g_mock and delegates if non-null.
#define MAYBE_INVOKE_MOCK(method, ...)                                    \
  if (FileUtilInterface* mock = g_mock.load(std::memory_order_acquire)) { \
    return mock->method(__VA_ARGS__);                                     \
  }

#ifdef _WIN32
namespace {

// Converts the Win32 error code to nbase::status_code.
nbase::status_code Win32ErrorToStatusCode(DWORD error_code) {
  switch (error_code) {
    case ERROR_SUCCESS:
      return nbase::status_code::k_ok;
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
      return nbase::status_code::k_not_found;
    case ERROR_ACCESS_DENIED:
      return nbase::status_code::k_permission_denied;
    case ERROR_ALREADY_EXISTS:
      return nbase::status_code::k_already_exists;
    default:
      return nbase::status_code::k_unknown;
  }
}

// Converts the Win32 error code to nbase::status.
nbase::status Win32ErrorToStatus(DWORD error_code, nbase::string_view message) {
  return nbase::status(Win32ErrorToStatusCode(error_code),
                      nbase::str_cat(message, ": error_code=", error_code));
}

nbase::status_or<DWORD> GetFileAttributes(const std::wstring& filename) {
  if (const DWORD attrs = ::GetFileAttributesW(filename.c_str());
      attrs != INVALID_FILE_ATTRIBUTES) {
    return attrs;
  }
  const DWORD error = ::GetLastError();
  return Win32ErrorToStatus(error, "GetFileAttributesW failed");
}

nbase::status SetFileAttributes(const std::wstring& filename, DWORD attrs) {
  if (::SetFileAttributesW(filename.c_str(), attrs)) {
    return nbase::ok_status();
  }
  const DWORD error = ::GetLastError();
  return Win32ErrorToStatus(
      error, nbase::str_cat("SetFileAttributesW failed: attrs = ", attrs));
}

// Some high-level file APIs such as MoveFileEx simply fail if the target file
// has some special attribute like read-only. This method tries to strip system,
// hidden, and read-only attributes from |filename|.
// This function does nothing if |filename| does not exist.
nbase::status StripWritePreventingAttributesIfExists(
    nbase::string_view filename) {
  if (nbase::status s = FileUtil::FileExists(filename); nbase::is_not_found(s)) {
    return nbase::ok_status();
  } else if (!s.ok()) {
    return s;
  }
  const pfstring pf_filename = to_pfstring(filename);
  constexpr DWORD kDropAttributes =
      FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_READONLY;
  nbase::status_or<DWORD> attributes = GetFileAttributes(pf_filename);
  if (!attributes.ok()) {
    return std::move(attributes).status();
  }
  if (*attributes & kDropAttributes) {
    const DWORD attrs = *attributes & ~kDropAttributes;
    if (nbase::status s = SetFileAttributes(pf_filename, attrs); !s.ok()) {
      return nbase::status(
          s.code(),
          nbase::str_format(
              "Cannot drop the write-preventing file attributes of %s: %s",
              filename, s.message()));
    }
  }
  return nbase::ok_status();
}

}  // namespace
#endif  // _WIN32

nbase::status FileUtil::CreateDirectory(nbase::string_view path) {
  MAYBE_INVOKE_MOCK(CreateDirectory, path);

  const pfstring pf_path = to_pfstring(path);

#if !defined(_WIN32)
  // On Windows, this check is skipped to avoid freeze of the host application.
  // This platform dependent behavior is a temporary solution to avoid
  // freeze of the host application.
  // https://github.com/google/mozc/issues/1076
  //
  // If the path already exists, returns OkStatus and does nothing.
  if (const nbase::status status = DirectoryExists(path); status.ok()) {
    return nbase::ok_status();
  }
#endif  // !_WIN32

#if defined(_WIN32)
  if (pf_path.empty()) {
    return nbase::invalid_argument_error("Failed to convert to wstring");
  }
  if (!::CreateDirectoryW(pf_path.c_str(), nullptr)) {
    return Win32ErrorToStatus(::GetLastError(), "CreateDirectoryW failed");
  }
  return nbase::ok_status();
#else   // !_WIN32
  if (::mkdir(pf_path.c_str(), 0700) != 0) {
    const int err = errno;
    return nbase::errno_to_status(err, "mkdir failed");
  }
  return nbase::ok_status();
#endif  // _WIN32
}

nbase::status FileUtil::RemoveDirectory(nbase::string_view dirname) {
  MAYBE_INVOKE_MOCK(RemoveDirectory, dirname);

  const pfstring pf_dirname = to_pfstring(dirname);

#ifdef _WIN32
  if (pf_dirname.empty()) {
    return nbase::invalid_argument_error("Failed to convert to wstring");
  }
  if (!::RemoveDirectoryW(pf_dirname.c_str())) {
    return Win32ErrorToStatus(::GetLastError(), "RemoveDirectoryW failed");
  }
  return nbase::ok_status();
#else   // !_WIN32
  if (::rmdir(pf_dirname.c_str()) != 0) {
    const int err = errno;
    return nbase::errno_to_status(err, "rmdir failed");
  }
  return nbase::ok_status();
#endif  // _WIN32
}

nbase::status FileUtil::RemoveDirectoryIfExists(nbase::string_view dirname) {
  nbase::status s = FileExists(dirname);
  if (s.ok()) {
    return RemoveDirectory(dirname);
  }
  if (nbase::is_not_found(s)) {
    return nbase::ok_status();
  }
  return s;
}

nbase::status FileUtil::Unlink(nbase::string_view filename) {
  MAYBE_INVOKE_MOCK(Unlink, filename);

  const pfstring pf_filename = to_pfstring(filename);

#ifdef _WIN32
  if (nbase::status s = StripWritePreventingAttributesIfExists(filename);
      !s.ok()) {
    return nbase::unknown_error(nbase::str_format(
        "StripWritePreventingAttributesIfExists failed: %s", s.ToString()));
  }
  if (pf_filename.empty()) {
    return nbase::invalid_argument_error("Utf8ToWide failed");
  }
  if (!::DeleteFileW(pf_filename.c_str())) {
    const DWORD err = ::GetLastError();
    return nbase::unknown_error(nbase::str_format("DeleteFileW failed: %d", err));
  }
  return nbase::ok_status();
#else   // !_WIN32
  if (::unlink(pf_filename.c_str()) != 0) {
    const int err = errno;
    return nbase::unknown_error(
        nbase::str_format("unlink failed: errno = %d", err));
  }
  return nbase::ok_status();
#endif  // _WIN32
}

nbase::status FileUtil::UnlinkIfExists(nbase::string_view filename) {
  nbase::status s = FileExists(filename);
  if (s.ok()) {
    return Unlink(filename);
  }
  if (nbase::is_not_found(s)) {
    return nbase::ok_status();
  }
  return s;
}

void FileUtil::UnlinkOrLogError(nbase::string_view filename) {
  if (nbase::status s = Unlink(filename); !s.ok()) {
    LOG(ERROR) << "Cannot unlink " << filename << ": " << s;
  }
}

nbase::status FileUtil::FileExists(nbase::string_view filename) {
  MAYBE_INVOKE_MOCK(FileExists, filename);

  const pfstring pf_filename = to_pfstring(filename);

#ifdef _WIN32
  if (pf_filename.empty()) {
    return nbase::invalid_argument_error("Utf8ToWide failed");
  }
  return GetFileAttributes(pf_filename).status();
#else   // !_WIN32
  struct stat s;
  if (::stat(pf_filename.c_str(), &s) == 0) {
    return nbase::ok_status();
  }
  const int err = errno;
  return nbase::errno_to_status(err, nbase::str_cat("Cannot stat ", filename));
#endif  // _WIN32
}

nbase::status FileUtil::DirectoryExists(nbase::string_view dirname) {
  MAYBE_INVOKE_MOCK(DirectoryExists, dirname);

  const pfstring pf_dirname = to_pfstring(dirname);

#ifdef _WIN32
  if (pf_dirname.empty()) {
    return nbase::invalid_argument_error("Utf8ToWide failed");
  }

  nbase::status_or<DWORD> attrs = GetFileAttributes(pf_dirname);
  if (!attrs.ok()) {
    return std::move(attrs).status();
  }
  return (*attrs & FILE_ATTRIBUTE_DIRECTORY) ? nbase::ok_status()
                                             : nbase::not_found_error(dirname);
#else   // !_WIN32
  struct stat s;
  if (::stat(pf_dirname.c_str(), &s) == 0) {
    return S_ISDIR(s.st_mode)
               ? nbase::ok_status()
               : nbase::not_found_error("Path exists but it's not a directory");
  }
  const int err = errno;
  return nbase::errno_to_status(err, nbase::str_cat("Cannot stat ", dirname));
#endif  // _WIN32
}

#ifdef _WIN32
bool FileUtil::HideFile(nbase::string_view filename) {
  return HideFileWithExtraAttributes(filename, 0);
}

bool FileUtil::HideFileWithExtraAttributes(nbase::string_view filename,
                                           DWORD extra_attributes) {
  if (nbase::status s = FileUtil::FileExists(filename); !s.ok()) {
    LOG(WARNING) << "File not exists: " << filename << ": " << s;
    return false;
  }

  const pfstring pf_filename = to_pfstring(filename);
  const nbase::status_or<DWORD> original_attributes =
      GetFileAttributes(pf_filename);
  if (!original_attributes.ok()) {
    LOG(ERROR) << original_attributes.status();
    return false;
  }
  nbase::status s = SetFileAttributes(
      pf_filename, (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM |
                    FILE_ATTRIBUTE_NOT_CONTENT_INDEXED | *original_attributes |
                    extra_attributes) &
                       ~FILE_ATTRIBUTE_NORMAL);
  if (!s.ok()) {
    LOG(ERROR) << s;
  }
  return s.ok();
}
#else   // _WIN32
bool FileUtil::HideFile(nbase::string_view filename) { return true; }
#endif  // _WIN32

nbase::status FileUtil::CopyFile(nbase::string_view from, nbase::string_view to) {
  MAYBE_INVOKE_MOCK(CopyFile, from, to);

#ifdef _WIN32
  const pfstring pf_from = to_pfstring(from);
  const pfstring pf_to = to_pfstring(to);

  if (pf_from.empty()) {
    return nbase::invalid_argument_error(
        nbase::str_cat("Cannot convert to wstring: ", from));
  }
  if (pf_to.empty()) {
    return nbase::invalid_argument_error(
        nbase::str_cat("Cannot convert to wstring: ", to));
  }
  if (nbase::status s = StripWritePreventingAttributesIfExists(to); !s.ok()) {
    return s;
  }
#endif  // _WIN32

  InputFileStream ifs(from, std::ios::binary);
  if (!ifs) {
    return nbase::unknown_error(nbase::str_cat("Can't open input file ", from));
  }

  OutputFileStream ofs(to, std::ios::binary | std::ios::trunc);
  if (!ofs) {
    return nbase::unknown_error(nbase::str_cat("Can't open output file ", to));
  }

  // TODO(taku): we have to check disk quota in advance.
  if (!(ofs << ifs.rdbuf())) {
    return nbase::unknown_error("Can't write data");
  }
  ifs.close();
  ofs.close();

#ifdef _WIN32
  nbase::status_or<DWORD> attrs = GetFileAttributes(pf_from);
  if (attrs.ok()) {
    if (nbase::status s = SetFileAttributes(pf_to, *attrs); !s.ok()) {
      LOG(ERROR) << s;
    }
  } else {
    LOG(ERROR) << attrs.status();
  }
#endif  // _WIN32

  return nbase::ok_status();
}

nbase::status_or<bool> FileUtil::IsEqualFile(nbase::string_view filename1,
                                           nbase::string_view filename2) {
  MAYBE_INVOKE_MOCK(IsEqualFile, filename1, filename2);

  nbase::status_or<Mmap> mmap1 = Mmap::Map(filename1, Mmap::READ_ONLY);
  if (!mmap1.ok()) {
    return std::move(mmap1).status();
  }
  nbase::status_or<Mmap> mmap2 = Mmap::Map(filename2, Mmap::READ_ONLY);
  if (!mmap2.ok()) {
    return std::move(mmap2).status();
  }
  return mmap1->span() == mmap2->span();
}

nbase::status_or<bool> FileUtil::IsEquivalent(nbase::string_view filename1,
                                            nbase::string_view filename2) {
  MAYBE_INVOKE_MOCK(IsEquivalent, filename1, filename2);

  // If either of filename1 or filename2 does not exist, an error is returned.
  // Because filesystem::equivalent on some environments returns false instead,
  // that case is checked here to keep the consistency.
  if (FileExists(filename1).ok() != FileExists(filename2).ok()) {
    return nbase::unknown_error("No such file or directory");
  }

  const std::filesystem::path src = to_pfstring(filename1);
  const std::filesystem::path dst = to_pfstring(filename2);

  std::error_code error_code;
  if (bool is_equiv = std::filesystem::equivalent(src, dst, error_code);
      !error_code) {
    return is_equiv;
  }
  return nbase::unknown_error(
      nbase::str_cat(error_code.value(), " ", error_code.message()));
}

nbase::status FileUtil::AtomicRename(nbase::string_view from,
                                    nbase::string_view to) {
  MAYBE_INVOKE_MOCK(AtomicRename, from, to);

  const pfstring pf_from = to_pfstring(from);
  const pfstring pf_to = to_pfstring(to);

#ifdef _WIN32

  const nbase::status_or<DWORD> original_attributes = GetFileAttributes(pf_from);
  if (!original_attributes.ok()) {
    return nbase::status(
        original_attributes.status().code(),
        nbase::str_format("GetFileAttributes failed: %s",
                        original_attributes.status().message()));
  }
  if (nbase::status s = StripWritePreventingAttributesIfExists(to); !s.ok()) {
    return nbase::status(
        s.code(),
        nbase::str_format("StripWritePreventingAttributesIfExists failed: %s",
                        s.message()));
  }
  // MoveFileExW fails with ERROR_ACCESS_DENIED or ERROR_SHARING_VIOLATION while
  // |to| is open by someone else, e.g. the user dictionary reloader running in
  // another thread or an antivirus software scanning the file. As such handles
  // are usually short-lived, retry several times before giving up.
  // Retry counts and intervals are based on Chromium's ImportantFileWriter.
  // https://github.com/chromium/chromium/blob/db776c333e0157636be44892c14e6e45bbe9b96e/base/files/important_file_writer.cc#L50-L61
  constexpr int kMaxRetries = 5;
  constexpr DWORD kRetryIntervalMsec = 100;
  for (int retry = 0;; ++retry) {
    if (::MoveFileExW(pf_from.c_str(), pf_to.c_str(),
                      MOVEFILE_COPY_ALLOWED | MOVEFILE_REPLACE_EXISTING)) {
      break;
    }
    const DWORD move_file_ex_error = ::GetLastError();
    const bool retriable = move_file_ex_error == ERROR_ACCESS_DENIED ||
                           move_file_ex_error == ERROR_SHARING_VIOLATION;
    if (!retriable || retry >= kMaxRetries) {
      return Win32ErrorToStatus(move_file_ex_error, "MoveFileExW failed");
    }
    ::Sleep(kRetryIntervalMsec);
  }
  if (nbase::status s = SetFileAttributes(pf_to, *original_attributes);
      !s.ok()) {
    return nbase::status(
        s.code(),
        nbase::str_format("SetFileAttributes failed: original_attrs: %d",
                        *original_attributes));
  }
  return nbase::ok_status();
#else   // !_WIN32
  // macOS: use rename(2), but rename(2) on macOS is not properly implemented,
  // atomic rename is POSIX spec though.
  // http://www.weirdnet.nl/apple/rename.html
  if (const int r = rename(pf_from.c_str(), pf_to.c_str()); r != 0) {
    const int err = errno;
    return nbase::unknown_error(
        nbase::str_format("errno(%d): %s", err, std::strerror(err)));
  }
  return nbase::ok_status();
#endif  // _WIN32
}

nbase::status FileUtil::CreateHardLink(nbase::string_view from,
                                      nbase::string_view to) {
  MAYBE_INVOKE_MOCK(CreateHardLink, from, to);

  const std::filesystem::path src = to_pfstring(from);
  const std::filesystem::path dst = to_pfstring(to);

  std::error_code error_code;
  std::filesystem::create_hard_link(src, dst, error_code);
  if (error_code) {
    return nbase::unknown_error(
        nbase::str_cat(error_code.message(), " (code=", error_code.value(), ")"));
  }
  return nbase::ok_status();
}

std::string FileUtil::JoinPath(
    const nbase::span<const nbase::string_view> components) {
  std::string output;
  for (const nbase::string_view component : components) {
    if (component.empty()) {
      continue;
    }
    if (!output.empty() && output.back() != kFileDelimiter) {
      output.append(1, kFileDelimiter);
    }
    nbase::str_append(&output, component);
  }
  return output;
}

// TODO(taku): what happens if filename == '/foo/bar/../bar/..
std::string FileUtil::Dirname(nbase::string_view filename) {
  const size_t p = filename.find_last_of(kFileDelimiter);
  if (p == nbase::string_view::npos) {
    return "";
  }
  return std::string(filename.substr(0, p));
}

std::string FileUtil::Basename(nbase::string_view filename) {
  const size_t p = filename.find_last_of(kFileDelimiter);
  if (p == nbase::string_view::npos) {
    return std::string(filename);
  }
  return std::string(filename.substr(p + 1));
}

std::string FileUtil::NormalizeDirectorySeparator(nbase::string_view path) {
  if constexpr (port::IsWindows()) {
    constexpr nbase::string_view kFileDelimiterForUnix = "/";
    constexpr nbase::string_view kFileDelimiterForWindows = "\\";
    return nbase::str_replace_all(
        path, {{kFileDelimiterForUnix, kFileDelimiterForWindows}});
  }
  return std::string(path);
}

nbase::status_or<FileTimeStamp> FileUtil::GetModificationTime(
    nbase::string_view filename) {
  MAYBE_INVOKE_MOCK(GetModificationTime, filename);

  const std::filesystem::path path = to_pfstring(filename);
  std::error_code error_code;
  const std::filesystem::file_time_type last_write_time =
      std::filesystem::last_write_time(path, error_code);
  if (error_code) {
    return nbase::errno_to_status(
        error_code.value(), nbase::str_cat("last_write_time failed: ", filename,
                                         ": ", error_code.message()));
  }
  return last_write_time.time_since_epoch().count();
}

nbase::status_or<std::string> FileUtil::ReadSymlink(nbase::string_view filename) {
  MAYBE_INVOKE_MOCK(ReadSymlink, filename);

  const std::filesystem::path path = to_pfstring(filename);
  std::error_code error_code;
  const std::filesystem::path link_path =
      std::filesystem::read_symlink(path, error_code);
  if (error_code) {
    return nbase::unknown_error(
        nbase::str_cat(error_code.message(), " (code=", error_code.value(), ")"));
  }
  return link_path.string();
}

nbase::status_or<std::string> FileUtil::GetContents(
    nbase::string_view filename, std::ios_base::openmode mode) {
  InputFileStream ifs(filename, mode | std::ios::ate);
  if (ifs.fail()) {
    const int err = errno;
    return nbase::errno_to_status(err, nbase::str_cat("Cannot open ", filename));
  }
  const ptrdiff_t size = ifs.tellg();
  if (size == -1) {
    const int err = errno;
    return nbase::errno_to_status(err, nbase::str_cat("tellg failed: ", filename));
  }
  ifs.seekg(0, std::ios_base::beg);
  std::string content;
  if (mode & std::ios::binary) {
    nbase::string_resize_and_overwrite(
        content, size, [&](char* buf, size_t buf_size) {
          ifs.read(buf, buf_size);
          return nbase::implicit_cast<size_t>(ifs.gcount());
        });
  } else {
    // In the text mode, the read size can be smaller than the file size as
    // "\r\n" can be translated to "\n" on Windows. Therefore, we just reserve a
    // buffer size and perform sequential read.
    content.reserve(size);
    content.assign(std::istreambuf_iterator<char>(ifs),
                   std::istreambuf_iterator<char>());
  }
  ifs.close();
  if (ifs.fail()) {
    const int err = errno;
    return nbase::errno_to_status(err, nbase::str_cat("Cannot read ", filename,
                                                 " of size ", size, " bytes"));
  }
  return content;
}

nbase::status FileUtil::SetContents(nbase::string_view filename,
                                   nbase::string_view content,
                                   std::ios_base::openmode mode) {
  OutputFileStream ofs(filename, mode);
  if (ofs.fail()) {
    const int err = errno;
    return nbase::errno_to_status(err, nbase::str_cat("Cannot open ", filename));
  }
  ofs << content;
  ofs.close();
  if (ofs.fail()) {
    const int err = errno;
    return nbase::errno_to_status(
        err,
        nbase::str_cat("Cannot write ", content.size(), " bytes to ", filename));
  }
  return nbase::ok_status();
}

void FileUtil::SetMockForUnitTest(FileUtilInterface* mock) {
  g_mock.store(mock, std::memory_order_release);
}

#undef MAYBE_INVOKE_MOCK

}  // namespace mozc
