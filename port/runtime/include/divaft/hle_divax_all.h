// divax-port — DIVA X HLE 统一注册入口
//
// 一次性注册全部 DIVA X HLE 模块，覆盖契约里 646 个导入中的 606 个非 bundled 项
// （其余 40 个由随附 PRX 提供）。其中 42 个语义未知、按记录型占位绑定。
//
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "divaft/hle_wire.h"
#include "divaft/hle_pad_userservice_divax.h"
#include "divaft/hle_videoout_system_divax.h"

namespace divaft {

// 注册全部 HLE 函数，返回总注册数。
//   pad_source 可为 nullptr（Pad 用默认「已连接无输入」状态）
//   backend    可为 nullptr（VideoOut 用内部记录型空后端）
size_t RegisterAllDivaxHle(HleWire& wire, DivaxPadSource pad_source = nullptr,
                           DivaxVideoBackend* backend = nullptr);

}  // namespace divaft
