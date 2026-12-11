// divax-port — 端到端闭环测试
// 经 guest ABI 桩入口注入 Gnm submit 参数 → HLE 提交 → PM4 录制 → GfxIR
// → Vulkan 命令 → AGM/IPC 字节流 → 反序列化还原。验证此前各层不是孤立工作，
// 而是能从一次 guest 提交贯通到最后的可执行描述。
//
// 说明：guest 代码 call 到宿主桩时，AOT 运行时按 SysV ABI 填好 DivaxRegs 再调
// trap.Dispatch（见 divax_host_trap.h / RECOMP_ABI）。本测试直接用该 ABI 入口
// 注入参数，等价于「guest 执行到桩」这一刻；参数里的 guest 指针按恒等映射填
// image_base + offset（最小 CPU 无「加载指针到寄存器」指令，故不在机器码里构造）。
//
// 本机无 Vulkan ICD：终点是「结构化 Vulkan 命令 + AGM 线格式」，不调用真实 vkCmd*。
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/divax_guest_runtime.h"
#include "divaft/divax_gfx_ir.h"
#include "divaft/divax_vulkan_cmd.h"
#include "divaft/divax_pm4_backend.h"
#include "test_harness.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <string>
#include <vector>

using namespace divaft;
using namespace divax_test;

namespace {

constexpr const char* kSubmitNid = "zwY0YV91TTI";  // sceGnmSubmitCommandBuffers

constexpr uint32_t Header(uint32_t opcode, uint32_t body, uint32_t st = 0) {
  return (3u << 30) | ((body - 1) & 0x3FFF) << 16 | (opcode & 0xFF) << 8 | (st & 1) << 1;
}

// 合成映像布局（0x400）：
//   0x000: HLT（入口占位；本测试经桩入口驱动，不靠机器码填参）
//   0x100: GOT 槽（submit 桩地址，由导入绑定写入）
//   0x200: draw_address[0] = image_base + 0x300（RELATIVE 重定位）
//   0x220: draw_bytes[0]   = PM4 字节数
//   0x300: PM4 命令缓冲
LoadResult MakeSubmitImage(const std::vector<uint32_t>& pm4) {
  LoadResult img;
  img.ok = true;
  img.image.assign(0x400, 0);
  img.image_size = 0x400;
  img.entry = 0;
  uint8_t* p = img.image.data();
  auto w32 = [&](size_t off, uint32_t v) { std::memcpy(p + off, &v, 4); };

  p[0] = 0xF4;  // HLT
  img.imports.push_back({kSubmitNid, "", "", 0x100, 0});
  img.relative_relocs.push_back({0x200, 0x300});      // draw_address[0] -> PM4 @0x300
  w32(0x220, static_cast<uint32_t>(pm4.size() * 4));  // draw_bytes[0]
  for (size_t i = 0; i < pm4.size(); ++i) w32(0x300 + i * 4, pm4[i]);
  return img;
}

struct CountingBackend final : DivaxVideoBackend {
  bool Open(uint32_t, uint32_t) override { return true; }
  void Close() override {}
  void RegisterBuffers(uint32_t, uint32_t, std::span<const uint64_t>,
                       const DivaxBufferAttr&) override {}
  void UnregisterBuffers(uint32_t) override {}
  void Flip(int32_t, int32_t, int64_t) override {}
  void SubmitDone() override {}
  bool Submit(std::span<const DivaxCommandPair> cmds, std::optional<uint32_t>) override {
    ++submits;
    last_command_dwords = cmds.empty() ? 0 : cmds[0].draw_dwords;
    return true;
  }
  int submits = 0;
  uint32_t last_command_dwords = 0;
};

// 按 SysV ABI 填好 submit(false,false) 的 5 个整数参，经桩入口调用一次。
// a[0]=count, a[1]=draw_addrs, a[2]=draw_bytes, a[3]=ccb_addrs(0), a[4]=ccb_bytes(0)
uint64_t CallSubmit(DivaxGuestRuntime& rt, uint64_t stub, uint64_t count,
                    uint64_t draw_addrs, uint64_t draw_bytes) {
  DivaxRegs regs{};
  regs.gpr[kRdi] = count;
  regs.gpr[kRsi] = draw_addrs;
  regs.gpr[kRdx] = draw_bytes;
  regs.gpr[kRcx] = 0;
  regs.gpr[kR8] = 0;
  // host_trap.Dispatch 会从 [rsp] 读返回地址并弹栈；用运行时已映射的栈顶。
  regs.gpr[kRsp] = rt.cpu().state().gpr[kRsp];
  regs.rip = 0;
  return rt.Dispatch(stub, &regs);
}

void TestEndToEnd(const char* contract) {
  std::printf("\n[端到端闭环：guest 提交→AGM 字节流]\n");
  // PM4：Nop + DrawIndex2(count=60) + DispatchDirect(8,4,2)
  const std::vector<uint32_t> pm4 = {
      Header(kPm4Nop, 1), 0,
      Header(kPm4DrawIndex2, 5), 256, 0x2000, 0, 60, 1,
      Header(kPm4DispatchDirect, 4, 1), 8, 4, 2, 0,
  };

  CountingBackend backend;
  DivaxGuestRuntime rt(contract, &backend);
  std::string err;
  CHECK(rt.Adopt(MakeSubmitImage(pm4), &err));
  if (!rt.loaded()) {
    std::printf("  adopt failed: %s\n", err.c_str());
    return;
  }

  // GOT 槽已指向 submit 桩；draw_address 数组经 RELATIVE 重定位指向 PM4 缓冲。
  const uint64_t stub = rt.bootstrap().trap().StubAddress(kSubmitNid);
  CHECK(stub != 0 && rt.IsTrap(stub));
  const uint64_t got = rt.memory().Read<uint64_t>(rt.image_base() + 0x100);
  CHECK(got == stub);
  const uint64_t draw_addr = rt.memory().Read<uint64_t>(rt.image_base() + 0x200);
  CHECK(draw_addr == rt.image_base() + 0x300);
  const uint32_t draw_bytes = rt.memory().Read<uint32_t>(rt.image_base() + 0x220);
  CHECK(draw_bytes == pm4.size() * 4);

  // guest 经桩入口提交一次（恒等映射：guest 指针 = image_base + offset）。
  const uint64_t ret = CallSubmit(rt, stub, 1, rt.image_base() + 0x200, rt.image_base() + 0x220);
  CHECK(ret == 0);  // ORBIS_OK
  CHECK(backend.submits == 1);
  CHECK(backend.last_command_dwords == pm4.size());
  CHECK(rt.bootstrap().trap().stats().calls == 1);

  // ── 层 1：录制到的 PM4 命令流 ──
  const auto* recorder = rt.bootstrap().recorder();
  CHECK(recorder != nullptr);
  CHECK(recorder->submissions() == 1);
  const Pm4CommandList& pm4list = recorder->last();
  CHECK(!pm4list.truncated);
  CHECK(pm4list.stats.draws == 1);
  CHECK(pm4list.stats.dispatches == 1);
  std::printf("  PM4: packets=%zu draws=%zu dispatches=%zu\n",
              pm4list.stats.packets, pm4list.stats.draws, pm4list.stats.dispatches);

  // ── 层 2：PM4 → GfxIR ──
  const GfxIrProgram ir = Pm4ToGfxIr(pm4list);
  CHECK(ir.stats.draws == 1);
  CHECK(ir.stats.dispatches == 1);
  std::printf("  GfxIR: ops=%zu draws=%zu dispatches=%zu\n",
              ir.ops.size(), ir.stats.draws, ir.stats.dispatches);

  // ── 层 3：GfxIR → Vulkan 命令 ──
  const VulkanCommandBuffer vk = GfxIrToVulkan(ir);
  CHECK(vk.stats.draws == 1);
  CHECK(vk.stats.dispatches == 1);
  CHECK(vk.commands.size() == 2);
  const VkCommand& draw = vk.commands[0];
  const VkCommand& disp = vk.commands[1];
  CHECK(draw.cmd == VkCmd::DrawIndexed);
  CHECK(draw.index_count == 60);
  CHECK(draw.instance_count == 1);  // 默认实例数
  CHECK(disp.cmd == VkCmd::Dispatch);
  CHECK(disp.group_x == 8 && disp.group_y == 4 && disp.group_z == 2);
  std::printf("  Vulkan: drawIndexed(60) + dispatch(8,4,2)\n");

  // ── 层 4：AGM/IPC 字节流 ──
  std::vector<uint8_t> bytes;
  const char* serr = nullptr;
  CHECK(SerializeVulkan(vk, bytes, &serr));
  CHECK(bytes.size() > 12);
  std::printf("  AGM: %zu bytes\n", bytes.size());

  // ── 层 5：反序列化还原，逐字段核对 ──
  VulkanCommandBuffer back;
  CHECK(DeserializeVulkan(bytes.data(), bytes.size(), back, &serr));
  CHECK(back.commands.size() == 2);
  CHECK(back.stats.draws == 1 && back.stats.dispatches == 1);
  const VkCommand& bd = back.commands[0];
  const VkCommand& bs = back.commands[1];
  CHECK(bd.cmd == VkCmd::DrawIndexed && bd.index_count == 60 && bd.instance_count == 1);
  CHECK(bs.cmd == VkCmd::Dispatch && bs.group_x == 8 && bs.group_y == 4 && bs.group_z == 2);

  // 守恒：guest 一次 draw + 一次 dispatch，逐层映射到一条 drawIndexed + 一条 dispatch。
  CHECK(pm4list.stats.draws == vk.stats.draws && vk.stats.draws == back.stats.draws);
  CHECK(pm4list.stats.dispatches == vk.stats.dispatches && vk.stats.dispatches == back.stats.dispatches);
}

// 多次提交累计：验证 recorder 的 total 与逐次 last 在端到端路径上仍成立。
void TestRepeatedSubmit(const char* contract) {
  std::printf("\n[端到端：多次提交累计]\n");
  const std::vector<uint32_t> pm4 = {Header(kPm4DrawIndex2, 5), 256, 0x2000, 0, 30, 1};
  CountingBackend backend;
  DivaxGuestRuntime rt(contract, &backend);
  CHECK(rt.Adopt(MakeSubmitImage(pm4)));
  const uint64_t stub = rt.bootstrap().trap().StubAddress(kSubmitNid);
  const uint64_t da = rt.image_base() + 0x200, db = rt.image_base() + 0x220;

  for (int i = 0; i < 3; ++i) CHECK(CallSubmit(rt, stub, 1, da, db) == 0);
  CHECK(backend.submits == 3);
  const auto* recorder = rt.bootstrap().recorder();
  CHECK(recorder != nullptr);
  CHECK(recorder->submissions() == 3);
  CHECK(recorder->last().stats.draws == 1);
  CHECK(recorder->total().draws == 3);
  std::printf("  submissions=3 total.draws=%zu\n", recorder->total().draws);
}

// 错误参数不得污染录制链：count=0 时 HLE 返回错误且 recorder 不计入。
void TestBadSubmit(const char* contract) {
  std::printf("\n[端到端：坏提交被拒绝]\n");
  const std::vector<uint32_t> pm4 = {Header(kPm4DrawIndex2, 5), 256, 0x2000, 0, 30, 1};
  CountingBackend backend;
  DivaxGuestRuntime rt(contract, &backend);
  CHECK(rt.Adopt(MakeSubmitImage(pm4)));
  const uint64_t stub = rt.bootstrap().trap().StubAddress(kSubmitNid);

  CHECK(CallSubmit(rt, stub, 0, 0, 0) != 0);  // count=0 -> kBadSubmit
  CHECK(backend.submits == 0);
  const auto* recorder = rt.bootstrap().recorder();
  CHECK(recorder != nullptr);
  CHECK(recorder->submissions() == 0);
}

}  // namespace

int main(int argc, char** argv) {
  const char* contract = argc > 1 ? argv[1] : "../../data/contract_divax.tsv";
  TestEndToEnd(contract);
  TestRepeatedSubmit(contract);
  TestBadSubmit(contract);
  return Summary("divax_end_to_end");
}
