// PM4 命令流解析单元测试：包头位域 / 绘制分发 / 寄存器 / 事件 / 越界保护。
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/divax_pm4.h"
#include "divaft/divax_pm4_backend.h"
#include "test_harness.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using namespace divax_test;

namespace {

constexpr uint32_t Header(uint32_t opcode, uint32_t body_dwords,
                          uint32_t shader_type = 0, bool predicate = false) {
  return (3u << 30) | ((body_dwords - 1) & 0x3FFF) << 16 | (opcode & 0xFF) << 8 |
         (shader_type & 1) << 1 | (predicate ? 1u : 0u);
}

constexpr uint32_t Type0(uint32_t reg, uint32_t count) {
  return ((count - 1) & 0x3FFF) << 16 | (reg & 0xFFFF);
}

void TestHeader() {
  std::printf("\n[包头位域]\n");
  divaft::Pm4Header h{Header(divaft::kPm4DrawIndex2, 6, 1, true)};
  CHECK(h.type() == 3);
  CHECK(h.opcode() == divaft::kPm4DrawIndex2);
  CHECK(h.count() == 6);
  CHECK(h.shader_type() == 1);
  CHECK(h.predicated());

  divaft::Pm4Header t0{Type0(0x1234, 4)};
  CHECK(t0.type() == 0);
  CHECK(t0.reg_base() == 0x1234);
  CHECK(t0.type0_count() == 4);
}

void TestDrawsDispatches() {
  std::printf("\n[绘制与分发]\n");
  // DrawIndex2: max_size, base_lo, base_hi, count, initiator
  const std::vector<uint32_t> cb = {
      Header(divaft::kPm4Nop, 1), 0,
      Header(divaft::kPm4DrawIndex2, 5), 1024, 0x1000, 0x7, 100, 1,
      Header(divaft::kPm4DispatchDirect, 4, 1), 8, 4, 2, 0,
      Header(divaft::kPm4DrawIndexAuto, 2), 50, 1,
  };
  const auto list = divaft::ParsePm4(cb.data(), cb.size());
  CHECK(!list.truncated);
  CHECK(list.words_consumed == cb.size());
  CHECK(list.stats.packets == 4);
  CHECK(list.stats.draws == 2);
  CHECK(list.stats.dispatches == 1);

  const auto& draw = list.commands[1];
  CHECK(draw.op == divaft::Pm4Op::DrawIndex);
  CHECK(draw.a == 100);                 // index_count
  CHECK(draw.b == 0x0000'0007'0000'1000);  // base_hi:base_lo，去掉 bit0
  CHECK(draw.c == 1);
  CHECK(std::string(draw.name) == "DrawIndex2");

  const auto& dispatch = list.commands[2];
  CHECK(dispatch.op == divaft::Pm4Op::Dispatch);
  CHECK(dispatch.a == 8 && dispatch.b == 4 && dispatch.c == 2);
  CHECK(dispatch.shader_type == 1);
}

void TestRegistersAndEvents() {
  std::printf("\n[寄存器与事件]\n");
  const std::vector<uint32_t> cb = {
      Type0(0x200, 3), 0x11, 0x22, 0x33,
      Header(divaft::kPm4SetShReg, 3), 0x100, 0xAA, 0xBB,
      Header(divaft::kPm4EventWriteEop, 5), 1, 0x5000, 0, 0xDEAD, 0,
      Header(divaft::kPm4WaitRegMem, 3), 0x20, 0, 0,
      Header(divaft::kPm4SurfaceSync, 3), 0x6000, 0, 0,
      Header(divaft::kPm4IndirectBuffer, 3), 0x8000, 0x1, (20u | (1u << 24)),
  };
  const auto list = divaft::ParsePm4(cb.data(), cb.size());
  CHECK(!list.truncated);
  CHECK(list.stats.reg_writes == 5);  // Type0 三个 + SetShReg 两个
  CHECK(list.stats.fences == 1);
  CHECK(list.stats.waits == 1);
  CHECK(list.stats.barriers == 1);
  CHECK(list.stats.indirect == 1);

  const auto& t0 = list.commands[0];
  CHECK(t0.op == divaft::Pm4Op::SetRegisters);
  CHECK(t0.reg_base == 0x200 && t0.values.size() == 3);
  CHECK(t0.values[2] == 0x33);

  const auto& sh = list.commands[1];
  CHECK(sh.reg_base == 0x100 && sh.values.size() == 2 && sh.values[1] == 0xBB);

  const auto& fence = list.commands[2];
  CHECK(fence.op == divaft::Pm4Op::Fence);
  CHECK(fence.a == 0x5000 && fence.b == 0xDEAD);

  const auto& ib = list.commands[5];
  CHECK(ib.op == divaft::Pm4Op::IndirectBuffer);
  CHECK(ib.a == 0x0001'0000'8000ULL);
  CHECK(ib.b == 20);
}

void TestBounds() {
  std::printf("\n[越界保护]\n");
  // 包体不足：必须安全停止，不读越界内存
  const std::array<uint32_t, 3> bad = {Header(divaft::kPm4DrawIndex2, 5), 1, 2};
  const auto truncated = divaft::ParsePm4(bad.data(), bad.size());
  CHECK(truncated.truncated);
  CHECK(truncated.words_consumed == 0);
  CHECK(truncated.commands.empty());

  // Type0 体不足
  const std::array<uint32_t, 2> bad0 = {Type0(0x100, 4), 1};
  const auto truncated0 = divaft::ParsePm4(bad0.data(), bad0.size());
  CHECK(truncated0.truncated);
  CHECK(truncated0.commands.empty());

  // 空输入
  const auto empty = divaft::ParsePm4(nullptr, 0);
  CHECK(empty.commands.empty() && !empty.truncated);

  // Type-1 / Type-2 单字包：跳过但不越界
  const std::array<uint32_t, 4> ctrl = {0x4000'0000u, 0x8000'0000u,
                                        Header(divaft::kPm4Nop, 1), 0};
  const auto skipped = divaft::ParsePm4(ctrl.data(), ctrl.size());
  CHECK(skipped.stats.skipped == 2);
  CHECK(skipped.words_consumed == 4);

  // 确定性伪随机流：任何包头/体组合都不得越界或死循环
  uint32_t seed = 0xC0FFEE;
  std::array<uint32_t, 257> fuzz{};
  for (auto& v : fuzz) {
    seed = seed * 1664525u + 1013904223u;
    v = seed;
  }
  for (size_t n = 1; n <= fuzz.size(); ++n) {
    const auto r = divaft::ParsePm4(fuzz.data(), n);
    CHECK(r.words_consumed <= n);
  }
}

// ── 与 HLE 提交路径的集成 ──────────────────────────────────────────────────
class TestBackend final : public divaft::DivaxVideoBackend {
 public:
  bool Open(uint32_t, uint32_t) override { return true; }
  void Close() override {}
  void RegisterBuffers(uint32_t, uint32_t, std::span<const uint64_t>,
                       const divaft::DivaxBufferAttr&) override {}
  void UnregisterBuffers(uint32_t) override {}
  void Flip(int32_t, int32_t, int64_t) override {}
  void SubmitDone() override {}
  bool Submit(std::span<const divaft::DivaxCommandPair>,
              std::optional<uint32_t>) override {
    ++submits;
    return accept;
  }
  bool accept = true;
  int submits = 0;
};

void TestBackendIntegration() {
  std::printf("\n[提交路径集成]\n");
  TestBackend backend;
  divaft::DivaxPm4RecordingBackend recorder(backend);
  const std::vector<uint32_t> cb = {
      Header(divaft::kPm4DrawIndex2, 5), 64, 0x2000, 0, 30, 1,
      Header(divaft::kPm4DispatchDirect, 4), 4, 4, 1, 0,
  };
  // draw_dwords 是 dword 数（真实 HLE 填 draw_bytes/4），不是字节数。
  divaft::DivaxCommandPair pair{Ptr(cb.data()), 0,
                                static_cast<uint32_t>(cb.size()), 0};
  CHECK(recorder.Submit(std::span<const divaft::DivaxCommandPair>(&pair, 1), std::nullopt));
  CHECK(backend.submits == 1);
  CHECK(recorder.submissions() == 1);
  CHECK(recorder.last().stats.draws == 1 && recorder.last().stats.dispatches == 1);
  CHECK(recorder.total().draws == 1);

  // 后端拒绝的批次不应计入统计
  backend.accept = false;
  CHECK(!recorder.Submit(std::span<const divaft::DivaxCommandPair>(&pair, 1), std::nullopt));
  CHECK(recorder.submissions() == 1);
  CHECK(recorder.total().draws == 1);
}

// 通过真实 Gnm NID 提交，验证 HLE 链路里也能解析出命令流。
void TestHleIntegration() {
  std::printf("\n[HLE 链路集成]\n");
  divaft::HleWire wire;
  TestBackend backend;
  const auto* recorder = divaft::RegisterGraphicsDivaxHleWithPm4(wire, &backend);
  CHECK(recorder != nullptr);
  CHECK(divaft::DivaxGraphicsPm4Last() != nullptr);  // 已注册、尚未提交

  const std::vector<uint32_t> cb = {
      Header(divaft::kPm4DrawIndex2, 5), 64, 0x2000, 0, 30, 1,
      Header(divaft::kPm4DispatchDirect, 4), 4, 4, 1, 0,
  };
  // Gnm submit ABI: (count, draw_addrs*, draw_bytes*, constant_addrs*, constant_bytes*)
  const uint64_t draw[] = {Ptr(cb.data())};
  const uint32_t ds[] = {static_cast<uint32_t>(cb.size() * sizeof(uint32_t))};
  Caller call(wire);
  CHECK(call.Call("zwY0YV91TTI", {1, Ptr(draw), Ptr(ds), 0, 0}) == 0);
  CHECK(backend.submits == 1);

  const auto* last = divaft::DivaxGraphicsPm4Last();
  CHECK(last && last->stats.draws == 1 && last->stats.dispatches == 1);
  const auto* total = divaft::DivaxGraphicsPm4Total();
  CHECK(total && total->draws == 1 && total->packets == 2);
  CHECK(recorder->submissions() == 1);
}

}  // namespace

int main() {
  TestHeader();
  TestDrawsDispatches();
  TestRegistersAndEvents();
  TestBounds();
  TestBackendIntegration();
  TestHleIntegration();
  return Summary("divax_pm4");
}
