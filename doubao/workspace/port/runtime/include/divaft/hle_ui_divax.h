// divax-port — 对话框 / 输入设备 / 截图 HLE（DIVA X / CUSA02908）
//
// 覆盖 ImeDialog (5)、MsgDialog (5)、CommonDialog (1)、Ime (4)、Mouse (4)、
// ScreenShot (4)，共 23 个导入。对话框立即"取消"，鼠标无设备，截图只记录状态。
//
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "divaft/hle_wire.h"

#include <cstddef>

namespace divaft {

size_t RegisterUiDivaxHle(HleWire& wire);
bool DivaxUiScreenshotEnabled();
void DivaxUiReset();

}  // namespace divaft
