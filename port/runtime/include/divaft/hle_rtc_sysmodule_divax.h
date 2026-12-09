// divax-port — libSceRtc + libSceSysmodule HLE（DIVA X / CUSA02908）
// 用 DIVA X 的真 NID 注册。RTC 语义对齐 shadPS4（tick 以 1601-01-01 为原点，
// 单位微秒，UNIX_EPOCH_TICKS=0xdcbffeff2bc000）。
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "divaft/hle_wire.h"

namespace divaft {

// 注册 libSceRtc（7 个）+ libSceSysmodule（3 个），使用 DIVA X NID。
// 返回成功注册条数。
size_t RegisterRtcDivaxHle(HleWire& wire);
size_t RegisterSysmoduleDivaxHle(HleWire& wire);

}  // namespace divaft
