// divax-port — GfxIR → Vulkan 命令结构 + AGM/IPC 线格式实现
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/divax_vulkan_cmd.h"

#include <cstring>
#include <limits>

namespace divaft {
namespace {

const char* CmdName(VkCmd c) {
  switch (c) {
    case VkCmd::Nop: return "Nop";
    case VkCmd::BindPipeline: return "BindPipeline";
    case VkCmd::BindIndexBuffer: return "BindIndexBuffer";
    case VkCmd::SetViewport: return "SetViewport";
    case VkCmd::SetScissor: return "SetScissor";
    case VkCmd::PushConstants: return "PushConstants";
    case VkCmd::DrawIndexed: return "DrawIndexed";
    case VkCmd::Draw: return "Draw";
    case VkCmd::DrawIndexedIndirect: return "DrawIndexedIndirect";
    case VkCmd::DrawIndirect: return "DrawIndirect";
    case VkCmd::Dispatch: return "Dispatch";
    case VkCmd::DispatchIndirect: return "DispatchIndirect";
    case VkCmd::PipelineBarrier: return "PipelineBarrier";
    case VkCmd::WriteTimestamp: return "WriteTimestamp";
    case VkCmd::SetEvent: return "SetEvent";
    case VkCmd::ResetEvent: return "ResetEvent";
    case VkCmd::CopyBuffer: return "CopyBuffer";
  }
  return "?";
}

// IR 的后端无关阶段/访问位 → Vulkan 常量位。
uint32_t MapStage(uint32_t ir) {
  uint32_t v = 0;
  if (ir & 0x01) v |= kVkStageAllCommands;
  if (ir & 0x02) v |= kVkStageVertexInput;
  if (ir & 0x04) v |= kVkStageTransfer;
  return v;
}
uint32_t MapAccess(uint32_t ir) {
  uint32_t v = 0;
  if (ir & 0x01) v |= kVkAccessMemoryRead;
  if (ir & 0x02) v |= kVkAccessMemoryWrite;
  return v;
}

// ── 小端线格式辅助 ──────────────────────────────────────────────────────────
void PutU32(std::vector<uint8_t>& b, uint32_t v) {
  b.push_back(static_cast<uint8_t>(v));
  b.push_back(static_cast<uint8_t>(v >> 8));
  b.push_back(static_cast<uint8_t>(v >> 16));
  b.push_back(static_cast<uint8_t>(v >> 24));
}
void PutU64(std::vector<uint8_t>& b, uint64_t v) {
  PutU32(b, static_cast<uint32_t>(v));
  PutU32(b, static_cast<uint32_t>(v >> 32));
}
void PutF32(std::vector<uint8_t>& b, float f) {
  uint32_t bits;
  std::memcpy(&bits, &f, sizeof(bits));
  PutU32(b, bits);
}

bool GetU32(const uint8_t* p, size_t size, size_t& off, uint32_t& v) {
  if (off + 4 > size) return false;
  v = static_cast<uint32_t>(p[off]) | (static_cast<uint32_t>(p[off + 1]) << 8) |
      (static_cast<uint32_t>(p[off + 2]) << 16) | (static_cast<uint32_t>(p[off + 3]) << 24);
  off += 4;
  return true;
}
bool GetU64(const uint8_t* p, size_t size, size_t& off, uint64_t& v) {
  uint32_t lo, hi;
  if (!GetU32(p, size, off, lo) || !GetU32(p, size, off, hi)) return false;
  v = static_cast<uint64_t>(lo) | (static_cast<uint64_t>(hi) << 32);
  return true;
}
bool GetF32(const uint8_t* p, size_t size, size_t& off, float& f) {
  uint32_t bits;
  if (!GetU32(p, size, off, bits)) return false;
  std::memcpy(&f, &bits, sizeof(f));
  return true;
}

constexpr uint32_t kMagic = 0x564B4344u;  // 'VKCD'
constexpr uint16_t kVersion = 1;

// 每种固定布局命令的 payload 字节数（PushConstants 变长，Nop 为 0）。
size_t FixedPayloadSize(VkCmd c) {
  switch (c) {
    case VkCmd::Nop: return 0;
    case VkCmd::BindPipeline: return 12;                 // u32 + u64
    case VkCmd::BindIndexBuffer: return 16;              // u64 + u32 + u32
    case VkCmd::SetViewport: return 24;                  // 6 float
    case VkCmd::SetScissor: return 16;                   // 4 float
    case VkCmd::DrawIndexed: return 20;                  // 5 u32
    case VkCmd::Draw: return 16;                         // 4 u32
    case VkCmd::DrawIndexedIndirect:
    case VkCmd::DrawIndirect: return 20;                 // u64 + 3 u32
    case VkCmd::Dispatch: return 12;                     // 3 u32
    case VkCmd::DispatchIndirect: return 12;             // u64 + u32
    case VkCmd::PipelineBarrier: return 16;              // 4 u32
    case VkCmd::WriteTimestamp: return 8;                // 2 u32
    case VkCmd::SetEvent:
    case VkCmd::ResetEvent: return 8;                    // u64
    case VkCmd::CopyBuffer: return 24;                   // 3 u64
    case VkCmd::PushConstants: return 0;                 // 变长
  }
  return 0;
}

}  // namespace

const char* VkCmdName(VkCmd cmd) { return CmdName(cmd); }

VulkanCommandBuffer GfxIrToVulkan(const GfxIrProgram& ir) {
  VulkanCommandBuffer out;
  auto emit = [&](VkCommand c) {
    c.name = VkCmdName(c.cmd);
    out.commands.push_back(std::move(c));
  };

  for (const auto& g : ir.ops) {
    VkCommand c;
    switch (g.op) {
      case GfxIrOp::DrawIndexed:
        c.cmd = VkCmd::DrawIndexed;
        c.index_count = g.index_count;
        c.instance_count = g.instance_count;
        c.first_index = g.first_index;
        c.vertex_offset = g.vertex_offset;
        c.first_instance = g.first_instance;
        out.stats.draws++;
        break;
      case GfxIrOp::Draw:
        c.cmd = VkCmd::Draw;
        c.vertex_count = g.vertex_count;
        c.instance_count = g.instance_count;
        c.first_vertex = g.first_vertex;
        c.first_instance = g.first_instance;
        out.stats.draws++;
        break;
      case GfxIrOp::DrawIndexedIndirect:
        c.cmd = VkCmd::DrawIndexedIndirect;
        c.buffer_address = g.indirect_address;
        c.draw_count = g.draw_count ? g.draw_count : 1;
        c.draw_stride = g.draw_stride;
        out.stats.draws++;
        break;
      case GfxIrOp::DrawIndirect:
        c.cmd = VkCmd::DrawIndirect;
        c.buffer_address = g.indirect_address;
        c.draw_count = g.draw_count ? g.draw_count : 1;
        c.draw_stride = g.draw_stride;
        out.stats.draws++;
        break;
      case GfxIrOp::Dispatch:
        c.cmd = VkCmd::Dispatch;
        c.group_x = g.group_x; c.group_y = g.group_y; c.group_z = g.group_z;
        out.stats.dispatches++;
        break;
      case GfxIrOp::DispatchIndirect:
        c.cmd = VkCmd::DispatchIndirect;
        c.buffer_address = g.indirect_address;
        out.stats.dispatches++;
        break;
      case GfxIrOp::BindGraphicsPipeline:
        c.cmd = VkCmd::BindPipeline;
        c.bind_point = kVkPipelineBindGraphics;
        c.pipeline = g.pipeline_key;
        out.stats.binds++;
        break;
      case GfxIrOp::BindComputePipeline:
        c.cmd = VkCmd::BindPipeline;
        c.bind_point = kVkPipelineBindCompute;
        c.pipeline = g.pipeline_key;
        out.stats.binds++;
        break;
      case GfxIrOp::BindIndexBuffer:
        c.cmd = VkCmd::BindIndexBuffer;
        c.buffer_address = g.index_buffer_address;
        c.index_type = g.index_type == GfxIndexType::kUint32 ? kVkIndexTypeUint32
                                                             : kVkIndexTypeUint16;
        out.stats.binds++;
        break;
      case GfxIrOp::SetViewport:
        c.cmd = VkCmd::SetViewport;
        c.x = g.x; c.y = g.y; c.width = g.width; c.height = g.height;
        c.min_depth = g.min_depth; c.max_depth = g.max_depth;
        out.stats.state++;
        break;
      case GfxIrOp::SetScissor:
        c.cmd = VkCmd::SetScissor;
        c.x = g.x; c.y = g.y; c.width = g.width; c.height = g.height;
        out.stats.state++;
        break;
      case GfxIrOp::PushConstants:
        c.cmd = VkCmd::PushConstants;
        c.data = g.data;
        out.stats.other++;
        break;
      case GfxIrOp::PipelineBarrier:
        c.cmd = VkCmd::PipelineBarrier;
        c.src_stage = MapStage(g.src_stage);
        c.dst_stage = MapStage(g.dst_stage);
        c.src_access = MapAccess(g.src_access);
        c.dst_access = MapAccess(g.dst_access);
        out.stats.barriers++;
        break;
      case GfxIrOp::WriteTimestamp:
        c.cmd = VkCmd::WriteTimestamp;
        c.stage = kVkStageTopOfPipe;
        c.query_slot = g.query_slot;
        out.stats.events++;
        break;
      case GfxIrOp::SetEvent:
        c.cmd = VkCmd::SetEvent;
        c.event_address = g.event_address;
        out.stats.events++;
        break;
      case GfxIrOp::ResetEvent:
        c.cmd = VkCmd::ResetEvent;
        c.event_address = g.event_address;
        out.stats.events++;
        break;
      case GfxIrOp::CopyBuffer:
        c.cmd = VkCmd::CopyBuffer;
        c.src_address = g.index_buffer_address;  // 由 IR 的 index_buffer_address 承载源
        c.copy_size = g.data.size();
        out.stats.other++;
        break;
      case GfxIrOp::Nop:
      case GfxIrOp::Unknown:
        continue;  // 不发射到 Vulkan 命令流
    }
    emit(c);
  }
  return out;
}

bool SerializeVulkan(const VulkanCommandBuffer& cb, std::vector<uint8_t>& out,
                     const char** err) {
  out.clear();
  PutU32(out, kMagic);
  PutU32(out, kVersion);  // version(2) + reserved(2) 合并为 4 字节，低 16 位为版本
  if (cb.commands.size() > std::numeric_limits<uint32_t>::max()) {
    if (err) *err = "too many commands";
    return false;
  }
  PutU32(out, static_cast<uint32_t>(cb.commands.size()));

  for (const auto& c : cb.commands) {
    std::vector<uint8_t> payload;
    switch (c.cmd) {
      case VkCmd::Nop: break;
      case VkCmd::BindPipeline:
        PutU32(payload, c.bind_point); PutU64(payload, c.pipeline); break;
      case VkCmd::BindIndexBuffer:
        PutU64(payload, c.buffer_address); PutU32(payload, c.buffer_offset);
        PutU32(payload, c.index_type); break;
      case VkCmd::SetViewport:
        PutF32(payload, c.x); PutF32(payload, c.y);
        PutF32(payload, c.width); PutF32(payload, c.height);
        PutF32(payload, c.min_depth); PutF32(payload, c.max_depth); break;
      case VkCmd::SetScissor:
        PutF32(payload, c.x); PutF32(payload, c.y);
        PutF32(payload, c.width); PutF32(payload, c.height); break;
      case VkCmd::PushConstants:
        payload = c.data; break;
      case VkCmd::DrawIndexed:
        PutU32(payload, c.index_count); PutU32(payload, c.instance_count);
        PutU32(payload, c.first_index); PutU32(payload, static_cast<uint32_t>(c.vertex_offset));
        PutU32(payload, c.first_instance); break;
      case VkCmd::Draw:
        PutU32(payload, c.vertex_count); PutU32(payload, c.instance_count);
        PutU32(payload, c.first_vertex); PutU32(payload, c.first_instance); break;
      case VkCmd::DrawIndexedIndirect:
      case VkCmd::DrawIndirect:
        PutU64(payload, c.buffer_address); PutU32(payload, c.buffer_offset);
        PutU32(payload, c.draw_count); PutU32(payload, c.draw_stride); break;
      case VkCmd::Dispatch:
        PutU32(payload, c.group_x); PutU32(payload, c.group_y);
        PutU32(payload, c.group_z); break;
      case VkCmd::DispatchIndirect:
        PutU64(payload, c.buffer_address); PutU32(payload, c.buffer_offset); break;
      case VkCmd::PipelineBarrier:
        PutU32(payload, c.src_stage); PutU32(payload, c.dst_stage);
        PutU32(payload, c.src_access); PutU32(payload, c.dst_access); break;
      case VkCmd::WriteTimestamp:
        PutU32(payload, c.stage); PutU32(payload, c.query_slot); break;
      case VkCmd::SetEvent:
      case VkCmd::ResetEvent:
        PutU64(payload, c.event_address); break;
      case VkCmd::CopyBuffer:
        PutU64(payload, c.src_address); PutU64(payload, c.dst_address);
        PutU64(payload, c.copy_size); break;
    }
    if (payload.size() > std::numeric_limits<uint16_t>::max()) {
      if (err) *err = "payload too large";
      return false;
    }
    out.push_back(static_cast<uint8_t>(c.cmd));
    out.push_back(0);  // flags/reserved
    const uint16_t psz = static_cast<uint16_t>(payload.size());
    out.push_back(static_cast<uint8_t>(psz));
    out.push_back(static_cast<uint8_t>(psz >> 8));
    out.insert(out.end(), payload.begin(), payload.end());
  }
  (void)kVersion;
  return true;
}

bool DeserializeVulkan(const uint8_t* data, size_t size, VulkanCommandBuffer& out,
                       const char** err) {
  out = {};
  if (!data || size < 12) {
    if (err) *err = "short header";
    return false;
  }
  size_t off = 0;
  uint32_t magic, version_word, count;
  if (!GetU32(data, size, off, magic) || !GetU32(data, size, off, version_word) ||
      !GetU32(data, size, off, count)) {
    if (err) *err = "bad header";
    return false;
  }
  if (magic != kMagic) {
    if (err) *err = "bad magic";
    return false;
  }
  const uint16_t version = static_cast<uint16_t>(version_word);
  if (version != kVersion) {
    if (err) *err = "bad version";
    return false;
  }
  if (count > (size - off) / 4) {
    if (err) *err = "implausible count";
    return false;
  }

  for (uint32_t i = 0; i < count; ++i) {
    if (off + 4 > size) {
      if (err) *err = "short command header";
      return false;
    }
    const VkCmd cmd = static_cast<VkCmd>(data[off]);
    ++off;  // cmd
    ++off;  // flags/reserved
    const uint16_t psz = static_cast<uint16_t>(data[off]) |
                         (static_cast<uint16_t>(data[off + 1]) << 8);
    off += 2;
    if (off + psz > size) {
      if (err) *err = "short payload";
      return false;
    }
    if (static_cast<uint8_t>(cmd) > static_cast<uint8_t>(VkCmd::CopyBuffer)) {
      if (err) *err = "unknown command";
      return false;
    }
    if (cmd != VkCmd::PushConstants && psz != FixedPayloadSize(cmd)) {
      if (err) *err = "bad payload size";
      return false;
    }

    VkCommand c;
    c.cmd = cmd;
    c.name = VkCmdName(cmd);
    size_t p = off;
    const uint8_t* d = data;
    switch (cmd) {
      case VkCmd::Nop: break;
      case VkCmd::BindPipeline:
        GetU32(d, size, p, c.bind_point); GetU64(d, size, p, c.pipeline); break;
      case VkCmd::BindIndexBuffer:
        GetU64(d, size, p, c.buffer_address); GetU32(d, size, p, c.buffer_offset);
        GetU32(d, size, p, c.index_type); break;
      case VkCmd::SetViewport:
        GetF32(d, size, p, c.x); GetF32(d, size, p, c.y);
        GetF32(d, size, p, c.width); GetF32(d, size, p, c.height);
        GetF32(d, size, p, c.min_depth); GetF32(d, size, p, c.max_depth); break;
      case VkCmd::SetScissor:
        GetF32(d, size, p, c.x); GetF32(d, size, p, c.y);
        GetF32(d, size, p, c.width); GetF32(d, size, p, c.height); break;
      case VkCmd::PushConstants:
        c.data.assign(data + off, data + off + psz); break;
      case VkCmd::DrawIndexed: {
        uint32_t vo;
        GetU32(d, size, p, c.index_count); GetU32(d, size, p, c.instance_count);
        GetU32(d, size, p, c.first_index); GetU32(d, size, p, vo);
        GetU32(d, size, p, c.first_instance);
        c.vertex_offset = static_cast<int32_t>(vo);
        break;
      }
      case VkCmd::Draw:
        GetU32(d, size, p, c.vertex_count); GetU32(d, size, p, c.instance_count);
        GetU32(d, size, p, c.first_vertex); GetU32(d, size, p, c.first_instance); break;
      case VkCmd::DrawIndexedIndirect:
      case VkCmd::DrawIndirect:
        GetU64(d, size, p, c.buffer_address); GetU32(d, size, p, c.buffer_offset);
        GetU32(d, size, p, c.draw_count); GetU32(d, size, p, c.draw_stride); break;
      case VkCmd::Dispatch:
        GetU32(d, size, p, c.group_x); GetU32(d, size, p, c.group_y);
        GetU32(d, size, p, c.group_z); break;
      case VkCmd::DispatchIndirect:
        GetU64(d, size, p, c.buffer_address); GetU32(d, size, p, c.buffer_offset); break;
      case VkCmd::PipelineBarrier:
        GetU32(d, size, p, c.src_stage); GetU32(d, size, p, c.dst_stage);
        GetU32(d, size, p, c.src_access); GetU32(d, size, p, c.dst_access); break;
      case VkCmd::WriteTimestamp:
        GetU32(d, size, p, c.stage); GetU32(d, size, p, c.query_slot); break;
      case VkCmd::SetEvent:
      case VkCmd::ResetEvent:
        GetU64(d, size, p, c.event_address); break;
      case VkCmd::CopyBuffer:
        GetU64(d, size, p, c.src_address); GetU64(d, size, p, c.dst_address);
        GetU64(d, size, p, c.copy_size); break;
    }
    off += psz;
    out.commands.push_back(std::move(c));
  }

  for (const auto& c : out.commands) {
    switch (c.cmd) {
      case VkCmd::DrawIndexed:
      case VkCmd::Draw:
      case VkCmd::DrawIndexedIndirect:
      case VkCmd::DrawIndirect: out.stats.draws++; break;
      case VkCmd::Dispatch:
      case VkCmd::DispatchIndirect: out.stats.dispatches++; break;
      case VkCmd::BindPipeline:
      case VkCmd::BindIndexBuffer: out.stats.binds++; break;
      case VkCmd::PipelineBarrier: out.stats.barriers++; break;
      case VkCmd::WriteTimestamp:
      case VkCmd::SetEvent:
      case VkCmd::ResetEvent: out.stats.events++; break;
      case VkCmd::SetViewport:
      case VkCmd::SetScissor: out.stats.state++; break;
      default: out.stats.other++; break;
    }
  }
  return true;
}

}  // namespace divaft
