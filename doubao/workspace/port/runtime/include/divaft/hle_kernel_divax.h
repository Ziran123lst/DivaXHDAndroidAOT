// divax-port — libkernel HLE（DIVA X / CUSA02908）
//
// 覆盖 DIVA X 直接导入的 60 个 libkernel 函数中的 49 个已知语义项
// （信号量/事件标志/事件队列/直接内存/文件/时间/模块/线程与同步原语）。
// 其余 11 个导入没有任何字典能反查出函数名，由 hle_unknown_divax.cpp 统一按
// "已绑定但语义未知"处理。
//
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "divaft/hle_wire.h"

#include <cstddef>
#include <cstdint>

namespace divaft {

// 注册 libkernel 的已知 HLE 函数，返回条数。
size_t RegisterKernelDivaxHle(HleWire& wire);

// 诊断：当前存活的 sema/eventflag/equeue 数量。
size_t DivaxKernelLiveObjects();

// 注入一条事件到指定 equeue（runtime 的 vblank/音频中断路径与测试共用）。
struct DivaxKernelEvent {
  uintptr_t ident = 0;
  int16_t filter = 0;
  uint16_t flags = 0;
  uint32_t fflags = 0;
  int64_t data = 0;
};
void DivaxKernelPushEvent(int32_t equeue_id, const DivaxKernelEvent& ev);

// 诊断：直接内存映射块数。
size_t DivaxKernelDirectMemoryBlocks();

// 测试用：释放全部对象与直接内存映射。
void DivaxKernelReset();

}  // namespace divaft
