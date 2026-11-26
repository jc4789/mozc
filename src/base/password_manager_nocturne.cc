// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// PasswordManager の Nocturne の実装。
//
// 上流の PasswordManager は、利用者のデータ（履歴・利用者辞書・文字種の履歴）を
// 暗号化して置くための 32 バイトの鍵を持つ。鍵の置き方は platform ごと：
//   Linux・wasm  32 バイトを平文の文書に置き、chmod 0600 で他の利用者から隠す
//   Windows      DPAPI（利用者のログオンの秘密で暗号化）で置く
//   macOS        Keychain に置く
//
// Nocturne でこの口を実装する時に、まず何が使えるかを見た：
//
//   1. **利用者のフォルダーは身元が持ち、ほかの利用者は読めない**（n_user_folder。
//      accounts が決め、カーネルが守る）。上流の 0600 に当たる物はこれで足りる。
//   2. **利用者に属する秘密を守る所（TPM の封印、ログオンの秘密、鍵の束）は
//      まだ無い。** だから DPAPI と Keychain に当たる物は無い。
//   3. 文書に「隠す」「読取り専用」の印は無い（許可は capability が決める）。
//
// だからこの実装は (1) を使う：鍵を利用者の PRIVATE な AppData の下に 32 バイトの
// 文書として置く。**これは上流の Linux と同じ強さで、同じ限界を持つ**：その利用者
// として走るプログラムは鍵を読める。DPAPI や Keychain の強さは無い。
//
// **暗号化した格納（EncryptedStringStorage）が、この鍵で守る物**：保存する履歴と
// 文字種の履歴。鍵が同じ利用者の文書に在るので、利用者のフォルダーを守る所
// （カーネルの capability と身元）が守りの本体である。この段ではその上に TPM の
// 封印を足さない（足すのは、TPM の封印の口をカーネルに作った後の仕事）。
// ports/mozc/README.md の「まだ無いもの」に書いた。

#include "base/password_manager.h"

#include <string>

#include "nbase/log.h"
#include "nbase/status.h"
#include "nbase/string.h"
#include "nbase/sync.h"
#include "base/file_util.h"
#include "base/random.h"
#include "base/system_util.h"

#include "nocturne.h"

namespace mozc {
namespace {

// 鍵の文書の名前。上流の Linux と同じ（Nocturne に点で始まる隠し文書は無いが、
// 名前は変えても意味が変わらないので、上流と同じ名前にして読み書きの道を一つにする）。
constexpr char kPasswordFile[] = ".encrypt_key.db";

// 鍵のバイト数（上流と同じ 32）。
constexpr size_t kPasswordSize = 32;

// 鍵を置くフォルダー。<利用者>\AppData\Mozc。作られていなければ作る。
// 作れなければ利用者のフォルダーの直下（上流の Linux が $HOME に置くのと同じ形）。
std::string GetPasswordFolder() {
  char folder[260];
  const n_result made = n_app_data_folder("Mozc", folder, sizeof folder);
  if (made < 0) {
    LOG(WARNING) << "n_app_data_folder(Mozc) failed: " << n_result_text(made);
    return SystemUtil::GetUserProfileDirectory();
  }
  return folder;
}

std::string GetFileName() { return FileUtil::JoinPath(GetPasswordFolder(), kPasswordFile); }

std::string CreateRandomPassword() {
  mozc::Random random;
  return random.ByteString(kPasswordSize);
}

bool SavePassword(const std::string &password) {
  const std::string filename = GetFileName();
  const nbase::status s = FileUtil::SetContents(filename, password);
  if (!s.ok()) {
    LOG(ERROR) << "Cannot save password: " << s;
    return false;
  }
  return true;
}

bool LoadPassword(std::string *password) {
  const std::string filename = GetFileName();
  nbase::status_or<std::string> content = FileUtil::GetContents(filename);
  if (!content.ok()) {
    LOG(ERROR) << "cannot open: " << filename << ": " << content.status();
    return false;
  }
  // 上流の 4096 バイトの上限（DPAPI で膨らんだ文書を読まないため）を残す。
  if (content->empty() || content->size() > 4096) {
    LOG(ERROR) << "Invalid password file: " << filename;
    return false;
  }
  *password = *std::move(content);
  return true;
}

bool RemovePasswordFile() {
  const std::string filename = GetFileName();
  const nbase::status s = FileUtil::UnlinkIfExists(filename);
  if (!s.ok()) {
    LOG(ERROR) << "Cannot unlink " << filename << ": " << s;
    return false;
  }
  return true;
}

// 上流の PlainPasswordManager（Linux・wasm の道）と同じ意味。
class PlainPasswordManager {
 public:
  static bool SetPassword(const std::string &password) {
    if (password.size() != kPasswordSize) {
      LOG(ERROR) << "Invalid password given";
      return false;
    }
    if (!SavePassword(password)) {
      LOG(ERROR) << "SavePassword failed";
      return false;
    }
    return true;
  }

  static bool GetPassword(std::string *password) {
    if (password == nullptr) {
      LOG(ERROR) << "password is nullptr";
      return false;
    }
    password->clear();
    if (!LoadPassword(password)) {
      LOG(ERROR) << "LoadPassword failed";
      return false;
    }
    if (password->size() != kPasswordSize) {
      LOG(ERROR) << "Password size is invalid";
      return false;
    }
    return true;
  }

  static bool RemovePassword() { return RemovePasswordFile(); }
};

using DefaultPasswordManager = PlainPasswordManager;

constinit nbase::mutex g_mutex(nbase::k_const_init);

class PasswordManagerImpl {
 public:
  PasswordManagerImpl() = delete;
  ~PasswordManagerImpl() = delete;

  static bool InitPassword() {
    nbase::mutex_lock l(g_mutex);
    return InitPasswordUnlocked();
  }

  static bool GetPassword(std::string *password) {
    nbase::mutex_lock l(g_mutex);
    if (DefaultPasswordManager::GetPassword(password)) {
      return true;
    }
    LOG(WARNING) << "Cannot get password. call InitPassword";
    if (!InitPasswordUnlocked()) {
      LOG(ERROR) << "InitPassword failed";
      return false;
    }
    if (!DefaultPasswordManager::GetPassword(password)) {
      LOG(ERROR) << "Cannot get password.";
      return false;
    }
    return true;
  }

  static bool RemovePassword() {
    nbase::mutex_lock l(g_mutex);
    return DefaultPasswordManager::RemovePassword();
  }

 private:
  static bool InitPasswordUnlocked() {
    std::string password;
    if (DefaultPasswordManager::GetPassword(&password)) {
      return true;
    }
    password = CreateRandomPassword();
    return DefaultPasswordManager::SetPassword(password);
  }
};

}  // namespace

bool PasswordManager::InitPassword() { return PasswordManagerImpl::InitPassword(); }

bool PasswordManager::GetPassword(std::string *password) {
  return PasswordManagerImpl::GetPassword(password);
}

bool PasswordManager::RemovePassword() {
  return PasswordManagerImpl::RemovePassword();
}

}  // namespace mozc