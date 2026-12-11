// divax-port — 语义未知的导入（42 个）
//
// 这些 NID 在任何 NID 字典里都查不到名字，绑定到记录型占位（返回 0 + 统计调用）。
// 报告里必须单列为"未知"，不计入"已实现"。
//
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "divaft/hle_wire.h"

#include <cstddef>

namespace divaft {

size_t RegisterUnknownDivaxHle(HleWire& wire);
size_t DivaxUnknownCount();

}  // namespace divaft
