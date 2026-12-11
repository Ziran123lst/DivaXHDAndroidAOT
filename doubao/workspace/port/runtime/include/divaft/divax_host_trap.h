// divax-port — AOT 宿主桩编组层
//
// 作用：把「AOT 后的 guest 代码 call 到宿主桩」这一步接到 HLE 上。
// 依据 bb-recomp 的运行时契约（docs/RECOMP_ABI.md，"Host calls (imports)"）：
//   guest 以 SysV 调用宿主桩，运行时按 RDI/RSI/RDX/RCX/R8/R9 → 栈 的顺序取整数参，
//   XMM0..7 取向量参，返回值写 RAX（浮点写 XMM0），并像 ret 一样弹出返回地址。
// 本模块只做这一层编组，不持有 CPUState、不映射桩区内存：寄存器快照由运行时拷入/拷回，
// 因此不依赖 FEX CPUState 的具体偏移。
//
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "divaft/hle_wire.h"

#include <cstdint>
#include <span>
#include <string>
#include <unordered_map>

namespace divaft {

// x86-64 通用寄存器下标，与 FEX 的 X86State 及 CPUState::gregs[] 同序。
enum DivaxReg : unsigned {
  kRax = 0, kRbx, kRcx, kRdx, kRsi, kRdi, kRbp, kRsp,
  kR8, kR9, kR10, kR11, kR12, kR13, kR14, kR15, kRegCount
};

// 进入宿主桩时的寄存器快照。
//   gpr   : 16 个通用寄存器，下标用 DivaxReg（kRsp 是 guest 栈指针）
//   xmm   : XMM0..7 的低 64 位（float 参取低 32 位，double 取全部 64 位）
//   rip   : 调用返回后 guest 的指令地址（= 弹出的返回地址）
// 运行时从自己的 CPUState 拷入，调用后把 gpr[kRax]/gpr[kRdx]/gpr[kRsp]/xmm[]/rip 拷回。
struct DivaxRegs {
  uint64_t gpr[kRegCount];
  uint64_t xmm[8];
  uint64_t rip;
};

struct DivaxTrapStats {
  uint64_t calls = 0;    // 命中的桩调用次数
  uint64_t unknown = 0;  // 地址不在本表（未分配桩）
  uint64_t unbound = 0;  // 桩已分配但 NID 无 HLE 实现（按 ORBIS_OK 返回 0）
  uint64_t bad_sp = 0;   // guest 栈指针不可用，无法弹返回地址
};

// 一个 HleWire 对应一个 DivaxHostTrap：桩表只登记 wire 里已绑定的 NID。
class DivaxHostTrap {
 public:
  explicit DivaxHostTrap(HleWire& wire);

  // 桩区起点。运行时须把这段地址留给桩（每个桩 32 字节，与 probe.c 的 16 字节桩同序）。
  // 默认 0x90000000；已有分配后再设置会清空桩表。
  void SetBase(uint64_t guest_base);
  uint64_t base() const { return base_; }

  // 为 NID 分配桩，返回桩的 guest 地址；NID 未绑定则返回 0。
  // 重复分配返回同一地址。
  uint64_t Allocate(const std::string& nid);
  // 为一组 NID（通常来自 eboot 的导入表）分配桩，返回成功条数。
  size_t AllocateAll(std::span<const std::string> nids);

  // 该地址是否在本表桩区内（运行时据此判断「这是宿主桩，不是 guest 代码」）。
  bool Contains(uint64_t addr) const;
  // NID 已分配的桩地址；未分配返回 0。
  uint64_t StubAddress(const std::string& nid) const;

  // 执行一次桩调用：编组参数 → 调 HLE → 写回返回值 → 弹出返回地址。
  // 返回 RAX（未命中桩时返回 0 且不改动 regs）。
  uint64_t Dispatch(uint64_t addr, DivaxRegs* regs);

  const DivaxTrapStats& stats() const { return stats_; }
  size_t size() const { return slots_.size(); }

  static constexpr uint32_t kStubStride = 32;

 private:
  struct Slot {
    std::string nid;
  };

  HleWire& wire_;
  uint64_t base_ = 0x90000000;
  std::unordered_map<uint64_t, Slot> slots_;   // 桩地址 → 绑定
  std::unordered_map<std::string, uint64_t> by_nid_;
  DivaxTrapStats stats_;
};

}  // namespace divaft
