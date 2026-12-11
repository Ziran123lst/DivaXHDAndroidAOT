// divax-port — Vulkan 命令结构 + AGM/IPC 序列化
// 把后端无关 GfxIR 翻译成「结构化的 vkCmd* 调用」，不依赖 vulkan.h/ICD，
// 因此可以本机验证命令序列与参数。真正分派时把这些结构逐条转成 vkCmd* 即可。
//
// AGM（Android GPU Manager）路径：guest 侧把 Vulkan 命令序列化成 IPC 字节流交给
// host GPU service。SerializeVulkan/DeserializeVulkan 实现这一层的稳定线格式。
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "divaft/divax_gfx_ir.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace divaft {

// ── 结构化 Vulkan 命令（对应真实 vkCmd* 函数） ──────────────────────────────
enum class VkCmd : uint8_t {
  Nop = 0,
  BindPipeline,          // vkCmdBindPipeline(bind_point, pipeline)
  BindIndexBuffer,       // vkCmdBindIndexBuffer(buffer, offset, index_type)
  SetViewport,           // vkCmdSetViewport(x,y,w,h,min_depth,max_depth)
  SetScissor,            // vkCmdSetScissor(x,y,w,h)
  PushConstants,         // vkCmdPushConstants(data)
  DrawIndexed,           // vkCmdDrawIndexed(index_count, instance_count, first_index,
                         //                  vertex_offset, first_instance)
  Draw,                  // vkCmdDraw(vertex_count, instance_count, first_vertex, first_instance)
  DrawIndexedIndirect,   // vkCmdDrawIndexedIndirect(buffer, offset, draw_count, stride)
  DrawIndirect,          // vkCmdDrawIndirect(buffer, offset, draw_count, stride)
  Dispatch,              // vkCmdDispatch(group_x, group_y, group_z)
  DispatchIndirect,      // vkCmdDispatchIndirect(buffer, offset)
  PipelineBarrier,       // vkCmdPipelineBarrier(src_stage, dst_stage, src_access, dst_access)
  WriteTimestamp,        // vkCmdWriteTimestamp(stage, query_slot)
  SetEvent,              // vkCmdSetEvent(event_address)
  ResetEvent,            // vkCmdResetEvent(event_address)
  CopyBuffer,            // vkCmdCopyBuffer(src, dst, size)
};

const char* VkCmdName(VkCmd cmd);

// Vulkan 常量数值子集（取自 Vulkan 1.0 spec，避免包含 vulkan.h）。
enum : uint32_t {
  kVkPipelineBindGraphics = 0,
  kVkPipelineBindCompute = 1,
  kVkIndexTypeUint16 = 0,
  kVkIndexTypeUint32 = 1,
  kVkStageTopOfPipe = 0x00000001u,
  kVkStageVertexInput = 0x00000004u,
  kVkStageTransfer = 0x00000400u,
  kVkStageAllCommands = 0x00010000u,
  kVkAccessMemoryRead = 0x00000001u,
  kVkAccessMemoryWrite = 0x00000002u,
};

// 单条结构化命令。字段按语义分组，对具体 cmd 无意义的字段保持默认。
struct VkCommand {
  VkCmd cmd = VkCmd::Nop;

  uint32_t bind_point = 0;
  uint64_t pipeline = 0;            // pipeline_key（符号句柄）

  uint64_t buffer_address = 0;      // 索引/间接参数缓冲 GPU 地址
  uint32_t buffer_offset = 0;
  uint32_t index_type = kVkIndexTypeUint16;

  float x = 0, y = 0, width = 0, height = 0;
  float min_depth = 0, max_depth = 1;

  uint32_t index_count = 0, instance_count = 1, first_index = 0;
  int32_t vertex_offset = 0;
  uint32_t first_instance = 0, vertex_count = 0, first_vertex = 0;

  uint32_t draw_count = 1, draw_stride = 0;
  uint32_t group_x = 0, group_y = 0, group_z = 0;

  uint32_t src_stage = 0, dst_stage = 0;
  uint32_t src_access = 0, dst_access = 0;
  uint32_t stage = 0, query_slot = 0;

  uint64_t event_address = 0;
  uint64_t src_address = 0, dst_address = 0, copy_size = 0;

  std::vector<uint8_t> data;         // PushConstants 内联数据
  const char* name = "";
};

struct VulkanCommandBuffer {
  std::vector<VkCommand> commands;
  struct Stats {
    size_t draws = 0, dispatches = 0, binds = 0;
    size_t barriers = 0, events = 0, state = 0, other = 0;
  } stats;
};

// GfxIR → 结构化 Vulkan 命令流。
VulkanCommandBuffer GfxIrToVulkan(const GfxIrProgram& ir);

// ── AGM/IPC 线格式 ──────────────────────────────────────────────────────────
// 布局：
//   magic(4)='VKCD' | version(2) | reserved(2) | count(4) = 12 字节头
//   每条命令：cmd(1) | flags(1) | payload_size(2) | payload(payload_size 字节)
// payload 按 cmd 类型使用固定小端布局（PushConstants 为变长），便于对齐与校验。
// 返回 false 表示输出参数未通过校验（如命令类型非法、payload 过大）。
bool SerializeVulkan(const VulkanCommandBuffer& cb, std::vector<uint8_t>& out,
                     const char** err = nullptr);

// 反序列化。返回 false 表示字节流损坏/截断/含未知命令（err 给出原因，可为 nullptr）。
bool DeserializeVulkan(const uint8_t* data, size_t size, VulkanCommandBuffer& out,
                       const char** err = nullptr);

}  // namespace divaft
