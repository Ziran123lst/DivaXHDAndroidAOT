// divax-port — libScePad + libSceUserService HLE（DIVA X / CUSA02908）
// 用 DIVA X 的真 NID 注册。语义参考 shadPS4 src/core/libraries/{pad,system/userservice}。
// 结构体布局、错误码与 shadPS4 对齐（见 hle_pad_userservice_divax.cpp 顶部说明）。
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "divaft/hle_wire.h"

namespace divaft {

// 输入源接口：HLE 的 scePadRead/ReadState 从此快照取按键/触摸数据。
// 参数为 nullptr 时返回一个「已连接、无按键」的默认手柄状态。
struct DivaxPadSnapshot {
  uint32_t buttons = 0;      // OrbisPadButtonDataOffset 位掩码
  uint8_t touch_num = 0;     // 触摸点数 (0..2)
  uint16_t touch_x[2] = {0, 0};
  uint16_t touch_y[2] = {0, 0};
  uint8_t touch_id[2] = {0, 1};
};

// 由宿主（runtime）注入的输入快照提供者。返回当前帧的手柄状态。
using DivaxPadSource = DivaxPadSnapshot (*)();

// 注册 libScePad（6 个）+ libSceUserService（4 个），使用 DIVA X NID。
// pad_source 可为 nullptr（用默认「已连接无输入」状态）。返回成功注册条数。
size_t RegisterPadDivaxHle(HleWire& wire, DivaxPadSource pad_source = nullptr);
size_t RegisterUserServiceDivaxHle(HleWire& wire);

// 供宿主/runtime 注入用户事件（event: 0=Login, 1=Logout）。
// sceUserServiceGetEvent 会按 FIFO 顺序取出。
void DivaxPushUserServiceEvent(int32_t event, int32_t user_id);

}  // namespace divaft
