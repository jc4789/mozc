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

#include "base/config_file_stream.h"

#include <cstring>
#include <ios>
#include <istream>
#include <iterator>
#include <memory>
#include <sstream>
#include <string>
#include <utility>

#include "nbase/container.h"
#include "nbase/container.h"
#include "nbase/log.h"
#include "nbase/log.h"
#include "nbase/status.h"
#include "nbase/string.h"
#include "nbase/string.h"
#include "nbase/string.h"
#include "base/file_stream.h"
#include "base/file_util.h"
#include "base/port.h"
#include "base/system_util.h"

#ifdef _WIN32
#include "base/win32/wide_char.h"
#include "base/win32/win_sandbox.h"
#endif  // _WIN32

namespace mozc {
namespace {

constexpr nbase::string_view kSystemPrefix = "system://";
constexpr nbase::string_view kUserPrefix = "user://";
constexpr nbase::string_view kFilePrefix = "file://";
constexpr nbase::string_view kMemoryPrefix = "memory://";

struct FileData {
  nbase::string_view name;
  nbase::string_view data;
};

#include "base/config_file_stream_data.inc"

class OnMemoryFileMap {
 public:
  const std::string& get(const nbase::string_view key) const {
    auto it = map_.find(key);
    if (it != map_.end()) {
      return it->second;
    }
    return empty_string_;
  }

  void set(nbase::string_view key, nbase::string_view value) {
    // std::unordered_map の operator[] は、鍵の型が違う呼び方（string_view で string の表を引く）
    // を受けない（C++23 でも find だけが透ける）。ここは鍵を作ってから入れる。
    map_[std::string(key)] = std::string(value);
  }

  void clear() { map_.clear(); }

 private:
  nbase::flat_hash_map<std::string, std::string> map_;
  const std::string empty_string_;
};

OnMemoryFileMap* GetOnMemoryFileMap() {
  static nbase::no_destructor<OnMemoryFileMap> map;
  return map.get();
}

}  // namespace

std::unique_ptr<std::istream> ConfigFileStream::Open(
    nbase::string_view filename, std::ios_base::openmode mode) {
  // system://foo.bar.txt
  if (filename.starts_with(kSystemPrefix)) {
    nbase::string_view new_filename = nbase::strip_prefix(filename, kSystemPrefix);
    for (size_t i = 0; i < std::size(kFileData); ++i) {
      if (new_filename == kFileData[i].name) {
        auto ifs = std::make_unique<std::istringstream>(
            std::string(kFileData[i].data), mode);
        CHECK(ifs);
        if (ifs->good()) {
          return ifs;
        }
        return nullptr;
      }
    }
    // user://foo.bar.txt
  } else if (filename.starts_with(kUserPrefix)) {
    const std::string new_filename =
        FileUtil::JoinPath(SystemUtil::GetUserProfileDirectory(),
                           nbase::strip_prefix(filename, kUserPrefix));
    auto ifs = std::make_unique<InputFileStream>(new_filename, mode);
    CHECK(ifs);
    if (ifs->good()) {
      return ifs;
    }
    return nullptr;
    // file:///foo.map
  } else if (filename.starts_with(kFilePrefix)) {
    nbase::string_view new_filename = nbase::strip_prefix(filename, kFilePrefix);
    auto ifs =
        std::make_unique<InputFileStream>(std::string(new_filename), mode);
    CHECK(ifs);
    if (ifs->good()) {
      return ifs;
    }
    return nullptr;
  } else if (filename.starts_with(kMemoryPrefix)) {
    auto ifs = std::make_unique<std::istringstream>(
        GetOnMemoryFileMap()->get(filename), mode);
    CHECK(ifs);
    if (ifs->good()) {
      return ifs;
    }
    return nullptr;
  } else {
    LOG(WARNING) << filename << " has no prefix. open from localfile";
    auto ifs = std::make_unique<InputFileStream>(filename, mode);
    CHECK(ifs);
    if (ifs->good()) {
      return ifs;
    }
    return nullptr;
  }

  return nullptr;
}

bool ConfigFileStream::AtomicUpdate(nbase::string_view filename,
                                    nbase::string_view new_binary_contens) {
  if (filename.starts_with(kMemoryPrefix)) {
    GetOnMemoryFileMap()->set(filename, new_binary_contens);
    return true;
  } else if (filename.starts_with(kSystemPrefix)) {
    LOG(ERROR) << "Cannot update system:// files.";
    return false;
  }
  // We should save the new config first,
  // as we may rewrite the original config according to platform.
  // The original config should be platform independent.
  const std::string real_filename = GetFileName(filename);
  if (real_filename.empty()) {
    return false;
  }

  const std::string tmp_filename = nbase::str_cat(real_filename, ".tmp");
  if (nbase::status s = FileUtil::SetContents(tmp_filename, new_binary_contens);
      !s.ok()) {
    LOG(ERROR) << "Cannot write the contents to " << tmp_filename << ": " << s;
    return false;
  }

  if (nbase::status s = FileUtil::AtomicRename(tmp_filename, real_filename);
      !s.ok()) {
    LOG(ERROR) << "AtomicRename failed: " << s << "; from: " << tmp_filename
               << ", to: " << real_filename;
    return false;
  }

  if constexpr (port::IsWindows()) {
    // If file name doesn't end with ".db", the file
    // is more likely a temporary file.
    if (!real_filename.ends_with(".db")) {
      // TODO(yukawa): Provide a way to
      // integrate ::SetFileAttributesTransacted with
      // AtomicRename.
      if (!FileUtil::HideFile(real_filename)) {
        LOG(ERROR) << "Cannot make hidden: " << real_filename;
      }
    }
  }
  return true;
}

std::string ConfigFileStream::GetFileName(nbase::string_view filename) {
  if (filename.starts_with(kSystemPrefix) ||
      filename.starts_with(kMemoryPrefix)) {
    return "";
  } else if (filename.starts_with(kUserPrefix)) {
    return FileUtil::JoinPath(SystemUtil::GetUserProfileDirectory(),
                              nbase::strip_prefix(filename, kUserPrefix));
  } else if (filename.starts_with(kFilePrefix)) {
    return std::string(nbase::strip_prefix(filename, kUserPrefix));
  } else {
    LOG(WARNING) << filename << " has no prefix. open from localfile";
    return std::string(filename);
  }
  return "";
}

void ConfigFileStream::ClearOnMemoryFiles() { GetOnMemoryFileMap()->clear(); }

// Check the file permission of "config1.db" if exists to ensure that
// "ALL APPLICATION PACKAGES" have read access to it.
void ConfigFileStream::FixupFilePermissionForWindows(
    nbase::string_view filename) {
#if defined(_WIN32)
  const std::string path = ConfigFileStream::GetFileName(filename);
  if (path.empty()) {
    return;
  }
  const nbase::status status = FileUtil::FileExists(path);
  if (status.ok()) {
    WinSandbox::EnsureAllApplicationPackagesPermisssion(
        win32::Utf8ToWide(path),
        WinSandbox::AppContainerVisibilityType::kConfigFile);
  }
#endif  // _WIN32
}

}  // namespace mozc
