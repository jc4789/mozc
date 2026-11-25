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

#include "client/user_dictionary/user_dictionary_storage.h"

#include <cstddef>
#include <cstdint>
#include <ios>
#include <memory>
#include <ostream>
#include <string>
#include <utility>

#include "nbase/log.h"
#include "nbase/log.h"
#include "nbase/random.h"
#include "nbase/status.h"
#include "nbase/string.h"
#include "nbase/string.h"
#include "nbase/string.h"
#include "base/file_stream.h"
#include "base/file_util.h"
#include "base/process_mutex.h"


#include "dictionary/user_dictionary_util.h"
#include "dictionary/user_pos.h"
#include "nproto/wire.h"
#include "protocol/user_dictionary_storage.nproto.h"

namespace mozc {
namespace {

// 512MByte
// We expand the limit of serialized message from 64MB(default) to 512MB
constexpr size_t kDefaultTotalBytesLimit = 512 << 20;

// If the last file size exceeds kDefaultWarningTotalBytesLimit,
// we show a warning dialog saying that "All words will not be
// saved correctly. Please make the dictionary size smaller"
constexpr size_t kDefaultWarningTotalBytesLimit = 256 << 20;

// The limits of dictionary/entry size.
constexpr size_t kMaxDictionarySize = 100;
constexpr size_t kMaxEntrySize = 1000000;

}  // namespace

using user_dictionary::ExtendedErrorCode;

// static
std::string UserDictionaryStorage::GetDefaultUserDictionaryFileName() {
  return user_dictionary::GetUserDictionaryFileName();
}

UserDictionaryStorage::UserDictionaryStorage()
    : UserDictionaryStorage::UserDictionaryStorage(
          UserDictionaryStorage::GetDefaultUserDictionaryFileName()) {}

UserDictionaryStorage::UserDictionaryStorage(std::string filename)
    : filename_(std::move(filename)),
      process_mutex_(
          std::make_unique<ProcessMutex>(FileUtil::Basename(filename_))) {}

UserDictionaryStorage::~UserDictionaryStorage() { UnLock(); }

// static
size_t UserDictionaryStorage::max_dictionary_size() {
  return kMaxDictionarySize;
}

// static
size_t UserDictionaryStorage::max_entry_size() { return kMaxEntrySize; }

nbase::string_view UserDictionaryStorage::filename() const { return filename_; }

nbase::status UserDictionaryStorage::Exists() const {
  return FileUtil::FileExists(filename_);
}

nbase::status UserDictionaryStorage::LoadInternal() {
  InputFileStream ifs(filename_, std::ios::binary);

  if (!ifs) {
    nbase::status s = Exists();
    if (s.ok()) {
      return nbase::unknown_error(nbase::str_cat(
          filename_, " exists but cannot open it: ", s.ToString()));
    }
    return s;  // kNotFound error.
  }

  // 上流は IstreamInputStream と CodedInputStream（本物の protobuf）で流しながら読んでいた。
  // Nocturne の nproto の CodedInputStream は**メモリーの上の範囲**を読む物なので、
  // 先ずファイルを全部読んでから、その範囲を読む。
  //
  // 上流にあった「64MB から 512MB へ上限を広げる」という回避は要らない：nproto の
  // CodedInputStream は渡された範囲をそのまま読み切るだけで、途中で上限に当たらない。
  // 但し、読む前に大きさを見て、法外な物は受け取らない（下の検査）。
  nbase::status_or<std::string> read = FileUtil::GetContents(filename_);
  if (!read.ok()) {
    return std::move(read).status();
  }
  const std::string& content = *read;
  if (content.size() > kDefaultTotalBytesLimit) {
    return nbase::data_loss_error(nbase::str_cat(
        "Dictionary file is too large: ", content.size(), " bytes"));
  }
  nproto::CodedInputStream decoder(content);
  decoder.SetTotalBytesLimit(kDefaultTotalBytesLimit);
  if (!proto_.MergeFromCodedStream(&decoder) ||
      !decoder.ConsumedEntireMessage()) {
    return nbase::data_loss_error(
        "ParseFromCodedStream failed. File seems broken");
  }

  return nbase::ok_status();
}

nbase::status UserDictionaryStorage::Load() {
  nbase::status status = LoadInternal();

  // Check dictionary id here. if id is 0, assign random ID.
  for (int i = 0; i < proto_.dictionaries_size(); ++i) {
    const UserDictionary& dict = proto_.dictionaries(i);
    if (dict.id() == 0) {
      proto_.mutable_dictionaries(i)->set_id(CreateNewDictionaryId());
    }
  }

  return status;
}

nbase::status UserDictionaryStorage::Save() const {
  if (!process_mutex_->locked()) {
    return nbase::failed_precondition_error(
        "Must be locked before saving the dictionary (SYNC_FAILURE)");
  }

  const std::string tmp_filename = nbase::str_cat(filename_, ".tmp");
  std::string size_error_msg;
  bool too_big_file_bytes = false;
  {
    OutputFileStream ofs(tmp_filename,
                         std::ios::out | std::ios::binary | std::ios::trunc);
    if (!ofs) {
      return nbase::permission_denied_error(nbase::str_format(
          "Cannot open %s for write (SYNC_FAILURE)", tmp_filename));
    }

    // nproto は ostream へ直接書く口を持たない（SerializeToString だけ）。
    // 一度文字列にしてから書く。辞書は数 MB なので、この写しは許す。
    std::string serialized;
    if (!proto_.SerializeToString(&serialized)) {
      return nbase::permission_denied_error(nbase::str_format(
          "SerializeToOstream failed (SYNC_FAILURE); path = %s", tmp_filename));
    }
    ofs.write(serialized.data(), static_cast<std::streamsize>(serialized.size()));
    if (!ofs) {
      return nbase::permission_denied_error(nbase::str_format(
          "SerializeToOstream failed (SYNC_FAILURE); path = %s", tmp_filename));
    }

    const size_t file_size = ofs.tellp();

    ofs.close();
    if (ofs.fail()) {
      return nbase::permission_denied_error(
          nbase::str_format("Failed to close %s (SYNC_FAILURE)", tmp_filename));
    }

    if (file_size >= kDefaultWarningTotalBytesLimit) {
      size_error_msg = nbase::str_format(
          "The file size exceeds the limit: size = %d, limit = %d", file_size,
          kDefaultWarningTotalBytesLimit);
      // Perform "AtomicRename" even if the size exceeded.
      too_big_file_bytes = true;
    }
  }

  if (nbase::status s = FileUtil::AtomicRename(tmp_filename, filename_);
      !s.ok()) {
    std::string msg =
        nbase::str_format("%s; Atomic rename from %s to %s failed (SYNC_FAILURE)",
                        s.message(), tmp_filename, filename_);
    if (too_big_file_bytes) {
      nbase::str_append(&msg, "; ", size_error_msg);
    }
    return nbase::permission_denied_error(msg);
  }

  if (too_big_file_bytes) {
    return nbase::resource_exhausted_error(nbase::str_format(
        "Save was successful with error (TOO_BIG_FILE_BYTES): %s",
        size_error_msg));
  }

  return nbase::ok_status();
}

bool UserDictionaryStorage::Lock() {
  const bool locked = process_mutex_->Lock();
  LOG_IF(ERROR, !locked) << "Lock() failed";
  return locked;
}

bool UserDictionaryStorage::UnLock() { return process_mutex_->UnLock(); }

nbase::status UserDictionaryStorage::ExportDictionary(
    uint64_t dictionary_id, nbase::string_view filename) const {
  const int index = GetUserDictionaryIndex(dictionary_id);
  if (index < 0) {
    return ToStatus(ExtendedErrorCode::UNKNOWN_DICTIONARY_ID);
  }

  OutputFileStream ofs(filename);
  if (!ofs) {
    return nbase::permission_denied_error(
        nbase::str_cat("Cannot open export file: ", filename));
  }

  const UserDictionary& dic = proto_.dictionaries(index);
  for (size_t i = 0; i < dic.entries_size(); ++i) {
    const UserDictionaryEntry& entry = dic.entries(i);
    ofs << entry.key() << "\t" << entry.value() << "\t"
        << dictionary::UserPos::GetStringPosType(entry.pos()) << "\t"
        << entry.comment() << std::endl;
  }

  return nbase::ok_status();
}

bool UserDictionaryStorage::IsStorageFull() const {
  return proto_.dictionaries_size() >= max_dictionary_size();
}

// static
bool UserDictionaryStorage::IsDictionaryFull(
    const user_dictionary::UserDictionary& dictionary) {
  return dictionary.entries_size() >= max_entry_size();
}

int UserDictionaryStorage::GetUserDictionaryIndex(
    uint64_t dictionary_id) const {
  for (int i = 0; i < proto_.dictionaries_size(); ++i) {
    if (proto_.dictionaries(i).id() == dictionary_id) {
      return i;
    }
  }

  return -1;
}

nbase::status_or<uint64_t> UserDictionaryStorage::GetUserDictionaryId(
    nbase::string_view dictionary_name) const {
  for (size_t i = 0; i < proto_.dictionaries_size(); ++i) {
    if (dictionary_name == proto_.dictionaries(i).name()) {
      return proto_.dictionaries(i).id();
    }
  }

  return nbase::not_found_error(
      nbase::str_cat("Dictionary id is not found for ", dictionary_name));
}

user_dictionary::UserDictionary* UserDictionaryStorage::GetUserDictionary(
    uint64_t dictionary_id) {
  const int index = GetUserDictionaryIndex(dictionary_id);
  return index < 0 ? nullptr : proto_.mutable_dictionaries(index);
}

nbase::status UserDictionaryStorage::IsValidDictionaryName(
    nbase::string_view dictionary_name) const {
  if (nbase::status status =
          user_dictionary::ValidateDictionaryName(dictionary_name);
      !status.ok()) {
    return status;
  }

  for (int i = 0; i < proto_.dictionaries_size(); ++i) {
    if (proto_.dictionaries(i).name() == dictionary_name) {
      LOG(ERROR) << "duplicated dictionary name";
      return ToStatus(ExtendedErrorCode::DICTIONARY_NAME_DUPLICATED);
    }
  }

  return nbase::ok_status();
}

uint64_t UserDictionaryStorage::CreateNewDictionaryId() const {
  static constexpr uint64_t kInvalidDictionaryId = 0;
  nbase::bit_gen gen;

  uint64_t id = kInvalidDictionaryId;
  while (id == kInvalidDictionaryId) {
    id = nbase::uniform<uint64_t>(gen);

    // Duplication check.
    for (int i = 0; i < proto_.dictionaries_size(); ++i) {
      if (proto_.dictionaries(i).id() == id) {
        // Duplicated id is found. So invalidate it to retry the generating.
        id = kInvalidDictionaryId;
        break;
      }
    }
  }

  return id;
}

nbase::status_or<uint64_t> UserDictionaryStorage::CreateDictionary(
    nbase::string_view dictionary_name) {
  if (nbase::status status = IsValidDictionaryName(dictionary_name);
      !status.ok()) {
    LOG(ERROR) << "Invalid dictionary name is passed";
    return status;
  }

  if (IsStorageFull()) {
    LOG(ERROR) << "too many dictionaries";
    return ToStatus(ExtendedErrorCode::DICTIONARY_SIZE_LIMIT_EXCEEDED);
  }

  UserDictionary* dictionary = proto_.add_dictionaries();
  if (!dictionary) {
    LOG(ERROR) << "add_dictionaries failed.";
    return ToStatus(ExtendedErrorCode::UNKNOWN_ERROR);
  }

  const uint64_t new_dictionary_id = CreateNewDictionaryId();
  dictionary->set_id(new_dictionary_id);
  // nproto の set_ は std::string を受ける（string_view からは成れない）。
  dictionary->set_name(std::string(dictionary_name));

  return new_dictionary_id;
}

nbase::status UserDictionaryStorage::RenameDictionary(
    uint64_t dictionary_id, nbase::string_view dictionary_name) {
  UserDictionary* dictionary = GetUserDictionary(dictionary_id);
  if (!dictionary) {
    return ToStatus(ExtendedErrorCode::UNKNOWN_DICTIONARY_ID);
  }

  if (dictionary->name() == dictionary_name) {
    return nbase::ok_status();
  }

  if (nbase::status status = IsValidDictionaryName(dictionary_name);
      !status.ok()) {
    LOG(ERROR) << "Invalid dictionary name is passed";
    return status;
  }

  // nproto の set_ は std::string を受ける（string_view からは成れない）。
  dictionary->set_name(std::string(dictionary_name));

  return nbase::ok_status();
}

nbase::status UserDictionaryStorage::DeleteDictionary(uint64_t dictionary_id) {
  const int index = GetUserDictionaryIndex(dictionary_id);
  if (index < 0) {
    return ToStatus(ExtendedErrorCode::UNKNOWN_DICTIONARY_ID);
  }

  proto_.mutable_dictionaries()->DeleteSubrange(index, 1);

  return nbase::ok_status();
}

}  // namespace mozc
