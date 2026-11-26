// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// system_util.cc の代わり。上流の SystemUtil は Windows・macOS・Android・Linux の
// それぞれの口（レジストリー、LaunchServices、/proc、getpwuid）から道と版と
// 利用者の名前を引く。Nocturne にはそのどれも無いので、Nocturne の口だけで書き直す：
//
//   利用者のフォルダー  n_user_folder()（身元から accounts が引く。システムの身元には無く "C:\\"）
//   システムのフォルダー N_FOLDER_SYSTEM（C:\Nocturne\System）
//   プログラムのフォルダー このアプリが走っている .NOS のフォルダー（n_program_path）
//   版              Nocturne は版の番号を OS の口として持たない。固定の短い文を返す。
//
// **上流の 6 つの platform の code を写さない。** SystemUtil の口のうち、核が実際に
// 呼ぶ物だけを実装する（下の「実装しない口」を見よ）。

#include "base/system_util.h"

#include <string>

#include "authority_abi.h"
#include "nbase/log.h"
#include "nbase/string.h"
#include "nocturne.h"

namespace mozc {
namespace {

// このアプリの .NOS のフォルダー。n_program_path は完全な道を返す。
std::string ProgramFolder() {
  const char *program = n_program_path();
  if (program == nullptr || program[0] == '\0') {
    return N_FOLDER_SYSTEM;
  }
  const nbase::string_view path(program);
  const size_t separator = path.find_last_of("\\/");
  if (separator == nbase::string_view::npos) {
    return N_FOLDER_SYSTEM;
  }
  return std::string(path.substr(0, separator));
}

}  // namespace

std::string SystemUtil::GetUserProfileDirectory() {
  // Nocturne の利用者のフォルダーは身元から引く（accounts）。システムの身元には
  // 無く、その時は "C:\" が返る。
  const char *folder = n_user_folder();
  return folder != nullptr && folder[0] != '\0' ? std::string(folder) : "C:\\";
}

std::string SystemUtil::GetLoggingDirectory() {
  // 記録は文書ではない（Nocturne のプログラムは記録を channel で受ける）。記録を
  // 文書として置く場所が要る呼ぶ側のために、利用者のフォルダーの下の Logs を返す。
  return nbase::str_cat(GetUserProfileDirectory(), "\\Logs");
}

void SystemUtil::SetUserProfileDirectory(const std::string &path) {
  // Nocturne では利用者のフォルダーを身元が決めるので、置き換えない。
  // （上流は Android と試験がここで道を差し替える。Nocturne の利用者のフォルダーは
  //  accounts が持ち主で、プログラムが書き換える物ではない。）
  LOG_IF(WARNING, !path.empty())
      << "SetUserProfileDirectory is ignored on Nocturne: the identity decides it";
}

std::string SystemUtil::GetServerDirectory() { return ProgramFolder(); }

std::string SystemUtil::GetServerPath() {
  // Nocturne に mozc_server は無い（入力の核はこのプログラムの中で動く）。
  return nbase::str_cat(ProgramFolder(), "\\Mozc.NOS");
}

std::string SystemUtil::GetRendererPath() {
  // 組成も候補の窓もアプリが描く（common/textinput_abi.h）。描くプログラムは無い。
  return "";
}

std::string SystemUtil::GetToolPath() {
  // mozc_tool（設定の窓など）はこの移植では持たない。
  return "";
}

std::string SystemUtil::GetDocumentDirectory() {
  // 上流は .NOS の束に添える文書（かな入力の表など）をここから読む。
  // Nocturne のプログラムのフォルダーに添える文書は、この道に置く。
  return nbase::str_cat(ProgramFolder(), "\\documents");
}

std::string SystemUtil::GetUserNameAsString() {
  // 上流は getpwuid か Windows のトークンから名前を引く。Nocturne の身元は利用者の
  // **番号**を持ち、名前は accounts が持つ。ここは名前を引く口ではないので、
  // フォルダーの最後の名前を使う（システムの身元なら "C:" の "C:"）。
  const std::string folder = GetUserProfileDirectory();
  const size_t separator = folder.find_last_of("\\/");
  if (separator == std::string::npos ||
      separator + 1 >= folder.size()) {
    return "";
  }
  return folder.substr(separator + 1);
}

std::string SystemUtil::GetUserSidAsString() {
  // Nocturne に SID は無い。身元の利用者の番号を文にする（上流の Linux も名前で代える）。
  struct n_identity identity;
  if (n_identity_self(&identity) < 0 || identity.user == 0) {
    return GetUserNameAsString();
  }
  return nbase::str_cat("u", identity.user);
}

std::string SystemUtil::GetDesktopNameAsString() {
  // 上流は DISPLAY か Windows の窓の station の名を返す。Nocturne の窓は
  // アプリと合成器の間の channel で、名は無い。
  return "";
}

std::string SystemUtil::GetOSVersionString() {
  // Nocturne は版の番号を OS の口として持たない。設定の config（platform）に
  // 残す文として、名だけを返す。
  return "Nocturne";
}

void SystemUtil::DisableIME() {
  // Windows の ImmDisableTextFrameService に当たる物は Nocturne に無い。入力方式は
  // 利用者の設定（input.method）が選び、プログラムは IME を持たない。
}

uint32_t SystemUtil::GetProcessId() {
  const n_result id = n_app_id(0);
  return id > 0 ? static_cast<uint32_t>(id) : 0;
}

uint32_t SystemUtil::GetThreadIdForWindows() {
  // Windows の thread の識別子は Nocturne の物と別。上流も Windows 以外では 0。
  return 0;
}

uint64_t SystemUtil::GetTotalPhysicalMemory() {
  // 機械の記憶は機械の申告（SYS_SYSINFO）から引く。上流は GlobalMemoryStatusEx を使う。
  struct n_sysinfo info;
  if (n_machine_info(&info) < 0) {
    return 0;
  }
  return info.total_mem;
}

void SystemUtil::SetProgramInvocationName(nbase::string_view name) {
  // runfiles の道を引くためだけの物（上流の Bazel の試験）。Nocturne のプログラムは
  // .NOS のフォルダーを n_program_path から引く。
}

std::string SystemUtil::GetProgramRunfilesDirectory() {
  // Bazel の runfiles は無い。.NOS のフォルダーを返す（上流の意味に一番近い）。
  return ProgramFolder();
}

}  // namespace mozc