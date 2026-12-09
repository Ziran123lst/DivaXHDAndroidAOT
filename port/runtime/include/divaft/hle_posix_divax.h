// divax-port — libScePosix HLE 适配（DIVA X / CUSA02908）
// 用 DIVA X 的 NID 注册 PS4 POSIX 函数。语义参考 shadPS4 kernel/threads 与
// divaft-aot 的 hle_kernel.cpp；同步对象用宿主 backing、按 guest 句柄索引，
// 不假设 guest 结构体布局。
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "divaft/hle_wire.h"

namespace divaft {

// 把 libScePosix 的 HLE 函数注册到 wire（使用 DIVA X 的 NID）。
// 返回成功注册的条数。
size_t RegisterPosixDivaxHle(HleWire& wire);

}  // namespace divaft
