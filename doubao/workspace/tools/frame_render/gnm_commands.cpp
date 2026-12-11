// divax-port — GNM 驱动 → PM4 → GfxIR → VkCommand（离线渲染用）
// SPDX-License-Identifier: GPL-2.0-or-later
#include "gnm_commands.h"

#include "divaft/divax_gfx_ir.h"
#include "divaft/divax_pm4.h"
#include "divaft/divax_pm4_emit.h"
#include "divaft/hle_gnm_divax.h"
#include "divaft/hle_wire.h"

#include <cstdio>
#include <cstring>
#include <vector>

namespace {

// HLE 入口的调用方式与 guest 一致：16 个整数槽位 + 8 个 XMM 槽位。
struct Caller {
  explicit Caller(divaft::HleWire& w) : wire_(w) {}

  uint64_t Call(const char* nid, std::initializer_list<uint64_t> args) {
    const divaft::HleBinding* b = wire_.Resolve(nid);
    if (!b) {
      std::fprintf(stderr, "[gnm] 未绑定 NID: %s\n", nid);
      return ~uint64_t{0};
    }
    std::array<uint64_t, 16> a{};
    unsigned i = 0;
    for (uint64_t v : args) {
      if (i < a.size()) a[i++] = v;
    }
    std::array<double, 8> f{};
    divaft::HleReturn ret;
    return b->fn(a.data(), i, f.data(), &ret);
  }

 private:
  divaft::HleWire& wire_;
};

constexpr uint32_t kVsPacketDwords = 29;   // SetVsShader 固定包长
constexpr uint32_t kPsPacketDwords = 40;   // SetPsShader350 固定包长
constexpr uint32_t kCtxPacketDwords = 0x20;  // DrawInitToDefaultContextState
constexpr uint32_t kDrawPacketDwords = 7;  // DrawIndexAuto

}  // namespace

bool BuildGnmFrameCommands(const std::string& contract, uint32_t width, uint32_t height,
                           uint64_t pipeline_key, const std::vector<uint8_t>& push,
                           divaft::VulkanCommandBuffer& out, const std::string& dcb_out,
                           std::string* err) {
  (void)width;
  (void)height;

  divaft::HleWire wire;
  if (!wire.LoadContract(contract.c_str())) {
    if (err) *err = "加载 HLE 契约失败: " + contract;
    return false;
  }
  divaft::DivaxGnmReset();
  divaft::RegisterGnmDivaxHle(wire);
  Caller call(wire);

  // ── 1. 驱动侧：像游戏那样把 PM4 包写进 DCB ────────────────────────────────
  std::vector<uint32_t> dcb(512, 0);
  size_t pos = 0;

  // 默认上下文状态（实机固定 0x20 dwords）
  const uint64_t ctx_ret = call.Call("8lH54sfjfmU", {reinterpret_cast<uint64_t>(dcb.data()),
                                                     kCtxPacketDwords});
  if (ctx_ret != kCtxPacketDwords) {
    if (err) *err = "sceGnmDrawInitToDefaultContextState 返回异常";
    return false;
  }
  pos += kCtxPacketDwords;

  // 顶点/片元着色器寄存器块：地址是 GNM 的着色器地址（离线用符号值）
  const std::array<uint32_t, 12> vs_regs{0x00001000u, 0u, 0x00C00000u, 0x00000002u,
                                         2u,          0u, 0x00000000u, 0u,
                                         0u,          0u, 0u,          0u};
  const std::array<uint32_t, 12> ps_regs{0x00008000u, 0u, 0x00C00000u, 0x00000002u,
                                         0u,          0x00000000u, 0u, 0u,
                                         0u,          0u, 0u, 0x0000000Fu};
  if (call.Call("gAhCn6UiU4Y", {reinterpret_cast<uint64_t>(dcb.data() + pos), kVsPacketDwords,
                                reinterpret_cast<uint64_t>(vs_regs.data()), 0}) != 0) {
    if (err) *err = "sceGnmSetVsShader 被拒绝";
    return false;
  }
  pos += kVsPacketDwords;
  if (call.Call("5uFKckiJYRM", {reinterpret_cast<uint64_t>(dcb.data() + pos), kPsPacketDwords,
                                reinterpret_cast<uint64_t>(ps_regs.data())}) != 0) {
    if (err) *err = "sceGnmSetPsShader350 被拒绝";
    return false;
  }
  pos += kPsPacketDwords;

  // 全屏三角形：3 个顶点（脚手架顶点着色器按 gl_VertexIndex 生成）
  if (call.Call("GGsn7jMTxw4", {reinterpret_cast<uint64_t>(dcb.data() + pos), kDrawPacketDwords,
                                3u, 0u}) != 0) {
    if (err) *err = "sceGnmDrawIndexAuto 被拒绝";
    return false;
  }
  pos += kDrawPacketDwords;

  // ── 2. 解析 → IR → VkCommand ──────────────────────────────────────────────
  const auto pm4 = divaft::ParsePm4(dcb.data(), pos);
  if (pm4.truncated) {
    if (err) *err = "DCB 解析截断";
    return false;
  }
  const auto ir = divaft::Pm4ToGfxIr(pm4);
  if (ir.stats.draws == 0) {
    if (err) *err = "DCB 里没有绘制命令";
    return false;
  }
  out = divaft::GfxIrToVulkan(ir);

  // ── 3. 补管线绑定与 push constant ────────────────────────────────────────
  // 真实后端用 SetVsShader/SetPsShader350 里的着色器地址做 pipeline cache 键；
  // 离线没有 GNM pipeline 对象，这里直接绑定已创建的管线并推 AuxData。
  divaft::VulkanCommandBuffer with_state;
  with_state.commands.reserve(out.commands.size() + 2);
  with_state.commands.push_back(divaft::VkCommand{
      .cmd = divaft::VkCmd::BindPipeline,
      .bind_point = divaft::kVkPipelineBindGraphics,
      .pipeline = pipeline_key,
  });
  {
    divaft::VkCommand pc;
    pc.cmd = divaft::VkCmd::PushConstants;
    pc.data = push;
    with_state.commands.push_back(pc);
  }
  for (auto& c : out.commands) with_state.commands.push_back(std::move(c));
  out = std::move(with_state);

  if (!dcb_out.empty()) {
    if (FILE* f = std::fopen(dcb_out.c_str(), "wb")) {
      std::fwrite(dcb.data(), sizeof(uint32_t), pos, f);
      std::fclose(f);
      std::printf("[gnm] DCB 已写出 %s（%zu dwords）\n", dcb_out.c_str(), pos);
    }
  }

  std::printf("[gnm] DCB %zu dwords：PM4 包=%zu 绘制=%llu 寄存器写=%llu → IR %zu 条 → VkCmd %zu 条\n",
              pos, pm4.stats.packets, static_cast<unsigned long long>(pm4.stats.draws),
              static_cast<unsigned long long>(pm4.stats.reg_writes), ir.ops.size(),
              out.commands.size());
  return true;
}
