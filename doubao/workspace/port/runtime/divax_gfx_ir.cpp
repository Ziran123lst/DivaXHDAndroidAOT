// divax-port — PM4 → 后端无关 GfxIR 翻译实现
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/divax_gfx_ir.h"

#include <cstring>

namespace divaft {
namespace {

// 示例寄存器偏移（符号化约定；真实接入须按目标 GFX IP 替换）。
// 这些值只用于本机验证翻译逻辑，不代表任何真实硬件寄存器地址。
constexpr uint32_t kRegNumInstances = 0x028C;
constexpr uint32_t kRegIndexType = 0x028E;
constexpr uint32_t kRegIndexBaseLo = 0x0290;
constexpr uint32_t kRegIndexBaseHi = 0x0291;
constexpr uint32_t kRegViewport0 = 0x02B0;
constexpr uint32_t kRegScissor0 = 0x02C0;
constexpr uint32_t kRegPipelineHandle = 0x0100;

// 屏障的后端无关阶段/访问位标签（与 Vulkan 常量的映射在 divax_vulkan_cmd.cpp）。
constexpr uint32_t kStageAllCommands = 0x01;
constexpr uint32_t kStageVertexInput = 0x02;
constexpr uint32_t kStageCopy = 0x04;
constexpr uint32_t kAccessMemoryRead = 0x01;
constexpr uint32_t kAccessMemoryWrite = 0x02;

float AsFloat(uint32_t bits) {
  float f;
  std::memcpy(&f, &bits, sizeof(f));
  return f;
}

const char* OpName(GfxIrOp op) {
  switch (op) {
    case GfxIrOp::Nop: return "Nop";
    case GfxIrOp::DrawIndexed: return "DrawIndexed";
    case GfxIrOp::Draw: return "Draw";
    case GfxIrOp::DrawIndexedIndirect: return "DrawIndexedIndirect";
    case GfxIrOp::DrawIndirect: return "DrawIndirect";
    case GfxIrOp::Dispatch: return "Dispatch";
    case GfxIrOp::DispatchIndirect: return "DispatchIndirect";
    case GfxIrOp::BindGraphicsPipeline: return "BindGraphicsPipeline";
    case GfxIrOp::BindComputePipeline: return "BindComputePipeline";
    case GfxIrOp::BindIndexBuffer: return "BindIndexBuffer";
    case GfxIrOp::SetViewport: return "SetViewport";
    case GfxIrOp::SetScissor: return "SetScissor";
    case GfxIrOp::PushConstants: return "PushConstants";
    case GfxIrOp::PipelineBarrier: return "PipelineBarrier";
    case GfxIrOp::WriteTimestamp: return "WriteTimestamp";
    case GfxIrOp::SetEvent: return "SetEvent";
    case GfxIrOp::ResetEvent: return "ResetEvent";
    case GfxIrOp::CopyBuffer: return "CopyBuffer";
    case GfxIrOp::Unknown: return "Unknown";
  }
  return "?";
}

}  // namespace

const char* GfxIrOpName(GfxIrOp op) { return OpName(op); }

GfxRegisterMap GfxRegisterMap::Default() {
  GfxRegisterMap m;
  constexpr uint32_t kType0 = 0;
  constexpr uint32_t kType3 = 3;
  m.Add(kType0, kRegNumInstances, GfxRegSemantic::NumInstances);
  m.Add(kType0, kRegIndexType, GfxRegSemantic::IndexType);
  m.Add(kType0, kRegIndexBaseLo, GfxRegSemantic::IndexBaseLo);
  m.Add(kType0, kRegIndexBaseHi, GfxRegSemantic::IndexBaseHi);
  m.Add(kType0, kRegViewport0, GfxRegSemantic::Viewport0);
  m.Add(kType0, kRegScissor0, GfxRegSemantic::Scissor0);
  m.Add(kType3, kRegPipelineHandle, GfxRegSemantic::PipelineHandle);
  return m;
}

bool GfxStateTracker::Apply(const Pm4Command& cmd, const GfxRegisterMap& map) {
  if (cmd.op != Pm4Op::SetRegisters && cmd.op != Pm4Op::SetRegister) return false;
  const GfxRegSemantic sem = map.Lookup(cmd.packet_type, cmd.reg_base);
  if (sem == GfxRegSemantic::Unknown) return false;

  // 单值语义：只取第一个值；多值语义按连续寄存器布局消费。
  const auto at = [&](size_t i) -> uint32_t { return i < cmd.values.size() ? cmd.values[i] : 0u; };

  switch (sem) {
    case GfxRegSemantic::NumInstances:
      if (!cmd.values.empty()) num_instances = at(0);
      break;
    case GfxRegSemantic::IndexType:
      if (!cmd.values.empty()) index_type = at(0) == 1 ? GfxIndexType::kUint32 : GfxIndexType::kUint16;
      break;
    case GfxRegSemantic::IndexBaseLo:
      index_base = (index_base & ~UINT64_C(0xFFFFFFFF)) | at(0);
      break;
    case GfxRegSemantic::IndexBaseHi:
      index_base = (index_base & UINT64_C(0xFFFFFFFF)) | (static_cast<uint64_t>(at(0) & 0xFF) << 32);
      break;
    case GfxRegSemantic::Viewport0:
      for (int i = 0; i < 4 && i < static_cast<int>(cmd.values.size()); ++i)
        viewport[i] = AsFloat(at(static_cast<size_t>(i)));
      break;
    case GfxRegSemantic::Scissor0:
      for (int i = 0; i < 4 && i < static_cast<int>(cmd.values.size()); ++i)
        scissor[i] = AsFloat(at(static_cast<size_t>(i)));
      break;
    case GfxRegSemantic::PipelineHandle:
      if (!cmd.values.empty()) pipeline_key = at(0);
      break;
    default:
      return false;
  }
  return true;
}

GfxIrProgram Pm4ToGfxIr(const Pm4CommandList& pm4, const GfxRegisterMap* map_ptr) {
  static const GfxRegisterMap kDefaultMap = GfxRegisterMap::Default();
  const GfxRegisterMap& map = map_ptr ? *map_ptr : kDefaultMap;

  GfxIrProgram out;
  GfxStateTracker st;

  auto emit = [&](GfxIrCommand c) {
    c.name = GfxIrOpName(c.op);
    out.ops.push_back(std::move(c));
  };

  for (const auto& p : pm4.commands) {
    // 驱动用独立包设置的状态（实例数 / 索引宽度 / 索引基址）在这里消费，不物化成 IR 命令
    if (p.packet_type == 3 &&
        (p.opcode == kPm4NumInstances || p.opcode == kPm4IndexType || p.opcode == kPm4IndexBase)) {
      if (p.opcode == kPm4NumInstances) {
        st.num_instances = p.a ? static_cast<uint32_t>(p.a) : 1;
      } else if (p.opcode == kPm4IndexType) {
        st.index_type = p.a ? GfxIndexType::kUint32 : GfxIndexType::kUint16;
      } else {
        st.index_base = p.a;
      }
      continue;
    }

    switch (p.op) {
      case Pm4Op::DrawIndex: {
        GfxIrCommand c;
        c.src_opcode = p.opcode;
        if (p.opcode == kPm4DrawIndexAuto) {
          // IT_DRAW_INDEX_AUTO：顶点按顺序取，没有索引缓冲 → 非索引绘制
          c.op = GfxIrOp::Draw;
          c.vertex_count = static_cast<uint32_t>(p.a);
        } else {
          c.op = GfxIrOp::DrawIndexed;
          c.index_count = static_cast<uint32_t>(p.a);
          if (p.opcode == kPm4DrawIndexOffset2) {
            // 索引基址来自此前的 IndexBase 状态，包内只有偏移
            c.index_buffer_address = st.index_base;
            c.first_index = static_cast<uint32_t>(p.b);
          } else {
            c.index_buffer_address = p.b;  // IT_DRAW_INDEX_2 的包内索引基址
          }
        }
        c.instance_count = st.num_instances;
        emit(c);
        out.stats.draws++;
        break;
      }
      case Pm4Op::DrawIndirect: {
        GfxIrCommand c;
        c.op = GfxIrOp::DrawIndexedIndirect;
        c.src_opcode = p.opcode;
        c.indirect_address = p.a;
        c.draw_count = static_cast<uint32_t>(p.b ? p.b : 1);
        c.instance_count = st.num_instances;
        emit(c);
        out.stats.draws++;
        break;
      }
      case Pm4Op::Dispatch: {
        GfxIrCommand c;
        c.op = GfxIrOp::Dispatch;
        c.src_opcode = p.opcode;
        c.group_x = static_cast<uint32_t>(p.a);
        c.group_y = static_cast<uint32_t>(p.b);
        c.group_z = static_cast<uint32_t>(p.c);
        emit(c);
        out.stats.dispatches++;
        break;
      }
      case Pm4Op::DispatchIndirect: {
        GfxIrCommand c;
        c.op = GfxIrOp::DispatchIndirect;
        c.src_opcode = p.opcode;
        c.indirect_address = p.a;
        emit(c);
        out.stats.dispatches++;
        break;
      }
      case Pm4Op::SetRegister:
      case Pm4Op::SetRegisters: {
        const bool hit = st.Apply(p, map);
        if (!hit) break;

        // 把「对后续绘制有影响」的少数寄存器物化为显式 IR 命令。
        const GfxRegSemantic sem = map.Lookup(p.packet_type, p.reg_base);
        if (sem == GfxRegSemantic::PipelineHandle) {
          GfxIrCommand c;
          c.op = p.shader_type == 1 ? GfxIrOp::BindComputePipeline : GfxIrOp::BindGraphicsPipeline;
          c.src_opcode = p.opcode;
          c.pipeline_key = st.pipeline_key;
          emit(c);
          out.stats.binds++;
          out.stats.reg_materialized++;
        } else if (sem == GfxRegSemantic::IndexType) {
          GfxIrCommand c;
          c.op = GfxIrOp::BindIndexBuffer;
          c.src_opcode = p.opcode;
          c.index_type = st.index_type;
          c.index_buffer_address = st.index_base;
          emit(c);
          out.stats.binds++;
          out.stats.reg_materialized++;
        } else if (sem == GfxRegSemantic::Viewport0) {
          GfxIrCommand c;
          c.op = GfxIrOp::SetViewport;
          c.x = st.viewport[0]; c.y = st.viewport[1];
          c.width = st.viewport[2]; c.height = st.viewport[3];
          emit(c);
          out.stats.reg_materialized++;
        } else if (sem == GfxRegSemantic::Scissor0) {
          GfxIrCommand c;
          c.op = GfxIrOp::SetScissor;
          c.x = st.scissor[0]; c.y = st.scissor[1];
          c.width = st.scissor[2]; c.height = st.scissor[3];
          emit(c);
          out.stats.reg_materialized++;
        }
        // NumInstances / IndexBaseLo / IndexBaseHi 只更新状态，在 draw 时体现。
        break;
      }
      case Pm4Op::Fence: {
        GfxIrCommand c;
        // EOP/ReleaseMem 写时间戳内存；EOS 更像事件信号。
        c.op = (p.opcode == kPm4EventWriteEop || p.opcode == kPm4ReleaseMem)
                   ? GfxIrOp::WriteTimestamp
                   : GfxIrOp::SetEvent;
        c.src_opcode = p.opcode;
        c.event_address = p.a;
        c.event_value = static_cast<uint32_t>(p.b);
        emit(c);
        out.stats.events++;
        break;
      }
      case Pm4Op::Wait:
      case Pm4Op::Barrier: {
        GfxIrCommand c;
        c.op = GfxIrOp::PipelineBarrier;
        c.src_opcode = p.opcode;
        // 保守的全命令屏障：src 为内存写，dst 为后续读。
        c.src_stage = kStageAllCommands;
        c.dst_stage = kStageAllCommands | kStageVertexInput | kStageCopy;
        c.src_access = kAccessMemoryWrite;
        c.dst_access = kAccessMemoryRead;
        emit(c);
        out.stats.barriers++;
        break;
      }
      case Pm4Op::IndirectBuffer:
        // IB 链需要读取 guest 内存递归展开，本层（只拿解析结果）不展开。
        // 明确记为 unsupported，由上层录制器递归后再次调用本函数处理。
        {
          GfxIrCommand c;
          c.op = GfxIrOp::Unknown;
          c.src_opcode = p.opcode;
          c.indirect_address = p.a;
          emit(c);
          out.stats.unsupported++;
        }
        break;
      case Pm4Op::Event: {
        GfxIrCommand c;
        c.op = GfxIrOp::SetEvent;
        c.src_opcode = p.opcode;
        c.event_value = static_cast<uint32_t>(p.a);
        emit(c);
        out.stats.events++;
        break;
      }
      case Pm4Op::State:
      case Pm4Op::Nop:
        break;  // 无直接 IR 对应（状态重置由管线对象管理）
      case Pm4Op::Unknown: {
        GfxIrCommand c;
        c.op = GfxIrOp::Unknown;
        c.src_opcode = p.opcode;
        emit(c);
        out.stats.unsupported++;
        break;
      }
    }
  }
  return out;
}

}  // namespace divaft
