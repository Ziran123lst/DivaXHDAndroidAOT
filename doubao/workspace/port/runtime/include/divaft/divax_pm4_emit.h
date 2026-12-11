// divax-port — PM4 包发射器（GNM 驱动侧）
//
// 驱动 HLE 的 Draw*/Dispatch*/Set*Shader* 不是"记录型占位"，它们必须往 guest 传来的
// DCB（Display Command Buffer）里写真实 PM4 包。本模块按 AMD Liverpool（GFX8/9）的
// Type-3 / Type-0 包头布局把包写进调用方给定的缓冲，与 divax_pm4.h 的解析器互逆。
//
// 包布局来源：shadPS4 `src/video_core/amdgpu/pm4_cmds.h`（divaft-aot 亦以此为驱动参照），
// 各函数的 body 字段顺序见 hle_gnm_divax.cpp 内的逐函数注释。
//
// 所有写操作都带边界检查：空间不足时置 overflowed 并停止写入，返回 false，
// 调用方（HLE）据此返回驱动错误码，绝不越界写 guest 内存。
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace divaft {

// Type-3 包头（32 位）：
//   bit31:30 = 3 | bit29:16 = body_dwords−1 | bit15:8 = opcode | bit1 = compute | bit0 = predicated
constexpr uint32_t Pm4MakeType3Header(uint32_t opcode, uint32_t body_dwords, bool compute,
                                      bool predicated) {
  return (3u << 30) | (((body_dwords - 1) & 0x3FFFu) << 16) | ((opcode & 0xFFu) << 8) |
         (compute ? 2u : 0u) | (predicated ? 1u : 0u);
}

class Pm4Writer {
 public:
  Pm4Writer(uint32_t* buffer, size_t capacity_dwords)
      : base_(buffer),
        p_(buffer),
        end_(buffer ? buffer + capacity_dwords : nullptr) {}

  bool valid() const { return base_ != nullptr; }
  bool overflowed() const { return overflowed_; }
  size_t used() const { return base_ && !overflowed_ ? static_cast<size_t>(p_ - base_) : 0; }
  size_t capacity() const {
    return base_ ? static_cast<size_t>(end_ - base_) : 0;
  }

  // ── 通用包 ────────────────────────────────────────────────────────────────
  // Type-3：header + body
  bool Packet(uint32_t opcode, std::span<const uint32_t> body, bool compute = false,
              bool predicated = false);
  // 全 0 的 NOP 包（驱动习惯在包尾预留 NOP 槽位）
  bool Nop(uint32_t body_dwords);
  // NOP 包带一个标签 DWORD（调试标记 / 事件）
  bool NopTagged(uint32_t body_dwords, uint32_t tag);

  // SET_SH_REG / SET_CONTEXT_REG / SET_UCONFIG_REG：body = [reg_offset_dw, values...]
  bool SetShReg(uint32_t reg_dw, std::span<const uint32_t> values, bool compute = false);
  bool SetContextReg(uint32_t reg_dw, std::span<const uint32_t> values);
  bool SetUconfigReg(uint32_t reg_dw, std::span<const uint32_t> values);

  // ── 绘制 ──────────────────────────────────────────────────────────────────
  // IT_DRAW_INDEX_AUTO：body = [index_count, flags|2]（bit1 固定为 1，auto index）
  bool DrawIndexAuto(uint32_t index_count, uint32_t flags);
  // IT_DRAW_INDEX_2：body = [max_size, index_base_lo, index_base_hi, index_count, initiator]
  bool DrawIndex2(uint32_t index_count, uint64_t index_addr, uint32_t flags);
  // IT_DRAW_INDEX_OFFSET_2：body = [max_size, index_offset, index_count, flags]
  bool DrawIndexOffset2(uint32_t index_offset, uint32_t index_count, uint32_t flags);
  // IT_DRAW_INDEX_INDIRECT：body = [data_offset, vs_sgpr, inst_sgpr, flags]
  bool DrawIndexIndirect(uint32_t data_offset, uint32_t vs_sgpr, uint32_t inst_sgpr,
                         uint32_t flags);
  // IT_DRAW_INDEX_INDIRECT_MULTI：body = [data_offset, vs, inst, max_count, stride, flags]
  bool DrawIndexIndirectMulti(uint32_t data_offset, uint32_t max_count, uint32_t vs_sgpr,
                              uint32_t inst_sgpr, uint32_t flags);
  // IT_DRAW_INDIRECT：body = [data_offset, vs_sgpr, inst_sgpr, flags|2]
  bool DrawIndirect(uint32_t data_offset, uint32_t vs_sgpr, uint32_t inst_sgpr, uint32_t flags);
  // IT_DRAW_INDIRECT_MULTI：body = [data_offset, vs, inst, max_count, stride, flags|2]
  bool DrawIndirectMulti(uint32_t data_offset, uint32_t max_count, uint32_t vs_sgpr,
                         uint32_t inst_sgpr, uint32_t flags);

  // ── 计算 ──────────────────────────────────────────────────────────────────
  // IT_DISPATCH_DIRECT：body = [x, y, z, (flags & 0x18) | 1]
  bool DispatchDirect(uint32_t x, uint32_t y, uint32_t z, uint32_t flags);
  // IT_DISPATCH_INDIRECT：body = [data_offset, (flags & 0x18) | 1]
  bool DispatchIndirect(uint32_t data_offset, uint32_t flags);
  // MEC 版：两条原始包（0xC0021602 / 0xC0021000），不走通用 Type-3 路径
  bool DispatchIndirectMec(uint64_t args, uint32_t modifier);

  // ── 状态 ──────────────────────────────────────────────────────────────────
  bool NumInstances(uint32_t count);
  bool IndexType(uint32_t type);   // 0 = uint16, 1 = uint32
  bool IndexBase(uint64_t addr);
  bool EventWrite(uint32_t event_type);
  bool ReleaseMem(uint64_t addr, uint32_t data);

 private:
  // 预留 n 个 DWORD；不足则置 overflowed 并返回 false
  bool Reserve(size_t n);
  uint32_t* base_;
  uint32_t* p_;
  uint32_t* end_;
  bool overflowed_ = false;
};

// 便捷：把单值转成 span
inline std::span<const uint32_t> One(uint32_t& v) { return {&v, 1}; }

}  // namespace divaft
