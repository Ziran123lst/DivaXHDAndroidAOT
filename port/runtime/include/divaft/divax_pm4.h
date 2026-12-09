// divax-port — PM4 (GnmDriver 命令缓冲) 解析中间表示
// 对照 shadPS4 src/video_core/amdgpu/pm4_cmds.h / pm4_opcodes.h（AMD Liverpool GFX8/9）。
// 目的：在 HLE 与 Vulkan 后端之间提供backend-neutral 的命令列表，后端不必各自解析 PM4。
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace divaft {

// PM4 Type-3 包头 32 位布局：
//   bit31:30 type(3) | bit29:16 count(信息体 DWORD 数 − 1)
//   bit15:8 opcode   | bit7:1 flags（bit1 shader_type, bit0 predicate）
struct Pm4Header {
  uint32_t raw = 0;
  uint32_t type() const { return (raw >> 30) & 0x3; }
  uint32_t count() const { return ((raw >> 16) & 0x3FFF) + 1; }
  uint32_t opcode() const { return (raw >> 8) & 0xFF; }
  uint32_t shader_type() const { return (raw >> 1) & 0x1; }  // 0=graphics 1=compute
  bool predicated() const { return (raw & 0x1) != 0; }
  // Type-0 头：bit15:0 寄存器基址（DWORD 单位），bit29:16 count−1
  uint32_t reg_base() const { return raw & 0xFFFF; }
  uint32_t type0_count() const { return ((raw >> 16) & 0x3FFF) + 1; }
};

// 与 shadPS4 PM4ItOpcode 一致的常用 IT opcode。
enum Pm4Opcode : uint32_t {
  kPm4Nop = 0x10,
  kPm4SetBase = 0x11,
  kPm4ClearState = 0x12,
  kPm4IndexBufferSize = 0x13,
  kPm4DispatchDirect = 0x15,
  kPm4DispatchIndirect = 0x16,
  kPm4OcclusionQuery = 0x1F,
  kPm4SetPredication = 0x20,
  kPm4CondExec = 0x22,
  kPm4DrawIndirect = 0x24,
  kPm4DrawIndexIndirect = 0x25,
  kPm4IndexBase = 0x26,
  kPm4DrawIndex2 = 0x27,
  kPm4ContextControl = 0x28,
  kPm4IndexType = 0x2A,
  kPm4DrawIndirectMulti = 0x2C,
  kPm4DrawIndexAuto = 0x2D,
  kPm4NumInstances = 0x2F,
  kPm4DrawIndexMultiAuto = 0x30,
  kPm4DrawIndexOffset2 = 0x35,
  kPm4WriteData = 0x37,
  kPm4DrawIndexIndirectMulti = 0x38,
  kPm4MemSemaphore = 0x39,
  kPm4WaitRegMem = 0x3C,
  kPm4IndirectBuffer = 0x3F,
  kPm4CopyData = 0x40,
  kPm4SurfaceSync = 0x43,
  kPm4EventWrite = 0x46,
  kPm4EventWriteEop = 0x47,
  kPm4EventWriteEos = 0x48,
  kPm4ReleaseMem = 0x49,
  kPm4AcquireMem = 0x58,
  kPm4SetConfigReg = 0x68,
  kPm4SetContextReg = 0x69,
  kPm4SetShReg = 0x76,
  kPm4SetQueueReg = 0x78,
  kPm4SetUconfigReg = 0x79,
  kPm4DrawIndirectCountMulti = 0x9C,
  kPm4DrawIndexIndirectCountMulti = 0x9D,
};

enum class Pm4Op : uint8_t {
  Nop,             // 空包 / 已知但无渲染副作用
  DrawIndex,       // a=count b=index_base c=initiator
  DrawIndirect,    // a=参数缓冲 GPU 地址
  Dispatch,        // a=x b=y c=z
  DispatchIndirect,
  SetRegister,     // reg_base + value（单条）
  SetRegisters,    // reg_base 起连续写多个值，存在 values 里
  Event,           // a=event_type
  Fence,           // a=GPU 地址 b=数据（EOP / ReleaseMem）
  Wait,            // 等寄存器/内存
  Barrier,         // SurfaceSync / AcquireMem
  IndirectBuffer,  // a=IB 地址 b=大小 c=flags
  State,           // ClearState / ContextControl
  Unknown,         // 未识别 opcode，原样保留
};

struct Pm4Command {
  Pm4Op op = Pm4Op::Unknown;
  uint32_t opcode = 0;       // IT opcode（Type-0 为 0）
  uint32_t shader_type = 0;  // 0=graphics 1=compute
  bool predicated = false;
  uint32_t packet_type = 3;  // 0/1/2/3
  uint32_t reg_base = 0;     // SetRegister(s) 的寄存器偏移
  uint64_t a = 0, b = 0, c = 0;
  std::vector<uint32_t> values;  // SetRegisters 的连续值
  const char* name = "";         // opcode 名称（诊断用）
};

struct Pm4CommandList {
  std::vector<Pm4Command> commands;
  struct Stats {
    size_t packets = 0;           // 成功识别的包（含 Type-0/1/2）
    size_t type0 = 0, type3 = 0;  // 按包类型统计
    size_t skipped = 0;           // 只跳过不产生命令的包（Type-1/2 等）
    uint64_t draws = 0, dispatches = 0, reg_writes = 0;
    uint64_t events = 0, fences = 0, waits = 0, barriers = 0, indirect = 0;
  } stats;
  bool truncated = false;        // 末尾包体不完整（已安全停止）
  size_t words_consumed = 0;     // 实际消费的 DWORD 数
};

// 解析 dwords 个 DWORD 的命令缓冲。任何越界访问都会被拒绝；
// 遇到截断包时置 truncated 并停止，不读越界内存。
Pm4CommandList ParsePm4(const uint32_t* cmdbuf, size_t dwords);
const char* Pm4OpcodeName(uint32_t opcode);

}  // namespace divaft
