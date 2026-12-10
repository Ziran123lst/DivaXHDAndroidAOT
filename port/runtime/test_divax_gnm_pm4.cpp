// GNM 驱动 PM4 发射的完整验证：包布局 ↔ 解析器 ↔ GfxIR ↔ 结构化 Vulkan 命令
//
// 覆盖三件事：
//   1. 发射器与解析器互逆（每个包类型的字段逐个核对）
//   2. HLE 入口真的把包写进 DCB，并按实机规则拒绝非法参数
//   3. 由 HLE 调用序列构造出的 DCB，能被翻译成正确的绘制/分发 IR 与 VkCommand
//
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/divax_gfx_ir.h"
#include "divaft/divax_pm4.h"
#include "divaft/divax_pm4_emit.h"
#include "divaft/divax_vulkan_cmd.h"
#include "divaft/hle_gnm_divax.h"
#include "divaft/hle_videoout_system_divax.h"
#include "test_harness.h"

#include <array>
#include <cstdio>
#include <cstring>
#include <span>
#include <vector>

using namespace divax_test;

namespace {

constexpr const char* kContract = "../../data/contract_divax.tsv";

// ── 1. 发射器 ↔ 解析器互逆 ────────────────────────────────────────────────────
void TestEmitParseRoundTrip() {
  std::printf("\n[发射器 ↔ 解析器互逆]\n");

  // DrawIndexAuto
  {
    std::array<uint32_t, 8> buf{};
    divaft::Pm4Writer w(buf.data(), buf.size());
    CHECK(w.DrawIndexAuto(60, 0));
    CHECK(w.Nop(3));
    CHECK(w.used() == 7);
    const auto list = divaft::ParsePm4(buf.data(), 7);
    CHECK(list.commands.size() == 2);
    CHECK(list.commands[0].opcode == divaft::kPm4DrawIndexAuto);
    CHECK(list.commands[0].op == divaft::Pm4Op::DrawIndex);
    CHECK(list.commands[0].a == 60);
    CHECK(list.commands[0].c == 2);  // flags 高位为 0、auto index 位为 1
  }

  // DrawIndex2：索引基址 40 位（低 32 + 高 8）
  {
    std::array<uint32_t, 12> buf{};
    divaft::Pm4Writer w(buf.data(), buf.size());
    const uint64_t addr = 0x7F00123400ull;
    CHECK(w.DrawIndex2(120, addr, 0));
    CHECK(w.Nop(3));
    const auto list = divaft::ParsePm4(buf.data(), 10);
    CHECK(list.commands.size() == 2);
    CHECK(list.commands[0].op == divaft::Pm4Op::DrawIndex);
    CHECK(list.commands[0].a == 120);
    CHECK(list.commands[0].b == (addr & ~UINT64_C(1)));
  }

  // DrawIndexOffset2
  {
    std::array<uint32_t, 10> buf{};
    divaft::Pm4Writer w(buf.data(), buf.size());
    CHECK(w.DrawIndexOffset2(6, 30, 0));
    CHECK(w.Nop(3));
    const auto list = divaft::ParsePm4(buf.data(), 9);
    CHECK(list.commands[0].op == divaft::Pm4Op::DrawIndex);
    CHECK(list.commands[0].a == 30);  // index_count
  }

  // DispatchDirect：计算包 shader_type=1
  {
    std::array<uint32_t, 10> buf{};
    divaft::Pm4Writer w(buf.data(), buf.size());
    CHECK(w.DispatchDirect(8, 4, 2, 0));
    CHECK(w.Nop(3));
    const auto list = divaft::ParsePm4(buf.data(), 9);
    CHECK(list.commands[0].op == divaft::Pm4Op::Dispatch);
    CHECK(list.commands[0].shader_type == 1);
    CHECK(list.commands[0].a == 8 && list.commands[0].b == 4 && list.commands[0].c == 2);
  }

  // SetShReg / SetContextReg：寄存器偏移 + 连续值
  {
    std::array<uint32_t, 16> buf{};
    divaft::Pm4Writer w(buf.data(), buf.size());
    const uint32_t v2[2] = {0x11223344u, 0x55667788u};
    CHECK(w.SetShReg(0x48u, v2));
    const uint32_t v1[1] = {0x0000002Au};
    CHECK(w.SetContextReg(0x1B1u, v1));
    const auto list = divaft::ParsePm4(buf.data(), w.used());
    CHECK(list.commands.size() == 2);
    CHECK(list.commands[0].reg_base == 0x48);
    CHECK(list.commands[0].values.size() == 2 && list.commands[0].values[0] == 0x11223344u);
    CHECK(list.commands[1].reg_base == 0x1B1);
    CHECK(list.commands[1].values.size() == 1 && list.commands[1].values[0] == 0x2A);
  }

  // 越界：容量不足时必须拒绝写入，且不污染缓冲
  {
    std::array<uint32_t, 2> buf{0xDEADBEEFu, 0xDEADBEEFu};
    divaft::Pm4Writer w(buf.data(), buf.size());
    CHECK(!w.DrawIndexAuto(10, 0));
    CHECK(w.overflowed());
    CHECK(buf[0] == 0xDEADBEEFu && buf[1] == 0xDEADBEEFu);
  }
}

// ── 2. HLE 入口写包 + 参数校验 ───────────────────────────────────────────────
void TestHleEmitters(divaft::HleWire& wire) {
  std::printf("\n[HLE 入口写包]\n");
  Caller call(wire);

  // 绘制：3 个顶点
  std::array<uint32_t, 32> dcb{};
  CHECK(call.Call("GGsn7jMTxw4", {Ptr(dcb.data()), 7, 3, 0}) == 0);
  CHECK(divaft::ParsePm4(dcb.data(), 7).stats.draws == 1);

  // DrawIndex：索引缓冲地址 + 索引数
  std::array<uint32_t, 32> idx_dcb{};
  CHECK(call.Call("HlTPoZ-oY7Y", {Ptr(idx_dcb.data()), 10, 36, 0x1000, 0, 0}) == 0);
  const auto idx_pm4 = divaft::ParsePm4(idx_dcb.data(), 10);
  CHECK(idx_pm4.commands[0].op == divaft::Pm4Op::DrawIndex);
  CHECK(idx_pm4.commands[0].a == 36);
  CHECK(idx_pm4.commands[0].b == 0x1000);
  // 奇数地址（未对齐）必须拒绝
  CHECK(call.Call("HlTPoZ-oY7Y", {Ptr(idx_dcb.data()), 10, 36, 0x1001, 0, 0}) == Err(0xFFFFFFFF));

  // 计算分发
  std::array<uint32_t, 32> comp_dcb{};
  CHECK(call.Call("0BzLGljcwBo", {Ptr(comp_dcb.data()), 9, 16, 8, 4, 0}) == 0);
  const auto comp_pm4 = divaft::ParsePm4(comp_dcb.data(), 9);
  CHECK(comp_pm4.commands[0].op == divaft::Pm4Op::Dispatch);
  CHECK(comp_pm4.commands[0].a == 16 && comp_pm4.commands[0].b == 8);

  // 默认硬件状态：0x100 dwords 的实机序列，首包必须是 CLEAR_STATE
  std::vector<uint32_t> init_dcb(0x100, 0);
  const uint64_t ret = call.Call("yb2cRhagD1I", {Ptr(init_dcb.data()), init_dcb.size()});
  CHECK(ret == 0x100);
  CHECK(init_dcb[0] == 0xc0012800u);  // IT_SET_CONFIG_REG：清上下文状态前导
  const auto init_pm4 = divaft::ParsePm4(init_dcb.data(), 0x100);
  CHECK(init_pm4.stats.reg_writes > 40);  // 实机 350 序列写了 40+ 个寄存器
  CHECK(!init_pm4.truncated);

  // 上下文状态：固定 0x20 dwords
  std::vector<uint32_t> ctx_dcb(0x20, 0);
  CHECK(call.Call("8lH54sfjfmU", {Ptr(ctx_dcb.data()), ctx_dcb.size()}) == 0x20);
  CHECK(ctx_dcb[0] == 0xc0012800u);

  // 计算默认状态
  std::vector<uint32_t> cs_dcb(0x100, 0);
  CHECK(call.Call("nF6bFRUBRAU", {Ptr(cs_dcb.data()), cs_dcb.size()}) == 0x100);
  const auto cs_pm4 = divaft::ParsePm4(cs_dcb.data(), 0x100);
  CHECK(cs_pm4.stats.reg_writes >= 5);  // SE0/SE1(/SE2/SE3)/RESOURCE_LIMITS
  CHECK(!cs_pm4.truncated);

  // 着色器寄存器块：VS / PS / CS 各一次
  const std::array<uint32_t, 12> regs{0x1000u, 0u, 0x00C00000u, 2u, 2u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
  std::array<uint32_t, 64> vs_dcb{};
  CHECK(call.Call("gAhCn6UiU4Y", {Ptr(vs_dcb.data()), 29, Ptr(regs.data()), 0}) == 0);
  CHECK(divaft::ParsePm4(vs_dcb.data(), 29).stats.reg_writes >= 6);

  std::array<uint32_t, 64> ps_dcb{};
  CHECK(call.Call("5uFKckiJYRM", {Ptr(ps_dcb.data()), 40, Ptr(regs.data())}) == 0);
  const auto ps_pm4 = divaft::ParsePm4(ps_dcb.data(), 40);
  CHECK(ps_pm4.stats.reg_writes >= 10);

  std::array<uint32_t, 64> cs_sh_dcb{};
  CHECK(call.Call("Kx-h-nWQJ8A", {Ptr(cs_sh_dcb.data()), 26, Ptr(regs.data()), 0}) == 0);
  CHECK(divaft::ParsePm4(cs_sh_dcb.data(), 26).stats.reg_writes >= 6);

  // 调试标记：字符串进 NOP payload
  std::array<uint32_t, 64> mark_dcb{};
  const size_t mark_dwords =
      ((std::strlen("frame0") + 8) >> 2) + ((std::strlen("frame0") + 0xC) >> 3) * 2 + 2;
  CHECK(call.Call("W1Etj-jlW7Y", {Ptr(mark_dcb.data()), mark_dwords, Ptr("frame0")}) == 0);
  CHECK(mark_dcb[0] == divaft::Pm4MakeType3Header(divaft::kPm4Nop, mark_dwords - 1, false, false));
  CHECK(mark_dcb[1] == 0x02);  // DebugMarkerPush
  CHECK(std::memcmp(&mark_dcb[2], "frame0", 6) == 0);

  // 等待翻页：WaitRegMem 轮询 VideoOut label
  std::array<uint32_t, 16> wait_dcb{};
  CHECK(call.Call("1qXLHIpROPE", {Ptr(wait_dcb.data()), 7, 0, 0}) == 0);
  CHECK(wait_dcb[0] == divaft::Pm4MakeType3Header(divaft::kPm4WaitRegMem, 6, false, false));
  CHECK(wait_dcb[1] == 0x13);
}

// ── 3. HLE 序列 → PM4 → GfxIR → VkCommand ───────────────────────────────────
void TestHleToVulkanCommands(divaft::HleWire& wire) {
  std::printf("\n[HLE 序列 → PM4 → GfxIR → VkCommand]\n");
  Caller call(wire);

  std::vector<uint32_t> dcb(256, 0);
  size_t pos = 0;

  // 游戏在真实帧里会做的顺序：设管线状态 → 设实例数/索引宽度 → 绘制 → 事件
  auto sh_regs = [](uint32_t addr) {
    return std::array<uint32_t, 12>{addr, 0u, 0x00C00000u, 2u, 2u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
  };
  const auto vs = sh_regs(0x4000u);
  const auto ps = sh_regs(0x8000u);
  CHECK(call.Call("gAhCn6UiU4Y", {Ptr(dcb.data() + pos), 29, Ptr(vs.data()), 0}) == 0);
  pos += 29;
  CHECK(call.Call("5uFKckiJYRM", {Ptr(dcb.data() + pos), 40, Ptr(ps.data())}) == 0);
  pos += 40;

  // 实例数 = 3（NumInstances 包）
  dcb[pos] = divaft::Pm4MakeType3Header(divaft::kPm4NumInstances, 1, false, false);
  dcb[pos + 1] = 3;
  pos += 2;
  // 索引宽度 = uint32
  dcb[pos] = divaft::Pm4MakeType3Header(divaft::kPm4IndexType, 1, false, false);
  dcb[pos + 1] = 1;
  pos += 2;

  CHECK(call.Call("GGsn7jMTxw4", {Ptr(dcb.data() + pos), 7, 120, 0}) == 0);
  pos += 7;

  const auto pm4 = divaft::ParsePm4(dcb.data(), pos);
  std::printf("  PM4: packets=%zu draws=%llu reg_writes=%llu\n", pm4.stats.packets,
              static_cast<unsigned long long>(pm4.stats.draws),
              static_cast<unsigned long long>(pm4.stats.reg_writes));
  CHECK(pm4.stats.draws == 1);
  CHECK(!pm4.truncated);
  CHECK(pm4.words_consumed == pos);

  const auto ir = divaft::Pm4ToGfxIr(pm4);
  CHECK(ir.stats.draws == 1);
  // 绘制命令带上了前面 NumInstances 设置的实例数
  bool found_draw = false;
  for (const auto& c : ir.ops) {
    if (c.op != divaft::GfxIrOp::Draw) continue;
    found_draw = true;
    CHECK(c.vertex_count == 120);
    CHECK(c.instance_count == 3);
  }
  CHECK(found_draw);

  const auto vk = divaft::GfxIrToVulkan(ir);
  CHECK(vk.stats.draws == 1);
  bool found_vk_draw = false;
  for (const auto& c : vk.commands) {
    if (c.cmd != divaft::VkCmd::Draw) continue;
    found_vk_draw = true;
    CHECK(c.vertex_count == 120);
    CHECK(c.instance_count == 3);
  }
  CHECK(found_vk_draw);
}

// ── 4. 两帧连续绘制：DCB 里两包绘制都能翻译到 VkCommand ─────────────────────
void TestTwoDrawsInOneDcb(divaft::HleWire& wire) {
  std::printf("\n[单 DCB 两包绘制]\n");
  Caller call(wire);

  std::vector<uint32_t> dcb(64, 0);
  CHECK(call.Call("GGsn7jMTxw4", {Ptr(dcb.data()), 7, 6, 0}) == 0);
  CHECK(call.Call("GGsn7jMTxw4", {Ptr(dcb.data() + 7), 7, 3, 0}) == 0);

  const auto pm4 = divaft::ParsePm4(dcb.data(), 14);
  CHECK(pm4.stats.draws == 2);
  const auto ir = divaft::Pm4ToGfxIr(pm4);
  CHECK(ir.stats.draws == 2);
  const auto vk = divaft::GfxIrToVulkan(ir);
  CHECK(vk.stats.draws == 2);
  std::printf("  两包绘制：PM4 %llu / IR %zu / VkCmd %zu\n",
              static_cast<unsigned long long>(pm4.stats.draws), ir.stats.draws, vk.stats.draws);
}

}  // namespace

int main(int argc, char** argv) {
  const char* contract = argc > 1 ? argv[1] : kContract;
  divaft::HleWire wire;
  if (!wire.LoadContract(contract)) {
    std::printf("加载契约失败: %s\n", contract);
    return 2;
  }
  divaft::DivaxGnmReset();
  divaft::RegisterGnmDivaxHle(wire);

  TestEmitParseRoundTrip();
  TestHleEmitters(wire);
  TestHleToVulkanCommands(wire);
  TestTwoDrawsInOneDcb(wire);

  std::printf("\n[统计] PM4 包=%llu dwords=%llu 拒绝=%llu\n",
              static_cast<unsigned long long>(divaft::DivaxGnmPm4PacketCount()),
              static_cast<unsigned long long>(divaft::DivaxGnmPm4DwordCount()),
              static_cast<unsigned long long>(divaft::DivaxGnmPm4RejectCount()));
  return Summary("gnm_pm4");
}
