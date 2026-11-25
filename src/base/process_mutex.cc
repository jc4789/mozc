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

#include "base/process_mutex.h"

#include <cstdio>
#include <string>

#include "nbase/container.h"
#include "nbase/log.h"
#include "nbase/status.h"
#include "nbase/status.h"
#include "nbase/string.h"
#include "nbase/string.h"
#include "nbase/sync.h"
#include "base/file_util.h"
#include "base/port.h"
#include "base/strings/pfchar.h"
#include "base/system_util.h"
#include "base/vlog.h"

#ifdef _WIN32
#include <wil/resource.h>
#include <windows.h>

#include "base/win32/wide_char.h"
#include "base/win32/win_sandbox.h"
#else  // _WIN32
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "nbase/container.h"
#endif  // !_WIN32

namespace mozc {
namespace {

std::string CreateProcessMutexFileName(const nbase::string_view name) {
  nbase::string_view hidden_prefix = port::IsWindows() ? "" : ".";
  std::string basename = nbase::str_cat(hidden_prefix, name, ".lock");
  return FileUtil::JoinPath(SystemUtil::GetUserProfileDirectory(), basename);
}
}  // namespace

ProcessMutex::ProcessMutex(nbase::string_view name)
    : filename_(CreateProcessMutexFileName(name)) {}

ProcessMutex::~ProcessMutex() { UnLock(); }

bool ProcessMutex::Lock() { return LockAndWrite(""); }

bool ProcessMutex::LockAndWrite(nbase::string_view message) {
  nbase::mutex_lock l(mutex_);
  if (locked_) {
    MOZC_VLOG(1) << filename_ << " is already locked";
    return false;
  }
  locked_ = LockAndWriteInternal(message);
  return locked_;
}

// always return true at this moment.
bool ProcessMutex::UnLock() {
  nbase::mutex_lock l(mutex_);
  if (!locked_) {
    MOZC_VLOG(1) << filename_ << " is not locked";
    return true;
  }
  UnLockInternal();
  locked_ = false;
  return true;
}

#ifdef _WIN32

bool ProcessMutex::LockAndWriteInternal(const nbase::string_view message) {
  const pfstring pf_filename = to_pfstring(filename_);
  constexpr DWORD kAttribute =
      FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_TEMPORARY |
      FILE_ATTRIBUTE_NOT_CONTENT_INDEXED | FILE_FLAG_DELETE_ON_CLOSE;

  wil::unique_hlocal_security_descriptor security_descriptor =
      WinSandbox::MakeSecurityDescriptor(WinSandbox::kSharableFileForRead);
  if (!security_descriptor) {
    return false;
  }
  SECURITY_ATTRIBUTES security_attributes = {
      .nLength = sizeof(SECURITY_ATTRIBUTES),
      .lpSecurityDescriptor = security_descriptor.get(),
      .bInheritHandle = FALSE,
  };
  handle_.reset(::CreateFileW(pf_filename.c_str(), GENERIC_WRITE,
                              FILE_SHARE_READ, &security_attributes,
                              CREATE_ALWAYS, kAttribute, nullptr));

  if (!handle_.is_valid()) {
    MOZC_VLOG(1) << "already locked";
    return false;
  }

  if (!message.empty()) {
    DWORD size = 0;
    if (!::WriteFile(handle_.get(), message.data(), message.size(), &size,
                     nullptr)) {
      const int last_error = ::GetLastError();
      LOG(ERROR) << "Cannot write message: " << message
                 << ", last_error:" << last_error;
      UnLockInternal();
      return false;
    }
  }

  return true;
}

void ProcessMutex::UnLockInternal() {
  handle_.reset();
  FileUtil::UnlinkOrLogError(filename_);
}

#else   // !_WIN32

namespace {
// Special workaround for the bad treatment of fcntl.
// Basically, fcntl provides "per-process" file-locking.
// When a process has multiple fds on the same file,
// file lock is released if one fd is closed. This is not
// an expected behavior for Mozc.
//
// Linux man says
// "As well as being removed by an explicit F_UNLCK, record locks are
// automatically released when the process terminates or
// if it closes any file descriptor referring to a file on which
// locks are held.  This is bad: it means that a process can lose
// the locks on a file like /etc/passwd or /etc/mtab when
// for some reason a library function decides to open,
// read and close it."
//
// FileLockerManager a wrapper class providing per-filename
// file locking implemented upon fcntl. Multiple threads on
//  the same process share one fd for file locking.
//
// We will be able to use flock() instead of fcntl since,
// flock() provides "per-fd" file locking. However, we don't
// use it because flock() doesn't work on NFS.
class FileLockManager {
 public:
  nbase::status_or<int> Lock(const nbase::string_view filename) {
    nbase::mutex_lock l(mutex_);

    if (filename.empty()) {
      return nbase::invalid_argument_error("filename is empty");
    }

    if (fdmap_.contains(filename)) {
      MOZC_VLOG(1) << filename << " is already locked by the same process";
      return nbase::failed_precondition_error("already locked");
    }

    const pfstring pf_filename = to_pfstring(filename);
    chmod(pf_filename.c_str(), 0600);  // write temporary
    const int fd =
        ::open(pf_filename.c_str(), O_RDWR | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) {
      return nbase::errno_to_status(errno, "open() failed");
    }

    struct flock command;
    command.l_type = F_WRLCK;
    command.l_whence = SEEK_SET;
    command.l_start = 0;
    command.l_len = 0;

    const int result = ::fcntl(fd, F_SETLK, &command);
    if (result < 0) {  // failed
      ::close(fd);
      return nbase::failed_precondition_error(
          "Already locked. Another server is already running?");
    }

    fdmap_.emplace(filename, fd);
    return fd;
  }

  nbase::status UnLock(const std::string& filename) {
    nbase::mutex_lock l(mutex_);
    auto node = fdmap_.extract(filename);
    if (node.empty()) {
      return nbase::failed_precondition_error(
          nbase::str_cat(filename, " is not locked"));
    }
    ::close(node.mapped());
    FileUtil::UnlinkOrLogError(filename);
    return nbase::ok_status();
  }

  FileLockManager() = default;

  ~FileLockManager() {
    for (const auto& [filename, fd] : fdmap_) {
      ::close(fd);
    }
  }

 private:
  nbase::mutex mutex_;
  nbase::flat_hash_map<std::string, int> fdmap_;
};

FileLockManager* GetFileLockManager() {
  static nbase::no_destructor<FileLockManager> manager;
  return manager.get();
}

}  // namespace

bool ProcessMutex::LockAndWriteInternal(const nbase::string_view message) {
  nbase::status_or<int> status_or_fd = GetFileLockManager()->Lock(filename_);
  if (!status_or_fd.ok()) {
    LOG(ERROR) << status_or_fd.status();
    return false;
  }
  if (!message.empty()) {
    if (write(*status_or_fd, message.data(), message.size()) !=
        message.size()) {
      LOG(ERROR) << "Cannot write message: " << message;
      UnLockInternal();
      return false;
    }
  }

  // changed it to read only mode.
  chmod(filename_.c_str(), 0400);
  return true;
}

void ProcessMutex::UnLockInternal() {
  if (nbase::status status = GetFileLockManager()->UnLock(filename_);
      !status.ok()) {
    LOG(WARNING) << status;
  }
}
#endif  // !_WIN32
}  // namespace mozc
