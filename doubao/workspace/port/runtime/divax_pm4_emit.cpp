// divax-port — PM4 包发射器实现
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/divax_pm4_emit.h"

#include <cstring>

#include "divaft/divax_pm4.h"

namespace divaft {
namespace {

constexpr uint32_t kType3 = 3u;

}  // namespace

bool Pm4Writer::Reserve(size_t n) {
  if (!base_ || overflowed_) return false;
  if (static_cast<size_t>(end_ - p_) < n) {
    overflowed_ = true;
    return false;
  }
  return true;
}

bool Pm4Writer::Packet(uint32_t opcode, std::span<const uint32_t> body, bool compute,
                       bool predicated) {
  if (body.empty() || body.size() > 0x4000) return false;
  if (!Reserve(body.size() + 1)) return false;
  *p_++ = Pm4MakeType3Header(opcode, static_cast<uint32_t>(body.size()), compute, predicated);
  std::memcpy(p_, body.data(), body.size() * sizeof(uint32_t));
  p_ += body.size();
  return true;
}

bool Pm4Writer::Nop(uint32_t body_dwords) {
  if (body_dwords == 0) return false;
  if (!Reserve(body_dwords + 1)) return false;
  *p_++ = Pm4MakeType3Header(kPm4Nop, body_dwords, false, false);
  std::memset(p_, 0, body_dwords * sizeof(uint32_t));
  p_ += body_dwords;
  return true;
}

bool Pm4Writer::NopTagged(uint32_t body_dwords, uint32_t tag) {
  if (body_dwords == 0) return false;
  if (!Reserve(body_dwords + 1)) return false;
  *p_++ = Pm4MakeType3Header(kPm4Nop, body_dwords, false, false);
  p_[0] = tag;
  if (body_dwords > 1) std::memset(p_ + 1, 0, (body_dwords - 1) * sizeof(uint32_t));
  p_ += body_dwords;
  return true;
}

bool Pm4Writer::SetShReg(uint32_t reg_dw, std::span<const uint32_t> values, bool compute) {
  if (values.empty() || values.size() > 0x3FFE) return false;
  if (!Reserve(values.size() + 2)) return false;
  *p_++ = Pm4MakeType3Header(kPm4SetShReg, static_cast<uint32_t>(values.size()) + 1, compute, false);
  *p_++ = reg_dw & 0xFFFFu;
  std::memcpy(p_, values.data(), values.size() * sizeof(uint32_t));
  p_ += values.size();
  return true;
}

bool Pm4Writer::SetContextReg(uint32_t reg_dw, std::span<const uint32_t> values) {
  if (values.empty() || values.size() > 0x3FFE) return false;
  if (!Reserve(values.size() + 2)) return false;
  *p_++ = Pm4MakeType3Header(kPm4SetContextReg, static_cast<uint32_t>(values.size()) + 1, false,
                             false);
  *p_++ = reg_dw & 0xFFFFu;
  std::memcpy(p_, values.data(), values.size() * sizeof(uint32_t));
  p_ += values.size();
  return true;
}

bool Pm4Writer::SetUconfigReg(uint32_t reg_dw, std::span<const uint32_t> values) {
  if (values.empty() || values.size() > 0x3FFE) return false;
  if (!Reserve(values.size() + 2)) return false;
  *p_++ = Pm4MakeType3Header(kPm4SetUconfigReg, static_cast<uint32_t>(values.size()) + 1, false,
                             false);
  *p_++ = reg_dw & 0xFFFFu;
  std::memcpy(p_, values.data(), values.size() * sizeof(uint32_t));
  p_ += values.size();
  return true;
}

bool Pm4Writer::DrawIndexAuto(uint32_t index_count, uint32_t flags) {
  // 硬件要求 bit1 = 1（auto index），Neo 上 flags 的高 3 位来自调用方
  const uint32_t body[2] = {index_count, (flags & 0xE0000000u) | 2u};
  return Packet(kPm4DrawIndexAuto, body);
}

bool Pm4Writer::DrawIndex2(uint32_t index_count, uint64_t index_addr, uint32_t flags) {
  const uint32_t body[5] = {
      index_count,                                  // max_size
      static_cast<uint32_t>(index_addr & 0xFFFFFFFFu),  // index_base_lo
      static_cast<uint32_t>(index_addr >> 32),      // index_base_hi
      index_count,                                  // index_count
      flags & 0xE0000000u,                          // draw_initiator
  };
  return Packet(kPm4DrawIndex2, body);
}

bool Pm4Writer::DrawIndexOffset2(uint32_t index_offset, uint32_t index_count, uint32_t flags) {
  const uint32_t body[4] = {index_count, index_offset, index_count, flags & 0xE0000000u};
  return Packet(kPm4DrawIndexOffset2, body);
}

bool Pm4Writer::DrawIndexIndirect(uint32_t data_offset, uint32_t vs_sgpr, uint32_t inst_sgpr,
                                  uint32_t flags) {
  const uint32_t body[4] = {data_offset, vs_sgpr, inst_sgpr, flags & 0xE0000000u};
  return Packet(kPm4DrawIndexIndirect, body, false, (flags & 1u) != 0);
}

bool Pm4Writer::DrawIndexIndirectMulti(uint32_t data_offset, uint32_t max_count, uint32_t vs_sgpr,
                                       uint32_t inst_sgpr, uint32_t flags) {
  const uint32_t body[6] = {data_offset, vs_sgpr, inst_sgpr, max_count,
                            16u,  // DrawIndexedIndirectArgs 步长（20 字节，硬件按 16 对齐上报）
                            flags & 0xE0000000u};
  return Packet(kPm4DrawIndexIndirectMulti, body, false, (flags & 1u) != 0);
}

bool Pm4Writer::DrawIndirect(uint32_t data_offset, uint32_t vs_sgpr, uint32_t inst_sgpr,
                             uint32_t flags) {
  const uint32_t body[4] = {data_offset, vs_sgpr, inst_sgpr, (flags & 0xE0000000u) | 2u};
  return Packet(kPm4DrawIndirect, body, false, (flags & 1u) != 0);
}

bool Pm4Writer::DrawIndirectMulti(uint32_t data_offset, uint32_t max_count, uint32_t vs_sgpr,
                                  uint32_t inst_sgpr, uint32_t flags) {
  const uint32_t body[6] = {data_offset, vs_sgpr, inst_sgpr, max_count, 16u,
                            (flags & 0xE0000000u) | 2u};
  return Packet(kPm4DrawIndirectMulti, body, false, (flags & 1u) != 0);
}

bool Pm4Writer::DispatchDirect(uint32_t x, uint32_t y, uint32_t z, uint32_t flags) {
  const uint32_t body[4] = {x, y, z, (flags & 0x18u) | 1u};
  return Packet(kPm4DispatchDirect, body, /*compute=*/true, (flags & 1u) != 0);
}

bool Pm4Writer::DispatchIndirect(uint32_t data_offset, uint32_t flags) {
  const uint32_t body[2] = {data_offset, (flags & 0x18u) | 1u};
  return Packet(kPm4DispatchIndirect, body, /*compute=*/true, (flags & 1u) != 0);
}

bool Pm4Writer::DispatchIndirectMec(uint64_t args, uint32_t modifier) {
  // MEC 队列上的两条原始包：先写参数地址，再触发 dispatch（与实机驱动一致）
  if (!Reserve(6)) return false;
  p_[0] = 0xC0021602u | (modifier & 1u);
  p_[1] = static_cast<uint32_t>(args & 0xFFFFFFFFu);
  p_[2] = static_cast<uint32_t>(args >> 32);
  p_[3] = (modifier & 0x18u) | 1u;
  p_[4] = 0xC0021000u;
  p_[5] = 0u;
  p_ += 6;
  return true;
}

bool Pm4Writer::NumInstances(uint32_t count) {
  const uint32_t body[1] = {count};
  return Packet(kPm4NumInstances, body);
}

bool Pm4Writer::IndexType(uint32_t type) {
  const uint32_t body[1] = {type & 1u};
  return Packet(kPm4IndexType, body);
}

bool Pm4Writer::IndexBase(uint64_t addr) {
  const uint32_t body[2] = {static_cast<uint32_t>(addr & 0xFFFFFFFFu),
                            static_cast<uint32_t>(addr >> 32)};
  return Packet(kPm4IndexBase, body);
}

bool Pm4Writer::EventWrite(uint32_t event_type) {
  const uint32_t body[1] = {event_type};
  return Packet(kPm4EventWrite, body);
}

bool Pm4Writer::ReleaseMem(uint64_t addr, uint32_t data) {
  const uint32_t body[4] = {0u, static_cast<uint32_t>(addr & 0xFFFFFFFFu),
                            static_cast<uint32_t>(addr >> 32), data};
  return Packet(kPm4ReleaseMem, body);
}

}  // namespace divaft
