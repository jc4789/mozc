// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// vlog.cc（旗から冗長さを決める）の代わり。Nocturne では旗を使わないので、
// 冗長さは nbase の水準一つで決める（nbase/log.h の set_vlog_level）。
//
// 上流の vlog.cc は ABSL_FLAG の --v と config の verbose_level を見る。Nocturne の
// 移植では旗を持たない（設定は窓から変える物で、旗ではない）ので、ここは nbase の
// 水準をそのまま返す。config から変える道は session を持つ側が set_vlog_level を呼ぶ。
#include "base/vlog.h"

#include "nbase/log.h"

namespace mozc {
namespace internal {

int GetVLogLevel() { return nbase::vlog_level(); }

void SetConfigVLogLevel(int v) {
  // 上流の vlog.cc は旗の --v と config の verbose_level の大きい方を取る。この移植は
  // 旗を持たない（設定は窓から変える物で、旗ではない）ので、config の値だけを
  // nbase の水準に置く。GetVLogLevel はそれをそのまま返す。
  nbase::set_vlog_level(v);
}

}  // namespace internal
}  // namespace mozc
