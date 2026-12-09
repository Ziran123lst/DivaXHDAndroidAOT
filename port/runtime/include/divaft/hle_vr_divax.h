// divax-port — VR / 体感 / 摄像头 HLE（DIVA X / CUSA02908）
//
// 覆盖 Hmd (21)、VrTracker (12)、HmdSetupDialog (6)、Move (5)、Camera (10)，共 54 个导入。
// 外设不存在：Open/Read 返回设备未连接，探测失败后游戏退回普通模式。
//
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "divaft/hle_wire.h"

#include <cstddef>

namespace divaft {

size_t RegisterVrDivaxHle(HleWire& wire);
bool DivaxVrHmdAvailable();
void DivaxVrReset();

}  // namespace divaft
