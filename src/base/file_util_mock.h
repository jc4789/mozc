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

#ifndef MOZC_BASE_FILE_UTIL_MOCK_H_
#define MOZC_BASE_FILE_UTIL_MOCK_H_

#include <string>

#include "nbase/container.h"
#include "nbase/status.h"
#include "nbase/status.h"
#include "nbase/string.h"
#include "nbase/string.h"
#include "base/file_util.h"

namespace mozc {
class FileUtilMock : public FileUtilInterface {
 public:
  FileUtilMock() { FileUtil::SetMockForUnitTest(this); }
  ~FileUtilMock() override { FileUtil::SetMockForUnitTest(nullptr); }

  // This is not an override function.
  void CreateFile(nbase::string_view path) {
    files_[path] = base_id_;
    base_id_ += 100'000;
  }

  nbase::status CreateDirectory(nbase::string_view path) const override {
    if (FileExists(path).ok()) {
      return nbase::already_exists_error(path);
    }
    dirs_[path] = true;
    return nbase::ok_status();
  }

  nbase::status RemoveDirectory(nbase::string_view dirname) const override {
    if (FileExists(dirname).ok()) {
      return nbase::not_found_error(dirname);
    }
    dirs_[dirname] = false;
    return nbase::ok_status();
  }

  nbase::status Unlink(nbase::string_view filename) const override {
    if (DirectoryExists(filename).ok()) {
      return nbase::failed_precondition_error(
          nbase::str_format("%s is a directory", filename));
    }
    files_[filename] = 0;
    return nbase::ok_status();
  }

  nbase::status FileExists(nbase::string_view filename) const override {
    const auto it = files_.find(filename);
    return it != files_.end() && it->second > 0 ? nbase::ok_status()
                                                : nbase::not_found_error(filename);
  }

  nbase::status DirectoryExists(nbase::string_view dirname) const override {
    auto it = dirs_.find(dirname);
    return it != dirs_.end() && it->second ? nbase::ok_status()
                                           : nbase::not_found_error(dirname);
  }

  nbase::status FileOrDirectoryExists(nbase::string_view path) const {
    return FileExists(path).ok() || DirectoryExists(path).ok()
               ? nbase::ok_status()
               : nbase::not_found_error(path);
  }

  nbase::status CopyFile(nbase::string_view from,
                        nbase::string_view to) const override {
    if (!FileExists(from).ok()) {
      return nbase::not_found_error(from);
    }
    files_[to] = files_[from];
    return nbase::ok_status();
  }

  nbase::status_or<bool> IsEqualFile(nbase::string_view filename1,
                                   nbase::string_view filename2) const override {
    if (nbase::status s = FileExists(filename1); !s.ok()) {
      return s;
    }
    if (nbase::status s = FileExists(filename2); !s.ok()) {
      return s;
    }
    return files_[filename1] == files_[filename2];
  }

  nbase::status_or<bool> IsEquivalent(
      nbase::string_view filename1, nbase::string_view filename2) const override {
    const std::string canonical1 = At(canonical_paths_, filename1, filename1);
    const std::string canonical2 = At(canonical_paths_, filename2, filename2);
    // If either of files does not exist, an error is returned.
    if (FileExists(canonical1).ok() != FileExists(canonical2).ok()) {
      return nbase::unknown_error("No such file or directory");
    }
    return canonical1 == canonical2;
  }

  nbase::status AtomicRename(nbase::string_view from,
                            nbase::string_view to) const override {
    if (FileExists(from).ok()) {
      files_[to] = files_[from];
      files_[from] = 0;
      return nbase::ok_status();
    }
    if (DirectoryExists(from).ok()) {
      dirs_[to] = dirs_[from];
      dirs_[from] = false;
      return nbase::ok_status();
    }
    return nbase::not_found_error(nbase::str_format("%s doesn't exist", from));
  }

  nbase::status CreateHardLink(nbase::string_view from,
                              nbase::string_view to) override {
    // Error if `from` doesn't exist.
    if (nbase::status s = FileOrDirectoryExists(from); !s.ok()) {
      return s;
    }
    // Error if `to` already exists.
    if (nbase::status s = FileOrDirectoryExists(to); s.ok()) {
      return nbase::already_exists_error(to);
    }
    canonical_paths_[to] = std::string(from);
    if (FileExists(from).ok()) {
      CreateFile(to);
      return nbase::ok_status();
    }
    return CreateDirectory(to);
  }

  nbase::status_or<FileTimeStamp> GetModificationTime(
      nbase::string_view filename) const override {
    if (nbase::status s = FileExists(filename); !s.ok()) {
      return s;
    }
    return files_[filename];
  }

  nbase::status_or<std::string> ReadSymlink(
      nbase::string_view filename) const override {
    // The mock does not support symbolic links. It returns the same filename.
    return std::string(filename);
  }

  // Use FileTimeStamp as time stamp and also file id.
  // 0 means that the file is removed.
  mutable nbase::btree_map<std::string, FileTimeStamp> files_;
  FileTimeStamp base_id_{1'000'000'000};
  mutable nbase::btree_map<std::string, bool> dirs_;
  mutable nbase::btree_map<std::string, std::string> canonical_paths_;

 private:
  template <typename T>
  T At(const nbase::btree_map<std::string, T>& map, nbase::string_view key,
       nbase::string_view fallback_value) const {
    auto it = map.find(key);
    return it == map.end() ? std::string(fallback_value) : it->second;
  }
};
}  // namespace mozc

#endif  // MOZC_BASE_FILE_UTIL_MOCK_H_
