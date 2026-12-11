// divax-port — AOT 宿主桩编组实现
//
// 约定（bb-recomp docs/RECOMP_ABI.md，"Host calls (imports)"）：
//   整数参 RDI, RSI, RDX, RCX, R8, R9，其后取栈；向量参 XMM0..7；
//   结果回 RAX（浮点回 XMM0，128 位回 RDX:RAX），并像 ret 一样弹出返回地址。
// guest 指针与宿主指针同一地址空间（HLE 可直接解引用），故这里不做地址翻译。
//
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/divax_host_trap.h"

#include <cstring>

namespace divaft {
namespace {

// 宿主桩可见的最大整数参：6 个寄存器 + 8 个栈参（HleWire 的 HostFn 约定为 14）。
constexpr unsigned kMaxIntArgs = 14;
constexpr unsigned kRegIntArgs = 6;
constexpr unsigned kMaxStackArgs = kMaxIntArgs - kRegIntArgs;
constexpr uint64_t kMinValidSp = 0x1000;

// SysV 前 6 个整数参所在的寄存器，顺序即参数顺序。
constexpr unsigned kIntArgRegs[kRegIntArgs] = {kRdi, kRsi, kRdx, kRcx, kR8, kR9};

}  // namespace

DivaxHostTrap::DivaxHostTrap(HleWire& wire) : wire_(wire) {}

void DivaxHostTrap::SetBase(uint64_t guest_base) {
  base_ = guest_base;
  slots_.clear();
  by_nid_.clear();
}

uint64_t DivaxHostTrap::Allocate(const std::string& nid) {
  if (const auto it = by_nid_.find(nid); it != by_nid_.end()) return it->second;
  if (!wire_.Resolve(nid)) return 0;  // 无实现：不占桩位
  const uint64_t addr = base_ + slots_.size() * kStubStride;
  slots_.emplace(addr, Slot{nid});
  by_nid_.emplace(nid, addr);
  return addr;
}

size_t DivaxHostTrap::AllocateAll(std::span<const std::string> nids) {
  size_t n = 0;
  for (const auto& nid : nids) {
    if (Allocate(nid)) ++n;
  }
  return n;
}

bool DivaxHostTrap::Contains(uint64_t addr) const {
  if (addr < base_) return false;
  const uint64_t offset = addr - base_;
  if (offset % kStubStride) return false;  // 桩地址按步长对齐
  return slots_.find(addr) != slots_.end();
}

uint64_t DivaxHostTrap::StubAddress(const std::string& nid) const {
  const auto it = by_nid_.find(nid);
  return it == by_nid_.end() ? 0 : it->second;
}

uint64_t DivaxHostTrap::Dispatch(uint64_t addr, DivaxRegs* regs) {
  if (!regs) return 0;
  const auto it = slots_.find(addr);
  if (it == slots_.end()) {
    ++stats_.unknown;
    return 0;
  }
  ++stats_.calls;

  uint64_t int_args[kMaxIntArgs] = {};
  for (unsigned i = 0; i < kRegIntArgs; ++i) int_args[i] = regs->gpr[kIntArgRegs[i]];

  // 栈参：进入桩时 [rsp] 是返回地址，第 7 个整数参在 [rsp+8]，与 guest 的 SysV 布局一致。
  const uint64_t sp = regs->gpr[kRsp];
  uint64_t ret_addr = 0;
  const bool sp_ok = sp >= kMinValidSp;
  if (sp_ok) {
    std::memcpy(&ret_addr, reinterpret_cast<const void*>(sp), sizeof(ret_addr));
    std::memcpy(&int_args[kRegIntArgs], reinterpret_cast<const void*>(sp + 8),
                kMaxStackArgs * sizeof(uint64_t));
  } else {
    ++stats_.bad_sp;  // 栈不可用：栈参保持 0，且不弹返回地址
  }

  double fp_args[8];
  for (unsigned i = 0; i < 8; ++i) std::memcpy(&fp_args[i], &regs->xmm[i], sizeof(double));

  const HleBinding* binding = wire_.Resolve(it->second.nid);
  if (!binding) {
    ++stats_.unbound;  // 绑定在分配后被移除：按 ORBIS_OK 返回
    return 0;
  }

  HleReturn hret{};
  const uint64_t ret = binding->fn(int_args, kMaxIntArgs, fp_args, &hret);
  regs->gpr[kRax] = ret;
  if (hret.rdx_set) regs->gpr[kRdx] = hret.rdx;
  if (hret.fp) {
    regs->xmm[0] = hret.xmm0;
    regs->xmm[1] = hret.xmm1;
  }
  if (sp_ok) {
    regs->gpr[kRsp] = sp + 8;
    regs->rip = ret_addr;
  }
  return ret;
}

}  // namespace divaft
