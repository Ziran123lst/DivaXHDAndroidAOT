// PM4 → GfxIR → Vulkan 命令结构 → AGM/IPC 线格式 全链单元测试。
// 本机无 Vulkan ICD/headers：验证命令结构与参数，不调用真实 vkCmd*。
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/divax_gfx_ir.h"
#include "divaft/divax_vulkan_cmd.h"
#include "divaft/divax_pm4_backend.h"
#include "test_harness.h"

#include <cstdint>
#include <cstdio>
#include <span>
#include <string>
#include <vector>

using namespace divax_test;

namespace {

constexpr uint32_t Header(uint32_t opcode, uint32_t body, uint32_t st = 0) {
  return (3u << 30) | ((body - 1) & 0x3FFF) << 16 | (opcode & 0xFF) << 8 | (st & 1) << 1;
}
constexpr uint32_t Type0(uint32_t reg, uint32_t count) {
  return ((count - 1) & 0x3FFF) << 16 | (reg & 0xFFFF);
}
uint32_t F32Bits(float f) {
  return static_cast<uint32_t>(FloatBits(f));
}

// 构造一条「先设实例数，再索引绘制，再计算分发」的 PM4 缓冲。
std::vector<uint32_t> MakeDrawDispatch() {
  return {
      Type0(0x028C, 1), 7,  // NumInstances = 7
      Header(divaft::kPm4DrawIndex2, 5), 256, 0x1000, 0, 100, 1,
      Header(divaft::kPm4DispatchDirect, 4, 1), 8, 4, 2, 0,
      Header(divaft::kPm4DrawIndexAuto, 2), 50, 1,
  };
}

void TestPm4ToIr() {
  std::printf("\n[PM4→IR 基本映射]\n");
  const auto cb = MakeDrawDispatch();
  const auto pm4 = divaft::ParsePm4(cb.data(), cb.size());
  const auto ir = divaft::Pm4ToGfxIr(pm4);

  CHECK(ir.stats.draws == 2);
  CHECK(ir.stats.dispatches == 1);
  CHECK(ir.ops.size() == 3);  // NumInstances 只更新状态，不产生命令

  const auto& d = ir.ops[0];
  CHECK(d.op == divaft::GfxIrOp::DrawIndexed);
  CHECK(d.src_opcode == divaft::kPm4DrawIndex2);
  CHECK(d.index_count == 100);
  CHECK(d.index_buffer_address == 0x0000'0000'0000'1000ULL);
  CHECK(d.instance_count == 7);  // 来自之前的 NumInstances 寄存器
  CHECK(std::string(d.name) == "DrawIndexed");

  const auto& disp = ir.ops[1];
  CHECK(disp.op == divaft::GfxIrOp::Dispatch);
  CHECK(disp.group_x == 8 && disp.group_y == 4 && disp.group_z == 2);

  // IT_DRAW_INDEX_AUTO 没有索引缓冲：翻译成非索引绘制（顶点按顺序取）
  const auto& d2 = ir.ops[2];
  CHECK(d2.op == divaft::GfxIrOp::Draw);
  CHECK(d2.vertex_count == 50);
  CHECK(d2.instance_count == 7);  // 状态延续到下一条 draw
}

void TestStateMaterialization() {
  std::printf("\n[寄存器语义物化]\n");
  const std::vector<uint32_t> cb = {
      Type0(0x0100, 1), 0xABCD'1234,  // 注：0x100 语义在 Type-3 管线句柄，Type0 下未登记
      Type0(0x0290, 1), 0x2000,        // IndexBaseLo
      Type0(0x0291, 1), 0x1,           // IndexBaseHi
      Type0(0x028E, 1), 1,             // IndexType = uint32（触发 BindIndexBuffer 物化）
      Type0(0x02B0, 4), F32Bits(0.0f), F32Bits(0.0f), F32Bits(800.0f), F32Bits(600.0f),
      Header(divaft::kPm4SetShReg, 3), 0x0100, 0xCAFEBABEu, 0,  // Type-3 PipelineHandle
      Header(divaft::kPm4DrawIndex2, 5), 256, 0x1000, 0, 30, 1,
  };
  const auto pm4 = divaft::ParsePm4(cb.data(), cb.size());
  const auto ir = divaft::Pm4ToGfxIr(pm4);

  CHECK(ir.stats.binds >= 2);  // BindIndexBuffer + BindGraphicsPipeline
  CHECK(ir.stats.reg_materialized >= 3);

  bool saw_ib = false, saw_pipe = false, saw_vp = false;
  for (const auto& c : ir.ops) {
    if (c.op == divaft::GfxIrOp::BindIndexBuffer) {
      saw_ib = true;
      CHECK(c.index_type == divaft::GfxIndexType::kUint32);
      CHECK(c.index_buffer_address == 0x0000'0001'0000'2000ULL);
    } else if (c.op == divaft::GfxIrOp::BindGraphicsPipeline) {
      saw_pipe = true;
      CHECK(c.pipeline_key == 0xCAFEBABEULL);
    } else if (c.op == divaft::GfxIrOp::SetViewport) {
      saw_vp = true;
      CHECK(c.width == 800.0f && c.height == 600.0f);
    }
  }
  CHECK(saw_ib);
  CHECK(saw_pipe);
  CHECK(saw_vp);

  const auto& last = ir.ops.back();
  CHECK(last.op == divaft::GfxIrOp::DrawIndexed);
  CHECK(last.index_buffer_address == 0x1000ULL);
}

void TestEventsAndBarriers() {
  std::printf("\n[事件与屏障]\n");
  const std::vector<uint32_t> cb = {
      Header(divaft::kPm4EventWriteEop, 5), 1, 0x5000, 0, 0xDEAD, 0,
      Header(divaft::kPm4EventWriteEos, 3), 1, 0x6000, 0,
      Header(divaft::kPm4SurfaceSync, 3), 0x7000, 0, 0,
      Header(divaft::kPm4AcquireMem, 3), 0x8000, 0, 0,
  };
  const auto pm4 = divaft::ParsePm4(cb.data(), cb.size());
  const auto ir = divaft::Pm4ToGfxIr(pm4);

  CHECK(ir.stats.events == 2);
  CHECK(ir.stats.barriers == 2);
  CHECK(ir.ops[0].op == divaft::GfxIrOp::WriteTimestamp);
  CHECK(ir.ops[0].event_address == 0x5000);
  CHECK(ir.ops[1].op == divaft::GfxIrOp::SetEvent);
  CHECK(ir.ops[2].op == divaft::GfxIrOp::PipelineBarrier);
  CHECK(ir.ops[3].op == divaft::GfxIrOp::PipelineBarrier);
}

void TestIrToVulkan() {
  std::printf("\n[IR→Vulkan 命令]\n");
  const auto cb = MakeDrawDispatch();
  const auto pm4 = divaft::ParsePm4(cb.data(), cb.size());
  const auto ir = divaft::Pm4ToGfxIr(pm4);
  const auto vk = divaft::GfxIrToVulkan(ir);

  CHECK(vk.stats.draws == 2);
  CHECK(vk.stats.dispatches == 1);
  CHECK(vk.commands.size() == 3);

  const auto& d = vk.commands[0];
  CHECK(d.cmd == divaft::VkCmd::DrawIndexed);
  CHECK(d.index_count == 100 && d.instance_count == 7);
  CHECK(std::string(d.name) == "DrawIndexed");

  const auto& disp = vk.commands[1];
  CHECK(disp.cmd == divaft::VkCmd::Dispatch);
  CHECK(disp.group_x == 8 && disp.group_y == 4 && disp.group_z == 2);
}

void TestVulkanMappings() {
  std::printf("\n[Vulkan 常量映射]\n");
  divaft::GfxIrProgram ir;
  divaft::GfxIrCommand cb;
  cb.op = divaft::GfxIrOp::PipelineBarrier;
  cb.src_stage = 0x01;  // IR: all commands
  cb.dst_stage = 0x02;  // IR: vertex input
  cb.src_access = 0x02; // IR: memory write
  cb.dst_access = 0x01; // IR: memory read
  ir.ops.push_back(cb);

  cb = {};
  cb.op = divaft::GfxIrOp::BindComputePipeline;
  cb.pipeline_key = 0x1234;
  ir.ops.push_back(cb);

  cb = {};
  cb.op = divaft::GfxIrOp::BindIndexBuffer;
  cb.index_type = divaft::GfxIndexType::kUint32;
  ir.ops.push_back(cb);

  const auto vk = divaft::GfxIrToVulkan(ir);
  CHECK(vk.commands.size() == 3);
  const auto& bar = vk.commands[0];
  CHECK(bar.cmd == divaft::VkCmd::PipelineBarrier);
  CHECK(bar.src_stage == divaft::kVkStageAllCommands);
  CHECK(bar.dst_stage == divaft::kVkStageVertexInput);
  CHECK(bar.src_access == divaft::kVkAccessMemoryWrite);
  CHECK(bar.dst_access == divaft::kVkAccessMemoryRead);

  CHECK(vk.commands[1].cmd == divaft::VkCmd::BindPipeline);
  CHECK(vk.commands[1].bind_point == divaft::kVkPipelineBindCompute);
  CHECK(vk.commands[1].pipeline == 0x1234);

  CHECK(vk.commands[2].cmd == divaft::VkCmd::BindIndexBuffer);
  CHECK(vk.commands[2].index_type == divaft::kVkIndexTypeUint32);
}

void TestSerializationRoundTrip() {
  std::printf("\n[AGM/IPC 序列化 round-trip]\n");
  divaft::VulkanCommandBuffer src;
  auto add = [&](divaft::VkCommand c) {
    c.name = divaft::VkCmdName(c.cmd);
    src.commands.push_back(c);
  };

  divaft::VkCommand c;
  c.cmd = divaft::VkCmd::BindPipeline; c.bind_point = 1; c.pipeline = 0xDEAD'BEEF'1234'5678ULL;
  add(c);
  c = {}; c.cmd = divaft::VkCmd::BindIndexBuffer;
  c.buffer_address = 0x8000'0000'1234ULL; c.buffer_offset = 16;
  c.index_type = divaft::kVkIndexTypeUint32;
  add(c);
  c = {}; c.cmd = divaft::VkCmd::SetViewport;
  c.x = 1.5f; c.y = 2.5f; c.width = 800.0f; c.height = 600.0f;
  c.min_depth = 0.0f; c.max_depth = 1.0f;
  add(c);
  c = {}; c.cmd = divaft::VkCmd::DrawIndexed;
  c.index_count = 100; c.instance_count = 7; c.first_index = 4;
  c.vertex_offset = -2; c.first_instance = 3;
  add(c);
  c = {}; c.cmd = divaft::VkCmd::Dispatch;
  c.group_x = 8; c.group_y = 4; c.group_z = 2;
  add(c);
  c = {}; c.cmd = divaft::VkCmd::DrawIndexedIndirect;
  c.buffer_address = 0x9000'0000ULL; c.buffer_offset = 32; c.draw_count = 5; c.draw_stride = 20;
  add(c);
  c = {}; c.cmd = divaft::VkCmd::PipelineBarrier;
  c.src_stage = divaft::kVkStageAllCommands; c.dst_stage = divaft::kVkStageTransfer;
  c.src_access = divaft::kVkAccessMemoryWrite; c.dst_access = divaft::kVkAccessMemoryRead;
  add(c);
  c = {}; c.cmd = divaft::VkCmd::PushConstants; c.data = {1, 2, 3, 4, 0xFF, 0x7F};
  add(c);
  c = {}; c.cmd = divaft::VkCmd::WriteTimestamp; c.stage = divaft::kVkStageTopOfPipe; c.query_slot = 9;
  add(c);

  std::vector<uint8_t> bytes;
  const char* err = nullptr;
  CHECK(divaft::SerializeVulkan(src, bytes, &err));
  CHECK(bytes.size() > 12);

  divaft::VulkanCommandBuffer dst;
  CHECK(divaft::DeserializeVulkan(bytes.data(), bytes.size(), dst, &err));
  CHECK(dst.commands.size() == src.commands.size());
  CHECK(dst.stats.draws == 2 && dst.stats.dispatches == 1);  // DrawIndexed + DrawIndexedIndirect
  CHECK(dst.stats.binds == 2 && dst.stats.barriers == 1);
  CHECK(dst.stats.state == 1 && dst.stats.events == 1 && dst.stats.other == 1);

  const auto& a = src.commands;
  const auto& b = dst.commands;
  bool all_same = true;
  for (size_t i = 0; i < a.size(); ++i) {
    if (a[i].cmd != b[i].cmd) all_same = false;
    if (a[i].pipeline != b[i].pipeline) all_same = false;
    if (a[i].index_type != b[i].index_type || a[i].buffer_address != b[i].buffer_address) all_same = false;
    if (a[i].width != b[i].width || a[i].height != b[i].height) all_same = false;
    if (a[i].index_count != b[i].index_count || a[i].instance_count != b[i].instance_count ||
        a[i].first_index != b[i].first_index || a[i].vertex_offset != b[i].vertex_offset ||
        a[i].first_instance != b[i].first_instance) all_same = false;
    if (a[i].group_x != b[i].group_x || a[i].group_y != b[i].group_y || a[i].group_z != b[i].group_z) all_same = false;
    if (a[i].draw_count != b[i].draw_count || a[i].draw_stride != b[i].draw_stride) all_same = false;
    if (a[i].src_stage != b[i].src_stage || a[i].dst_stage != b[i].dst_stage ||
        a[i].src_access != b[i].src_access || a[i].dst_access != b[i].dst_access) all_same = false;
    if (a[i].data != b[i].data) all_same = false;
    if (a[i].query_slot != b[i].query_slot) all_same = false;
  }
  CHECK(all_same);
}

void TestCorruptInput() {
  std::printf("\n[损坏字节流拒绝]\n");
  divaft::VulkanCommandBuffer src;
  divaft::VkCommand c;
  c.cmd = divaft::VkCmd::Dispatch; c.group_x = 1; c.group_y = 2; c.group_z = 3;
  src.commands.push_back(c);
  std::vector<uint8_t> bytes;
  const char* err = nullptr;
  CHECK(divaft::SerializeVulkan(src, bytes, &err));

  divaft::VulkanCommandBuffer dst;
  CHECK(!divaft::DeserializeVulkan(nullptr, 0, dst, &err));
  std::printf("    (空输入: %s)\n", err);

  auto bad = bytes;
  bad[0] ^= 0xFF;  // 破坏 magic
  CHECK(!divaft::DeserializeVulkan(bad.data(), bad.size(), dst, &err));
  std::printf("    (坏 magic: %s)\n", err);

  bad = bytes;
  bad[4] = 2;  // 破坏版本
  CHECK(!divaft::DeserializeVulkan(bad.data(), bad.size(), dst, &err));
  std::printf("    (坏版本: %s)\n", err);

  CHECK(!divaft::DeserializeVulkan(bytes.data(), bytes.size() - 1, dst, &err));
  std::printf("    (截断: %s)\n", err);

  // 构造一条非法命令类型
  bad = bytes;
  bad[12] = 0xFF;
  CHECK(!divaft::DeserializeVulkan(bad.data(), bad.size(), dst, &err));
  std::printf("    (未知命令: %s)\n", err);
}

// ── 与录制后端的集成：真实 Submit → 解析 → 翻译 ─────────────────────────────
class SinkBackend final : public divaft::DivaxVideoBackend {
 public:
  bool Open(uint32_t, uint32_t) override { return true; }
  void Close() override {}
  void RegisterBuffers(uint32_t, uint32_t, std::span<const uint64_t>,
                       const divaft::DivaxBufferAttr&) override {}
  void UnregisterBuffers(uint32_t) override {}
  void Flip(int32_t, int32_t, int64_t) override {}
  void SubmitDone() override {}
  bool Submit(std::span<const divaft::DivaxCommandPair>, std::optional<uint32_t>) override {
    ++submits;
    return true;
  }
  int submits = 0;
};

void TestRecordingIntegration() {
  std::printf("\n[录制后端集成]\n");
  SinkBackend sink;
  divaft::DivaxPm4RecordingBackend recorder(sink);
  const auto cb = MakeDrawDispatch();
  const divaft::DivaxCommandPair pair{Ptr(cb.data()), 0,
                                      static_cast<uint32_t>(cb.size()), 0};
  CHECK(recorder.Submit(std::span<const divaft::DivaxCommandPair>(&pair, 1), std::nullopt));
  CHECK(sink.submits == 1);

  const auto ir = divaft::Pm4ToGfxIr(recorder.last());
  const auto vk = divaft::GfxIrToVulkan(ir);
  CHECK(ir.stats.draws == 2 && ir.stats.dispatches == 1);
  CHECK(vk.commands.size() == 3);

  std::vector<uint8_t> bytes;
  CHECK(divaft::SerializeVulkan(vk, bytes));
  divaft::VulkanCommandBuffer back;
  CHECK(divaft::DeserializeVulkan(bytes.data(), bytes.size(), back));
  CHECK(back.stats.draws == 2 && back.stats.dispatches == 1);
}

}  // namespace

int main() {
  TestPm4ToIr();
  TestStateMaterialization();
  TestEventsAndBarriers();
  TestIrToVulkan();
  TestVulkanMappings();
  TestSerializationRoundTrip();
  TestCorruptInput();
  TestRecordingIntegration();
  return Summary("divax_gfx_translate");
}
