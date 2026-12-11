// divax-port — PM4 命令缓冲解析实现
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/divax_pm4.h"

#include <algorithm>
#include <cstdint>

namespace divaft {
namespace {

const char* OpcodeNameImpl(uint32_t op) {
  switch (op) {
    case kPm4Nop: return "Nop";
    case kPm4SetBase: return "SetBase";
    case kPm4ClearState: return "ClearState";
    case kPm4IndexBufferSize: return "IndexBufferSize";
    case kPm4DispatchDirect: return "DispatchDirect";
    case kPm4DispatchIndirect: return "DispatchIndirect";
    case kPm4OcclusionQuery: return "OcclusionQuery";
    case kPm4SetPredication: return "SetPredication";
    case kPm4CondExec: return "CondExec";
    case kPm4DrawIndirect: return "DrawIndirect";
    case kPm4DrawIndexIndirect: return "DrawIndexIndirect";
    case kPm4IndexBase: return "IndexBase";
    case kPm4DrawIndex2: return "DrawIndex2";
    case kPm4ContextControl: return "ContextControl";
    case kPm4IndexType: return "IndexType";
    case kPm4DrawIndirectMulti: return "DrawIndirectMulti";
    case kPm4DrawIndexAuto: return "DrawIndexAuto";
    case kPm4NumInstances: return "NumInstances";
    case kPm4DrawIndexMultiAuto: return "DrawIndexMultiAuto";
    case kPm4DrawIndexOffset2: return "DrawIndexOffset2";
    case kPm4WriteData: return "WriteData";
    case kPm4DrawIndexIndirectMulti: return "DrawIndexIndirectMulti";
    case kPm4MemSemaphore: return "MemSemaphore";
    case kPm4WaitRegMem: return "WaitRegMem";
    case kPm4IndirectBuffer: return "IndirectBuffer";
    case kPm4CopyData: return "CopyData";
    case kPm4SurfaceSync: return "SurfaceSync";
    case kPm4EventWrite: return "EventWrite";
    case kPm4EventWriteEop: return "EventWriteEop";
    case kPm4EventWriteEos: return "EventWriteEos";
    case kPm4ReleaseMem: return "ReleaseMem";
    case kPm4AcquireMem: return "AcquireMem";
    case kPm4SetConfigReg: return "SetConfigReg";
    case kPm4SetContextReg: return "SetContextReg";
    case kPm4SetShReg: return "SetShReg";
    case kPm4SetQueueReg: return "SetQueueReg";
    case kPm4SetUconfigReg: return "SetUconfigReg";
    case kPm4DrawIndirectCountMulti: return "DrawIndirectCountMulti";
    case kPm4DrawIndexIndirectCountMulti: return "DrawIndexIndirectCountMulti";
    default: return "Unknown";
  }
}

uint64_t Pair64(const uint32_t* p) {
  return static_cast<uint64_t>(p[0]) | (static_cast<uint64_t>(p[1]) << 32);
}

}  // namespace

const char* Pm4OpcodeName(uint32_t opcode) { return OpcodeNameImpl(opcode); }

Pm4CommandList ParsePm4(const uint32_t* cmdbuf, size_t dwords) {
  Pm4CommandList out;
  if (!cmdbuf || dwords == 0) return out;

  size_t pos = 0;
  while (pos < dwords) {
    const Pm4Header h{cmdbuf[pos]};
    const uint32_t type = h.type();

    // Type-0：一次写 base..base+count-1 的连续寄存器，count 就在包头里。
    if (type == 0) {
      const uint32_t n = h.type0_count();
      if (pos + 1 + n > dwords) {
        out.truncated = true;
        break;
      }
      Pm4Command cmd;
      cmd.op = Pm4Op::SetRegisters;
      cmd.packet_type = 0;
      cmd.reg_base = h.reg_base();
      cmd.name = "Type0RegWrite";
      cmd.values.assign(cmdbuf + pos + 1, cmdbuf + pos + 1 + n);
      out.commands.push_back(std::move(cmd));
      out.stats.reg_writes += n;
      out.stats.type0++;
      out.stats.packets++;
      pos += 1 + n;
      continue;
    }

    // Type-1 / Type-2：单 DWORD 控制包，没有信息体；保留记录但不解释。
    if (type == 1 || type == 2) {
      Pm4Command cmd;
      cmd.op = Pm4Op::Nop;
      cmd.packet_type = type;
      cmd.name = type == 1 ? "Type1" : "Type2";
      out.commands.push_back(std::move(cmd));
      out.stats.skipped++;
      out.stats.packets++;
      ++pos;
      continue;
    }

    if (type != 3) {  // 理论不可达（type 只有 2 bit），防御性跳过
      ++pos;
      continue;
    }

    const uint32_t body = h.count();
    if (body == 0 || pos + 1 + body > dwords) {
      out.truncated = true;
      break;
    }
    const uint32_t* p = cmdbuf + pos + 1;
    const uint32_t op = h.opcode();

    Pm4Command cmd;
    cmd.opcode = op;
    cmd.name = Pm4OpcodeName(op);
    cmd.shader_type = h.shader_type();
    cmd.predicated = h.predicated();
    cmd.packet_type = 3;

    switch (op) {
      case kPm4Nop:
      case kPm4SetPredication:
      case kPm4IndexBufferSize:
        cmd.op = Pm4Op::Nop;
        break;
      // 驱动用独立包（而非寄存器写）设置的状态：值必须带出去，供 IR 跟踪
      case kPm4NumInstances:
        cmd.op = Pm4Op::Nop;
        if (body >= 1) cmd.a = p[0];
        break;
      case kPm4IndexType:
        cmd.op = Pm4Op::Nop;
        if (body >= 1) cmd.a = p[0] & 1u;
        break;
      case kPm4IndexBase:
        cmd.op = Pm4Op::Nop;
        if (body >= 2) cmd.a = Pair64(p);
        break;
      case kPm4ContextControl:
      case kPm4ClearState:
        cmd.op = Pm4Op::State;
        break;

      case kPm4DrawIndex2:
        if (body >= 5) {
          cmd.op = Pm4Op::DrawIndex;
          cmd.a = p[3];                                            // index_count
          cmd.b = Pair64(p + 1) & ~UINT64_C(0x1);                   // index_base[39:1]
          cmd.c = p[4];                                            // draw_initiator
        }
        break;
      case kPm4DrawIndexAuto:
        if (body >= 2) {
          cmd.op = Pm4Op::DrawIndex;
          cmd.a = p[0];
          cmd.b = 0;
          cmd.c = p[1];
        }
        break;
      case kPm4DrawIndexOffset2:
        if (body >= 4) {
          // body = [max_size, index_offset, index_count, draw_initiator]
          cmd.op = Pm4Op::DrawIndex;
          cmd.a = p[2];  // index_count
          cmd.b = p[1];  // index_offset（first_index 的 PM4 来源）
          cmd.c = p[3];
        }
        break;
      case kPm4DrawIndirect:
      case kPm4DrawIndexIndirect:
      case kPm4DrawIndirectMulti:
      case kPm4DrawIndexIndirectMulti:
      case kPm4DrawIndirectCountMulti:
      case kPm4DrawIndexIndirectCountMulti:
        if (body >= 2) {
          cmd.op = Pm4Op::DrawIndirect;
          cmd.a = Pair64(p);                                        // 参数缓冲 GPU 地址
          if (body >= 4) cmd.b = p[2];
        }
        break;

      case kPm4DispatchDirect:
        if (body >= 3) {
          cmd.op = Pm4Op::Dispatch;
          cmd.a = p[0];
          cmd.b = p[1];
          cmd.c = p[2];
        }
        break;
      case kPm4DispatchIndirect:
        if (body >= 2) {
          cmd.op = Pm4Op::DispatchIndirect;
          cmd.a = Pair64(p);
        }
        break;

      case kPm4SetConfigReg:
      case kPm4SetContextReg:
      case kPm4SetShReg:
      case kPm4SetUconfigReg:
      case kPm4SetQueueReg:
        if (body >= 2) {
          cmd.op = Pm4Op::SetRegisters;
          cmd.reg_base = p[0];
          cmd.values.assign(p + 1, p + body);
        }
        break;

      case kPm4EventWrite:
      case kPm4OcclusionQuery:
        cmd.op = Pm4Op::Event;
        cmd.a = body >= 1 ? p[0] : 0;
        break;
      case kPm4EventWriteEop:
      case kPm4ReleaseMem:
      case kPm4EventWriteEos:
        cmd.op = Pm4Op::Fence;
        if (body >= 3) {
          cmd.a = static_cast<uint64_t>(p[1]) | (static_cast<uint64_t>(p[2] & 0xFFFF) << 32);
          cmd.b = body >= 4 ? p[3] : 0;
        }
        break;
      case kPm4WaitRegMem:
      case kPm4MemSemaphore:
      case kPm4AcquireMem:
        cmd.op = body >= 2 && op == kPm4AcquireMem ? Pm4Op::Barrier : Pm4Op::Wait;
        cmd.a = body >= 2 ? Pair64(p) : 0;
        break;
      case kPm4SurfaceSync:
        cmd.op = Pm4Op::Barrier;
        cmd.a = body >= 2 ? Pair64(p) : 0;
        break;
      case kPm4IndirectBuffer:
        if (body >= 3) {
          cmd.op = Pm4Op::IndirectBuffer;
          cmd.a = static_cast<uint64_t>(p[0]) | ((static_cast<uint64_t>(p[1] & 0xFFFF)) << 32);
          cmd.b = p[2] & 0xFFFFF;
          cmd.c = p[2];
        }
        break;
      case kPm4WriteData:
      case kPm4CopyData:
      case kPm4CondExec:
        cmd.op = Pm4Op::Nop;
        break;
      default:
        cmd.op = Pm4Op::Unknown;
        break;
    }

    out.commands.push_back(std::move(cmd));
    pos += 1 + body;
  }

  // 统计在解析完成后统一计算，避免 move 后读取命令字段。
  const size_t skipped = out.stats.skipped;
  out.stats = {};
  out.stats.skipped = skipped;
  for (const auto& c : out.commands) {
    if (c.packet_type == 0) out.stats.type0++;
    if (c.packet_type == 3) out.stats.type3++;
    switch (c.op) {
      case Pm4Op::DrawIndex:
      case Pm4Op::DrawIndirect: out.stats.draws++; break;
      case Pm4Op::Dispatch:
      case Pm4Op::DispatchIndirect: out.stats.dispatches++; break;
      case Pm4Op::SetRegister:
      case Pm4Op::SetRegisters: out.stats.reg_writes += c.values.size() ? c.values.size() : 1; break;
      case Pm4Op::Event: out.stats.events++; break;
      case Pm4Op::Fence: out.stats.fences++; break;
      case Pm4Op::Wait: out.stats.waits++; break;
      case Pm4Op::Barrier: out.stats.barriers++; break;
      case Pm4Op::IndirectBuffer: out.stats.indirect++; break;
      default: break;
    }
  }
  out.stats.packets = out.stats.type0 + out.stats.type3 + out.stats.skipped;
  out.words_consumed = pos;
  return out;
}

}  // namespace divaft
