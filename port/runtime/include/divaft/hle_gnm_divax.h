// divax-port — libSceGnmDriver HLE 补齐（DIVA X / CUSA02908）
//
// 补齐 100 个 GnmDriver 导入：63 个真实语义 + 39 个 PM4 包发射函数。
// 发射函数不再是"记录型占位"——它们按实机包头布局把 Type-3 包真实写进 guest 的 DCB，
// 后续由 divax_pm4 → divax_gfx_ir → divax_vulkan_cmd 链翻译并提交到真实 Vulkan。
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

// ── PM4 发射诊断 ─────────────────────────────────────────────────────────────
// 累计成功写入 DCB 的 PM4 包数 / dword 数、因参数/空间不合法被拒绝的调用数。
uint64_t DivaxGnmPm4PacketCount();
uint64_t DivaxGnmPm4DwordCount();
uint64_t DivaxGnmPm4RejectCount();
// Neo（PS4 Pro）模式开关：决定默认硬件状态序列与若干寄存器编码走 Neo 分支。
// 默认开启（CUSA02908 在 Neo 上按 350 序列初始化）。
void DivaxGnmSetNeoMode(bool neo);
bool DivaxGnmNeoMode();

// ── VideoOut 翻页 label ─────────────────────────────────────────────────────
// 每个 handle 4 个缓冲槽。真机由 GPU 在翻页时写入；本机由提交路径调用 Signal 置位，
// guest 侧（含 InsertWaitFlipDone 发出的 WaitRegMem 包）可轮询同一块内存。
void DivaxGnmSignalFlipLabel(int32_t handle, uint32_t index, uint64_t value);
uint64_t DivaxGnmFlipLabelValue(int32_t handle, uint32_t index);
uint64_t DivaxGnmFlipLabelAddress(int32_t handle, uint32_t index);

}  // namespace divaft
