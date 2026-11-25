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

#ifndef MOZC_BASE_FILE_UTIL_H_
#define MOZC_BASE_FILE_UTIL_H_

#include <cstdint>
#include <ios>
#include <string>

#include "nbase/status.h"
#include "nbase/status.h"
#include "nbase/string.h"
#include "nbase/span.h"

#ifdef _WIN32
#include <windows.h>
#endif  // _WIN32

// Ad-hoc workaround against macro problem on Windows.
// On Windows, following macros, defined when you include <windows.h>,
// should be removed here because they affects the method name definition of
// Util class.
// TODO(yukawa): Use different method name if applicable.
#undef CreateDirectory
#undef RemoveDirectory
#undef CopyFile

namespace mozc {

using FileTimeStamp = uint64_t;

class FileUtilInterface {
 public:
  virtual ~FileUtilInterface() = default;

  virtual nbase::status CreateDirectory(nbase::string_view path) const = 0;
  virtual nbase::status RemoveDirectory(nbase::string_view dirname) const = 0;
  virtual nbase::status Unlink(nbase::string_view filename) const = 0;
  virtual nbase::status FileExists(nbase::string_view filename) const = 0;
  virtual nbase::status DirectoryExists(nbase::string_view dirname) const = 0;
  virtual nbase::status CopyFile(nbase::string_view from,
                                nbase::string_view to) const = 0;
  virtual nbase::status_or<bool> IsEqualFile(
      nbase::string_view filename1, nbase::string_view filename2) const = 0;
  virtual nbase::status_or<bool> IsEquivalent(
      nbase::string_view filename1, nbase::string_view filename2) const = 0;
  virtual nbase::status AtomicRename(nbase::string_view from,
                                    nbase::string_view to) const = 0;
  virtual nbase::status CreateHardLink(nbase::string_view from,
                                      nbase::string_view to) = 0;
  virtual nbase::status_or<FileTimeStamp> GetModificationTime(
      nbase::string_view filename) const = 0;
  virtual nbase::status_or<std::string> ReadSymlink(
      nbase::string_view filename) const = 0;

 protected:
  FileUtilInterface() = default;
};

class FileUtil {
 public:
  FileUtil() = delete;
  ~FileUtil() = delete;

  // Creates a directory. Does not create directories in the way to the path.
  // If the directory already exists:
  // - On Windows: returns an error status.
  // - Others: returns OkStatus and does nothing.
  //
  // The above platform dependent behavior is a temporary solution to avoid
  // freeze of the host application.
  // https://github.com/google/mozc/issues/1076
  static nbase::status CreateDirectory(nbase::string_view path);

  // Removes an empty directory.
  static nbase::status RemoveDirectory(nbase::string_view dirname);
  static nbase::status RemoveDirectoryIfExists(nbase::string_view dirname);

  // Removes a file. The second version returns OK when `filename` doesn't
  // exist. The third version logs error message on failure (i.e., it ignores
  // any error and is not recommended).
  static nbase::status Unlink(nbase::string_view filename);
  static nbase::status UnlinkIfExists(nbase::string_view filename);
  static void UnlinkOrLogError(nbase::string_view filename);

  // Returns true if a file or a directory with the name exists.
  static nbase::status FileExists(nbase::string_view filename);

  // Returns true if the directory exists.
  static nbase::status DirectoryExists(nbase::string_view dirname);

  // Adds file attributes to the file to hide it.
  // FILE_ATTRIBUTE_NORMAL will be removed.
  // On non-Windows platforms, this is a placeholder stub and always returns
  // true.
  static bool HideFile(nbase::string_view filename);

#ifdef _WIN32
  static bool HideFileWithExtraAttributes(nbase::string_view filename,
                                          DWORD extra_attributes);
#endif  // _WIN32

  // Copies a file to another file, using mmap internally.
  // The destination file will be overwritten if exists.
  // Returns true if the file is copied successfully.
  static nbase::status CopyFile(nbase::string_view from, nbase::string_view to);

  // Compares the contents of two given files. Ignores the difference between
  // their path strings.
  // Returns true if both files have same contents.
  static nbase::status_or<bool> IsEqualFile(nbase::string_view filename1,
                                          nbase::string_view filename2);

  // Compares the two filenames point to the same file. Symbolic/hard links are
  // considered. This is a wrapper of std::filesystem::equivalent.
  // IsEqualFile reads the contents of the files, but IsEquivalent does not.
  // Returns an error, if either of files doesn't exist.
  static nbase::status_or<bool> IsEquivalent(nbase::string_view filename1,
                                           nbase::string_view filename2);

  // Moves/Renames a file atomically.
  // Returns OK if the file is renamed successfully.
  static nbase::status AtomicRename(nbase::string_view from,
                                   nbase::string_view to);

  // Creates a hard link. This returns false if the filesystem does not support
  // hard link or the target file already exists.
  // This is a wrapper of std::filesystem::create_hard_link.
  static nbase::status CreateHardLink(nbase::string_view from,
                                     nbase::string_view to);

  // Joins the give path components using the OS-specific path delimiter.
  static std::string JoinPath(nbase::span<const nbase::string_view> components);

  // Joins the given two path components using the OS-specific path delimiter.
  static std::string JoinPath(const nbase::string_view path1,
                              const nbase::string_view path2) {
    // 波括弧の並びは span<const string_view> へそのまま渡せる（nbase の span が受ける）。
    return JoinPath({path1, path2});
  }

  static std::string Basename(nbase::string_view filename);
  static std::string Dirname(nbase::string_view filename);

  // Returns the normalized path by replacing '/' with '\\' on Windows.
  // Does nothing on other platforms.
  static std::string NormalizeDirectorySeparator(nbase::string_view path);

  // Returns the modification time in `modified_at`.
  // Returns false if something went wrong.
  static nbase::status_or<FileTimeStamp> GetModificationTime(
      nbase::string_view filename);

  // Returns the file path resolved from the given symbolic link.
  // This is a wrapper of std::filesystem::read_symlink.
  static nbase::status_or<std::string> ReadSymlink(nbase::string_view filename);

  // Reads the contents of the file `filename` and returns it.
  static nbase::status_or<std::string> GetContents(
      nbase::string_view filename,
      std::ios_base::openmode mode = std::ios::binary);

  // Writes the data provided in `content` to the file `filename`, overwriting
  // any existing content.
  static nbase::status SetContents(
      nbase::string_view filename, nbase::string_view content,
      std::ios_base::openmode mode = std::ios::binary);

  // Sets a mock for unittest.
  static void SetMockForUnitTest(FileUtilInterface* mock);
};

// RAII wrapper for a file. Unlinks the file when this instance goes out of
// scope.
class FileUnlinker final {
 public:
  explicit FileUnlinker(nbase::string_view filename) : filename_(filename) {}

  FileUnlinker(const FileUnlinker&) = delete;
  FileUnlinker& operator=(const FileUnlinker&) = delete;

  ~FileUnlinker() { FileUtil::UnlinkOrLogError(filename_); }

 private:
  std::string filename_;
};

}  // namespace mozc

#endif  // MOZC_BASE_FILE_UTIL_H_
