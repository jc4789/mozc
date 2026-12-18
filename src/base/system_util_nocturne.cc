// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// SystemUtil の Nocturne 64 bit ネイティブ ABI 実装。
// 起動フレームのプログラムノード（sf->program：C:\Programs\Mozc）を起点として、
// データセットはプログラムノード直下の mozc.data、利用者データ（設定、履歴、利用者辞書、暗号鍵）は
// プログラムノード配下の node_data（<利用者>.programdata または programdata）に置く。

#include "base/system_util.h"

#include <cstdint>
#include <cstring>
#include <string>

#include <nocturne/core.h>

#include "nbase/log.h"
#include "nbase/string.h"

namespace mozc {
namespace {

constexpr uint64_t Align8(uint64_t n) { return (n + 7ull) & ~7ull; }

std::string QueryProgramPath(n_handle program) {
  if (!program) return {};
  uint64_t cap = sizeof(n_frame) + sizeof(n_store_path) + 256;
  for (;;) {
    void* mem = nullptr;
    n_result r = n_alloc(cap, 0, &mem);
    if (r < 0) return {};
    auto* frame = static_cast<n_frame*>(mem);
    r = n_handle_query(program, N_TEXT(N_STORE_QUERY_PATH), frame, cap);
    if (r >= 0 && static_cast<uint64_t>(r) > cap) {
      n_free(frame);
      cap = static_cast<uint64_t>(r);
      continue;
    }
    std::string out;
    if (r >= 0 && n_frame_fits(frame, cap) && n_frame_is(frame, N_STORE_PATH_SCHEMA) &&
        frame->payload_bytes >= sizeof(n_store_path)) {
      const auto* ans = static_cast<const n_store_path*>(n_frame_payload(frame));
      if (n_frame_slice_fits(frame, ans->path, 1)) {
        const n_text p = n_frame_text(frame, ans->path);
        if (p.utf8_ptr != nullptr && p.byte_len > 0) {
          out.assign(reinterpret_cast<const char*>(p.utf8_ptr), static_cast<size_t>(p.byte_len));
        }
      }
    }
    n_free(frame);
    return out;
  }
}

void EnsureDataNode(n_handle program, const std::string& child_name) {
  if (!program || child_name.empty()) return;
  constexpr char kNodeData[] = "node_data";
  const uint64_t tlen = sizeof(kNodeData) - 1;
  n_frame_build b{};
  auto* req = static_cast<n_store_open*>(n_frame_build_begin(&b, sizeof(n_store_open), Align8(tlen)));
  if (!req) return;
  req->flags = N_STORE_OPEN_CREATE;
  req->type = n_frame_build_bytes(&b, kNodeData, tlen, tlen);
  req->lifetime = 0;
  req->id = 0;
  n_frame* params = nullptr;
  uint64_t pbytes = 0;
  if (n_frame_build_end(&b, N_STORE_OPEN_SCHEMA, nullptr, 0, &params, &pbytes) < 0) return;
  n_frames frames{params, pbytes, nullptr, 0};
  n_handle out = 0;
  const n_text name{reinterpret_cast<const uint8_t*>(child_name.data()), static_cast<uint64_t>(child_name.size())};
  const n_result r = n_handle_open(program, name, N_STORE_ACCESS_READ | N_STORE_ACCESS_WRITE | N_ACCESS_COMMON, &frames, &out);
  n_free(params);
  if (r >= 0 && out != 0) n_handle_close(out);
}

std::string CurrentUserDataName() {
  n_account* accounts = nullptr;
  const n_result count = n_accounts_query(0, N_TEXT(N_ACCOUNTS_QUERY_SELF), sizeof(n_account), &accounts);
  std::string name;
  if (count >= 1 && accounts != nullptr && accounts[0].name.utf8_ptr != nullptr && accounts[0].name.byte_len > 0) {
    name.assign(reinterpret_cast<const char*>(accounts[0].name.utf8_ptr), static_cast<size_t>(accounts[0].name.byte_len));
  }
  if (accounts != nullptr) n_free(accounts);
  if (!name.empty()) return nbase::str_cat(name, ".programdata");
  return "programdata";
}

}  // namespace

std::string SystemUtil::GetUserProfileDirectory() {
  static const std::string folder = [] {
    const n_startup_frame* sf = n_process_startup();
    const std::string data_name = CurrentUserDataName();
    if (sf != nullptr && sf->program != 0) {
      EnsureDataNode(sf->program, data_name);
    }
    const std::string server_dir = GetServerDirectory();
    return server_dir.empty() ? data_name : nbase::str_cat(server_dir, "\\", data_name);
  }();
  return folder;
}

std::string SystemUtil::GetServerDirectory() {
  static const std::string folder = [] {
    const n_startup_frame* sf = n_process_startup();
    return (sf != nullptr && sf->program != 0) ? QueryProgramPath(sf->program) : std::string();
  }();
  return folder;
}

std::string SystemUtil::GetOSVersionString() { return "Nocturne"; }

}  // namespace mozc
