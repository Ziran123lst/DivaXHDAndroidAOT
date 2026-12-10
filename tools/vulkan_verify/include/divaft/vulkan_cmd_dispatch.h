// divaft — 结构化 VkCommand → 真实 vkCmd* 分派器（host 验证用）。
// 把 port/runtime 产出的后端无关 VulkanCommandBuffer 逐条翻译成真正的 Vulkan 调用，
// 在 lavapipe 等 ICD 上录制/提交 VkCommandBuffer，补齐「结构化命令→真实 API」最后一环。
//
// 分派器只负责 1:1 命令翻译，不管理 render pass、不建资源：符号句柄（pipeline_key、
// buffer_address、event_address）到真实对象的映射由 VulkanDispatchResources 提供，
// 调用方负责 begin/end render pass 与 submit。这样同一分派器可用于图形段、计算段。
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "divaft/divax_vulkan_cmd.h"
#include <vulkan/vulkan.h>

#include <cstddef>
#include <cstdint>
#include <unordered_map>

namespace divaft {

// 符号句柄 → 真实 Vulkan 对象。由调用方按当前 device/pipeline/buffer 填充。
struct VulkanDispatchResources {
  struct PipelineBinding {
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipelineBindPoint bind_point = VK_PIPELINE_BIND_POINT_GRAPHICS;
  };
  // key = VkCommand::pipeline（pipeline_key 符号句柄）
  std::unordered_map<uint64_t, PipelineBinding> pipelines;
  // key = VkCommand::buffer_address / src_address / dst_address
  std::unordered_map<uint64_t, VkBuffer> buffers;
  // key = VkCommand::event_address
  std::unordered_map<uint64_t, VkEvent> events;
  // WriteTimestamp 使用；query_slot 作为 query index。
  VkQueryPool query_pool = VK_NULL_HANDLE;
  uint32_t query_count = 0;
  // PushConstants 的 stage 掩码（须与 pipeline layout 的 range 兼容）。
  VkShaderStageFlags push_stages =
      VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;
};

// 分派统计。
struct VulkanDispatchStats {
  size_t emitted = 0;                 // 成功发出的 vkCmd* 数
  size_t skipped = 0;                 // 因资源缺失/非法而跳过的命令数
  size_t by_cmd[static_cast<size_t>(VkCmd::CopyBuffer) + 1] = {};
};

class VulkanCommandDispatcher {
 public:
  // res 的生命周期须覆盖本对象（内部保存引用）。
  VulkanCommandDispatcher(VkDevice device, VkCommandBuffer cb,
                          const VulkanDispatchResources& res);
  // 逐条翻译 commands。返回全部命令成功分派（skipped == 0）。
  // err 若非空，失败时指向原因字符串。资源缺失的命令会被跳过但继续处理后续命令。
  bool Dispatch(const VulkanCommandBuffer& commands, const char** err = nullptr);
  const VulkanDispatchStats& stats() const { return stats_; }
  const char* last_error() const { return last_error_; }

 private:
  bool Emit(const VkCommand& c);
  void Fail(const char* msg);

  VkDevice device_ = VK_NULL_HANDLE;
  VkCommandBuffer cb_ = VK_NULL_HANDLE;
  const VulkanDispatchResources& res_;
  VulkanDispatchStats stats_;
  const char* last_error_ = "";
};

}  // namespace divaft
