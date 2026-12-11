// divax-port — 后端无关图形中间表示（GfxIR）
// 把 PM4 命令列表（divax_pm4.h）翻译成语义明确、与 AMD/厂商寄存器编码解耦的 IR。
// 真正的 Vulkan/AGM 后端只消费本 IR，不再各自解析 PM4。
//
// 设计边界：本机无 Vulkan ICD/headers，翻译链在「结构化命令」层结束并做静态验证；
// 真正 vkCmd* 分派交给有 GPU/lavapipe 的环境（参考工程 vulkan_video_backend.cpp）。
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "divaft/divax_pm4.h"

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace divaft {

// ── 索引格式（与 Vulkan VkIndexType 对应，但不依赖 vulkan.h） ────────────────
enum class GfxIndexType : uint8_t {
  kUint16 = 0,
  kUint32 = 1,
};

// ── IR 操作码 ────────────────────────────────────────────────────────────────
enum class GfxIrOp : uint8_t {
  Nop,
  DrawIndexed,         // 索引绘制（index_count/instance_count/first_index/...）
  Draw,                // 无索引绘制
  DrawIndexedIndirect, // 参数从 GPU 缓冲读取的索引绘制
  DrawIndirect,
  Dispatch,            // 计算分发 (group_x, group_y, group_z)
  DispatchIndirect,
  BindGraphicsPipeline,
  BindComputePipeline,
  BindIndexBuffer,     // 索引缓冲地址 + 格式
  SetViewport,
  SetScissor,
  PushConstants,
  PipelineBarrier,     // 内存/执行屏障
  WriteTimestamp,
  SetEvent,
  ResetEvent,
  CopyBuffer,
  Unknown,             // PM4 未识别项，保留以便诊断
};

const char* GfxIrOpName(GfxIrOp op);

// ── 单条 IR 命令 ─────────────────────────────────────────────────────────────
// 字段按语义分组；对某个 op 无意义的字段保持默认 0。这样避免 union 的复杂度，
// 同时让序列化层有稳定的字段集合。
struct GfxIrCommand {
  GfxIrOp op = GfxIrOp::Nop;
  uint32_t src_opcode = 0;  // 来源 PM4 IT opcode（诊断；Type-0 为 0）

  // 绘制
  uint32_t index_count = 0;
  uint32_t instance_count = 1;
  uint32_t first_index = 0;
  int32_t vertex_offset = 0;
  uint32_t first_instance = 0;
  uint32_t vertex_count = 0;
  uint32_t first_vertex = 0;

  // 间接绘制 / 分发参数缓冲
  uint64_t indirect_address = 0;
  uint32_t draw_count = 0;
  uint32_t draw_stride = 0;

  // 计算分发
  uint32_t group_x = 0, group_y = 0, group_z = 0;

  // 索引缓冲
  GfxIndexType index_type = GfxIndexType::kUint16;
  uint64_t index_buffer_address = 0;

  // 管线（由 SetShReg/SetContextReg 的着色器句柄状态推导的符号键）
  uint64_t pipeline_key = 0;

  // 视口 / 剪裁
  float x = 0, y = 0, width = 0, height = 0;
  float min_depth = 0, max_depth = 1;

  // 屏障：阶段/访问掩码位（后端无关的位标签，见 divax_vulkan_cmd.h 的映射）
  uint32_t src_stage = 0, dst_stage = 0;
  uint32_t src_access = 0, dst_access = 0;

  // 事件 / 时间戳
  uint64_t event_address = 0;
  uint32_t event_value = 0;
  uint32_t query_slot = 0;

  // 内联数据（PushConstants / CopyBuffer 元信息等）
  std::vector<uint8_t> data;

  const char* name = "";
};

// ── 寄存器语义标签 ───────────────────────────────────────────────────────────
// PM4 用 (packet_type, reg_base) 写寄存器；IR 不关心真实偏移，只关心语义。
// 接入真实 GFX IP 时，用该目标的寄存器头填 GfxRegisterMap 即可，翻译逻辑不变。
enum class GfxRegSemantic : uint8_t {
  Unknown = 0,
  NumInstances,     // 单值：实例数（DrawIndex 的 instance_count）
  IndexType,        // 单值：0=uint16, 1=uint32
  IndexBaseLo,      // 索引基址低 32 位
  IndexBaseHi,      // 索引基址高 8 位
  Viewport0,        // 视口起始寄存器（连续多值）
  Scissor0,         // 剪裁起始寄存器
  PipelineHandle,   // 着色器/管线句柄（符号键）
};

// 寄存器语义表。key = (packet_type << 32) | reg_base，便于 unordered_map 查找。
class GfxRegisterMap {
 public:
  using Key = uint64_t;
  static Key MakeKey(uint32_t packet_type, uint32_t reg_base) {
    return (static_cast<Key>(packet_type) << 32) | reg_base;
  }

  void Add(uint32_t packet_type, uint32_t reg_base, GfxRegSemantic sem) {
    map_[MakeKey(packet_type, reg_base)] = sem;
  }

  GfxRegSemantic Lookup(uint32_t packet_type, uint32_t reg_base) const {
    auto it = map_.find(MakeKey(packet_type, reg_base));
    return it == map_.end() ? GfxRegSemantic::Unknown : it->second;
  }

  bool Empty() const { return map_.empty(); }

  // 一组自洽的示例偏移，用于本机验证与文档演示。
  // 注意：这些偏移是「符号化约定」，真实接入须按目标 GFX IP 的寄存器头替换。
  static GfxRegisterMap Default();

 private:
  std::unordered_map<Key, GfxRegSemantic> map_;
};

// ── 轻量状态跟踪器 ───────────────────────────────────────────────────────────
// DrawIndex 等命令的 instance_count / index_type 并不在 draw 包里，而由之前的
// SetRegisters 写入。跟踪器只维护翻译所必需的少数状态，不建模完整 GPU 管线。
struct GfxStateTracker {
  uint32_t num_instances = 1;
  GfxIndexType index_type = GfxIndexType::kUint16;
  uint64_t index_base = 0;
  uint64_t pipeline_key = 0;
  float viewport[4] = {0, 0, 0, 0};
  float scissor[4] = {0, 0, 0, 0};

  // 消费一条 PM4 SetRegister(s) 命令，按语义表更新状态。
  // 返回是否命中了任一已知语义（供上层决定是否物化 IR 命令）。
  bool Apply(const Pm4Command& cmd, const GfxRegisterMap& map);
};

// ── 翻译结果 ─────────────────────────────────────────────────────────────────
struct GfxIrProgram {
  std::vector<GfxIrCommand> ops;
  struct Stats {
    size_t draws = 0, dispatches = 0, barriers = 0;
    size_t events = 0, binds = 0, reg_materialized = 0;
    size_t unsupported = 0;
  } stats;
};

// 把 PM4 命令列表翻译成后端无关 IR。
// map 为空时使用 GfxRegisterMap::Default()。
GfxIrProgram Pm4ToGfxIr(const Pm4CommandList& pm4,
                        const GfxRegisterMap* map = nullptr);

}  // namespace divaft
