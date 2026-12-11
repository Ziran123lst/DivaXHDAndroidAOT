// divaft — 结构化 VkCommand → 真实 vkCmd* 分派器实现。
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/vulkan_cmd_dispatch.h"

namespace divaft {

VulkanCommandDispatcher::VulkanCommandDispatcher(VkDevice device, VkCommandBuffer cb,
                                                 const VulkanDispatchResources& res)
    : device_(device), cb_(cb), res_(res) {}

void VulkanCommandDispatcher::Fail(const char* msg) {
  if (last_error_[0] == '\0') last_error_ = msg;  // 保留首个错误
  ++stats_.skipped;
}

bool VulkanCommandDispatcher::Dispatch(const VulkanCommandBuffer& commands, const char** err) {
  last_error_ = "";
  for (const auto& c : commands.commands) {
    Emit(c);
  }
  if (err) *err = stats_.skipped ? last_error_ : "";
  return stats_.skipped == 0;
}

// 每条命令翻译：成功返回 true，资源缺失返回 false（Fail 记账）。
bool VulkanCommandDispatcher::Emit(const VkCommand& c) {
  switch (c.cmd) {
    case VkCmd::Nop:
      return true;  // Nop 不产生 GPU 工作，也不计入统计

    case VkCmd::BindPipeline: {
      auto it = res_.pipelines.find(c.pipeline);
      if (it == res_.pipelines.end()) {
        Fail("BindPipeline: unknown pipeline_key");
        return false;
      }
      const auto& p = it->second;
      VkPipelineBindPoint bp = c.bind_point == kVkPipelineBindCompute
                                   ? VK_PIPELINE_BIND_POINT_COMPUTE
                                   : VK_PIPELINE_BIND_POINT_GRAPHICS;
      vkCmdBindPipeline(cb_, bp, p.pipeline);
      break;
    }

    case VkCmd::BindIndexBuffer: {
      auto it = res_.buffers.find(c.buffer_address);
      if (it == res_.buffers.end()) {
        Fail("BindIndexBuffer: unknown buffer_address");
        return false;
      }
      VkIndexType ity = c.index_type == kVkIndexTypeUint32 ? VK_INDEX_TYPE_UINT32
                                                            : VK_INDEX_TYPE_UINT16;
      vkCmdBindIndexBuffer(cb_, it->second, static_cast<VkDeviceSize>(c.buffer_offset), ity);
      break;
    }

    case VkCmd::SetViewport: {
      VkViewport vp{};
      vp.x = c.x; vp.y = c.y; vp.width = c.width; vp.height = c.height;
      vp.minDepth = c.min_depth; vp.maxDepth = c.max_depth;
      vkCmdSetViewport(cb_, 0, 1, &vp);
      break;
    }

    case VkCmd::SetScissor: {
      VkRect2D sc{};
      sc.offset.x = static_cast<int32_t>(c.x);
      sc.offset.y = static_cast<int32_t>(c.y);
      sc.extent.width = static_cast<uint32_t>(c.width);
      sc.extent.height = static_cast<uint32_t>(c.height);
      vkCmdSetScissor(cb_, 0, 1, &sc);
      break;
    }

    case VkCmd::PushConstants: {
      if (c.data.empty()) break;  // 空 push 合法
      VkPipelineLayout layout = VK_NULL_HANDLE;
      // 1:1 翻译器无状态：取资源表里第一条可用 layout（调用方保证兼容）。
      for (const auto& kv : res_.pipelines) {
        if (kv.second.layout != VK_NULL_HANDLE) { layout = kv.second.layout; break; }
      }
      if (layout == VK_NULL_HANDLE) {
        Fail("PushConstants: no pipeline layout bound");
        return false;
      }
      vkCmdPushConstants(cb_, layout, res_.push_stages, 0,
                         static_cast<uint32_t>(c.data.size()), c.data.data());
      break;
    }

    case VkCmd::DrawIndexed:
      vkCmdDrawIndexed(cb_, c.index_count, c.instance_count, c.first_index,
                       c.vertex_offset, c.first_instance);
      break;

    case VkCmd::Draw:
      vkCmdDraw(cb_, c.vertex_count, c.instance_count, c.first_vertex, c.first_instance);
      break;

    case VkCmd::DrawIndexedIndirect: {
      auto it = res_.buffers.find(c.buffer_address);
      if (it == res_.buffers.end()) {
        Fail("DrawIndexedIndirect: unknown buffer_address");
        return false;
      }
      vkCmdDrawIndexedIndirect(cb_, it->second, c.buffer_offset, c.draw_count, c.draw_stride);
      break;
    }

    case VkCmd::DrawIndirect: {
      auto it = res_.buffers.find(c.buffer_address);
      if (it == res_.buffers.end()) {
        Fail("DrawIndirect: unknown buffer_address");
        return false;
      }
      vkCmdDrawIndirect(cb_, it->second, c.buffer_offset, c.draw_count, c.draw_stride);
      break;
    }

    case VkCmd::Dispatch:
      vkCmdDispatch(cb_, c.group_x, c.group_y, c.group_z);
      break;

    case VkCmd::DispatchIndirect: {
      auto it = res_.buffers.find(c.buffer_address);
      if (it == res_.buffers.end()) {
        Fail("DispatchIndirect: unknown buffer_address");
        return false;
      }
      vkCmdDispatchIndirect(cb_, it->second, c.buffer_offset);
      break;
    }

    case VkCmd::PipelineBarrier: {
      // GfxIrToVulkan 已把 IR 阶段/访问位映射为 Vulkan 常量位，直接透传。
      VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
      mb.srcAccessMask = c.src_access;
      mb.dstAccessMask = c.dst_access;
      vkCmdPipelineBarrier(cb_, c.src_stage, c.dst_stage, 0,
                           1, &mb, 0, nullptr, 0, nullptr);
      break;
    }

    case VkCmd::WriteTimestamp: {
      if (res_.query_pool == VK_NULL_HANDLE || c.query_slot >= res_.query_count) {
        Fail("WriteTimestamp: invalid query pool/slot");
        return false;
      }
      vkCmdWriteTimestamp(cb_, static_cast<VkPipelineStageFlagBits>(c.stage),
                          res_.query_pool, c.query_slot);
      break;
    }

    case VkCmd::SetEvent:
    case VkCmd::ResetEvent: {
      auto it = res_.events.find(c.event_address);
      if (it == res_.events.end()) {
        Fail("SetEvent/ResetEvent: unknown event_address");
        return false;
      }
      // IR 未携带 stage 位，使用 ALL_COMMANDS 覆盖（合法且保守）。
      if (c.cmd == VkCmd::SetEvent)
        vkCmdSetEvent(cb_, it->second, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
      else
        vkCmdResetEvent(cb_, it->second, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
      break;
    }

    case VkCmd::CopyBuffer: {
      auto s = res_.buffers.find(c.src_address);
      auto d = res_.buffers.find(c.dst_address);
      if (s == res_.buffers.end() || d == res_.buffers.end()) {
        Fail("CopyBuffer: unknown src/dst address");
        return false;
      }
      VkBufferCopy region{};
      region.srcOffset = 0; region.dstOffset = 0;
      region.size = static_cast<VkDeviceSize>(c.copy_size);
      vkCmdCopyBuffer(cb_, s->second, d->second, 1, &region);
      break;
    }
  }

  const size_t idx = static_cast<size_t>(c.cmd);
  ++stats_.by_cmd[idx];
  ++stats_.emitted;
  return true;
}

}  // namespace divaft
