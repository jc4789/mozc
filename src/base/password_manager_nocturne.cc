// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// PasswordManager の Nocturne の実装。利用者の履歴を暗号化する 32 バイトのキーを、アプリのデータのフォルダー
// （SystemUtil::GetUserProfileDirectory）の文書に置く。そのフォルダーはほかの利用者から読めない（身元で守られる）。
// 同じ利用者として走るプログラムはキーを読めるので、守りの強さは利用者のフォルダーの守りと同じである。

#include "base/password_manager.h"

#include <string>
#include <utility>

#include "nbase/log.h"
#include "nbase/status.h"
#include "nbase/sync.h"
#include "base/file_util.h"
#include "base/random.h"
#include "base/system_util.h"

namespace mozc {
namespace {

constexpr char kKeyDocument[] = "encrypt_key.db";
constexpr size_t kKeyBytes = 32;

constinit nbase::mutex g_mutex(nbase::k_const_init);

std::string KeyPath() { return FileUtil::JoinPath(SystemUtil::GetUserProfileDirectory(), kKeyDocument); }

bool LoadKey(std::string* key) {
  nbase::status_or<std::string> content = FileUtil::GetContents(KeyPath());
  if (!content.ok() || content->size() != kKeyBytes) return false;
  *key = *std::move(content);
  return true;
}

bool CreateKey() {
  const std::string key = Random().ByteString(kKeyBytes);
  const nbase::status s = FileUtil::SetContents(KeyPath(), key);
  LOG_IF(ERROR, !s.ok()) << "キーを保存できない: " << s;
  return s.ok();
}

}  // namespace

bool PasswordManager::InitPassword() {
  nbase::mutex_lock l(g_mutex);
  std::string key;
  return LoadKey(&key) || CreateKey();
}

bool PasswordManager::GetPassword(std::string* password) {
  nbase::mutex_lock l(g_mutex);
  if (LoadKey(password)) return true;
  return CreateKey() && LoadKey(password);
}

bool PasswordManager::RemovePassword() {
  nbase::mutex_lock l(g_mutex);
  const nbase::status s = FileUtil::UnlinkIfExists(KeyPath());
  LOG_IF(ERROR, !s.ok()) << "キーを消せない: " << s;
  return s.ok();
}

}  // namespace mozc
