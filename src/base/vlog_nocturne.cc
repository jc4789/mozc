// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// vlog.cc の代わり：記録の詳しさは nbase の水準（nbase/log.h）一つで決める。旗 --v は持たず、Mozc の設定の
// verbose_level をそのまま水準にする。
#include "base/vlog.h"

#include "nbase/log.h"

namespace mozc {
namespace internal {

int GetVLogLevel() { return nbase::vlog_level(); }

void SetConfigVLogLevel(int v) { nbase::set_vlog_level(v); }

}  // namespace internal
}  // namespace mozc
