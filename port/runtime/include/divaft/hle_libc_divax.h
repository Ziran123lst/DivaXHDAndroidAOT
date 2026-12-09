// divax-port — libc HLE（DIVA X / CUSA02908）
//
// 把 DIVA X 导入的 112 个 C/C++ 运行时函数映射到宿主 glibc/libstdc++。
// 细节（变参 printf、C++ ABI 桩、internal_* 前缀）见实现文件顶部说明。
//
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "divaft/hle_wire.h"

#include <cstddef>

namespace divaft {

// 注册 libc 的 HLE 函数，返回条数。
size_t RegisterLibcDivaxHle(HleWire& wire);

}  // namespace divaft
