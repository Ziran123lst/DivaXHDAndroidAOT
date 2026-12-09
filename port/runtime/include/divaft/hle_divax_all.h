// divax-port — DIVA X HLE 统一注册入口
// 一次性注册所有已实现的 DIVA X HLE 模块（当前 62 个函数）。
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "divaft/hle_wire.h"
#include "divaft/hle_pad_userservice_divax.h"
#include "divaft/hle_videoout_system_divax.h"

namespace divaft {

// 注册全部已实现的 DIVA X HLE 函数，返回总注册数。
// 当前覆盖：libScePosix (23) + libSceRtc (7) + libSceSysmodule (3)
//         + libScePad (6) + libSceUserService (4)
//         + libSceVideoOut (15) + libSceSystemService (4) = 62。
// pad_source 可为 nullptr（Pad 用默认「已连接无输入」状态）。
// backend 可为 nullptr（VideoOut 用内部记录型空后端）。
size_t RegisterAllDivaxHle(HleWire& wire, DivaxPadSource pad_source = nullptr,
                           DivaxVideoBackend* backend = nullptr);

}  // namespace divaft
