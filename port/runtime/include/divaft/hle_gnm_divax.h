// divax-port — libSceGnmDriver HLE 补齐（DIVA X / CUSA02908）
//
// 补齐 100 个 GnmDriver 导入：63 个真实语义 + 37 个 PM4 包发射的记录型占位。
// 提交路径（Submit*/AreSubmitsAllowed）在 hle_videoout_system_divax.cpp。
//
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "divaft/hle_wire.h"

#include <cstddef>
#include <cstdint>

namespace divaft {

// 注册 GnmDriver 的 100 个补齐项，返回条数。
size_t RegisterGnmDivaxHle(HleWire& wire);

// 诊断：已映射的计算队列数、已登记的事件数。
size_t DivaxGnmComputeQueueCount();
size_t DivaxGnmEqEventCount();
void DivaxGnmSetLastWaitedAddress(uint64_t addr);
void DivaxGnmReset();

}  // namespace divaft
