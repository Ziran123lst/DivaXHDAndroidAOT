// divax-port — NP / 网络类 HLE（DIVA X / CUSA02908）
//
// 覆盖 NpManager (13)、NpTus (23)、NpTrophy (7)、NetCtl (4)、Net (3)、Ssl (2)、
// Http (2)、SigninDialog (4)，共 58 个导入。无 PSN 登录：在线存档报 SIGNED_OUT，
// 奖杯在本机侧真实维护（可查询、可重复读），不同步 PSN。
//
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "divaft/hle_wire.h"

#include <cstddef>

namespace divaft {

size_t RegisterNpDivaxHle(HleWire& wire);

// 诊断：已解锁奖杯数、存活请求数。
size_t DivaxNpUnlockedTrophyCount();
size_t DivaxNpLiveRequestCount();
void DivaxNpReset();

}  // namespace divaft
