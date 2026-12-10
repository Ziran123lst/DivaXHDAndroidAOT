// GnmDriver 补齐项单元测试：校验接口 / 计算队列 / 事件队列 / 翻页桥 / 记录型占位
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/divax_pm4.h"
#include "divaft/divax_pm4_emit.h"
#include "divaft/hle_gnm_divax.h"

#include "divaft/hle_stub.h"
#include "divaft/hle_videoout_system_divax.h"
#include "test_harness.h"

#include <array>
#include <cstdio>
#include <cstring>
#include <span>
#include <vector>

using namespace divax_test;

namespace {

struct Backend final : divaft::DivaxVideoBackend {
  std::string calls;
  int32_t flips = 0;
  bool Open(uint32_t, uint32_t) override {
    calls += 'O';
    return true;
  }
  void Close() override { calls += 'C'; }
  void RegisterBuffers(uint32_t, uint32_t, std::span<const uint64_t>,
                       const divaft::DivaxBufferAttr&) override {
    calls += 'R';
  }
  void UnregisterBuffers(uint32_t) override { calls += 'U'; }
  void Flip(int32_t index, int32_t, int64_t) override {
    calls += 'F';
    ++flips;
    last_index = index;
  }
  bool Submit(std::span<const divaft::DivaxCommandPair>, std::optional<uint32_t>) override {
    calls += 'S';
    return true;
  }
  void SubmitDone() override { calls += 'D'; }
  int32_t last_index = -1;
};

}  // namespace

int main() {
  divaft::HleWire wire;
  Backend backend;
  const size_t gfx = divaft::RegisterGraphicsDivaxHle(wire, &backend);
  const size_t gnm = divaft::RegisterGnmDivaxHle(wire);
  Caller call(wire);
  divaft::DivaxGnmReset();
  divaft::DivaxStubSetLogging(false);
  divaft::DivaxStubReset();

  std::printf("[注册] graphics %zu + gnm %zu = %zu\n", gfx, gnm, wire.registered());
  CHECK(gfx == 22 && gnm == 100);

  // ── 校验接口 ─────────────────────────────────────────────────────────────
  std::printf("\n[校验接口]\n");
  std::array<uint32_t, 4> dcb{};
  CHECK(call.Call("hsZPf1lON7E", {Ptr(dcb.data()), 16}) == 0);
  CHECK(call.Call("hsZPf1lON7E", {Ptr(dcb.data()), 15}) == Err(0x80D11000));  // 非 4 字节对齐
  CHECK(call.Call("qGP74T5OWJc", {Ptr(dcb.data()), 16}) == 0);
  CHECK(call.Call("HzMN7ANqYEc", {}) == 1);
  CHECK(call.Call("rTIV11nMQuM", {}) == 0);
  CHECK(call.Call("MBMa6EFu4Ko", {}) == 0);

  // ── GPU 信息 ─────────────────────────────────────────────────────────────
  std::printf("\n[GPU 信息]\n");
  CHECK(call.Call("KnldROUkWJY", {}) == 18);            // TCA 单元数
  CHECK(call.Call("26PM5Mzl8zc", {5}) == 5);            // 逻辑 CU → 物理 CU 恒等
  CHECK(call.Call("26PM5Mzl8zc", {18}) == static_cast<uint64_t>(-1));
  CHECK(call.Call("RU74kek-N0c", {0x3FFFF}) == 0x3FFFF);
  CHECK(call.Call("nEyFbYUloIM", {}) != 0);             // 着色器程序基址
  CHECK(call.Call("ln33zjBrfjk", {}) != 0);             // 细分因子环形缓冲
  CHECK(call.Call("k7iGTvDQPLQ", {0}) == 1);            // 着色器已就绪
  CHECK(call.Call("jg33rEKLfVs", {}) == 0);             // 用户 PA 未启用

  // ── 计算队列 ─────────────────────────────────────────────────────────────
  std::printf("\n[计算队列]\n");
  CHECK(call.Call("29oKvKXzEZo", {0, 0, 0, 0x1000, 0x100}) == 0);
  CHECK(call.Call("29oKvKXzEZo", {0, 1, 0, 0x2000, 0x100}) == 0);
  CHECK(divaft::DivaxGnmComputeQueueCount() == 2);
  CHECK(call.Call("29oKvKXzEZo", {0, 9, 0, 0x1000, 0x100}) == Err(0x80D11000));  // queue > 7
  CHECK(call.Call("ArSg-TGinhk", {0}) == 0);
  CHECK(divaft::DivaxGnmComputeQueueCount() == 1);
  CHECK(call.Call("ArSg-TGinhk", {0}) == Err(0x80D11000));
  CHECK(call.Call("A+uGq+3KFtQ", {0, 2, 0, 0x3000, 0x80, 3}) == 0);
  CHECK(divaft::DivaxGnmComputeQueueCount() == 2);

  // ── 事件队列 ─────────────────────────────────────────────────────────────
  std::printf("\n[事件队列]\n");
  const uint64_t ev = call.Call("b0xyllnVY-I", {1, 0x10, 0x1234});
  CHECK(ev >= 1);
  CHECK(call.Call("UoYY0DWMC0U", {ev}) == 0x10);
  CHECK(call.Call("H7-fgvEutM0", {1, ev}) != 0);
  CHECK(divaft::DivaxGnmEqEventCount() == 1);
  CHECK(call.Call("PVT+fuoS9gU", {1, ev}) == 0);
  CHECK(divaft::DivaxGnmEqEventCount() == 0);
  CHECK(call.Call("PVT+fuoS9gU", {1, ev}) == Err(0x80D11000));

  // ── 翻页桥（GnmDriver → VideoOut）────────────────────────────────────────
  std::printf("\n[翻页桥]\n");
  CHECK(!divaft::DivaxGraphicsAvailable());  // 还没 Open
  CHECK(call.Call("gObODli-OH8", {1, 0, 0, 0, Ptr(dcb.data()), 16, 0, 0}) == Err(0x8EEE00FF));
  CHECK(call.Call("Up36PTk687E", {0, 0, 0, 0}) == 1);  // sceVideoOutOpen
  CHECK(divaft::DivaxGraphicsAvailable());
  std::array<uint64_t, 1> buffers{0x10000};
  // 通过 VideoOut 注册一个缓冲槽，才能翻页到 index 0
  std::array<uint8_t, 40> attr_buf{};
  (void)buffers;
  CHECK(call.Call("i6-sR91Wt-4", {Ptr(attr_buf.data()), 0, 0, 0, 1920, 1080, 1920}) == 0);
  CHECK(call.Call("w3BY+tAEiQY", {1, 0, Ptr(buffers.data()), 1, Ptr(attr_buf.data())}) == 0);
  CHECK(call.Call("gObODli-OH8", {1, 0, 0, 0, Ptr(dcb.data()), 16, 0, 0}) == 0);
  CHECK(divaft::DivaxGraphicsFlipCount() == 1 && backend.flips == 1);
  CHECK(backend.last_index == 0);
  CHECK(call.Call("gObODli-OH8", {1, 0, 0, 0, Ptr(dcb.data()), 15, 0, 0}) == Err(0x80D11000));
  CHECK(call.Call("6YRHhh5mHCs", {0, 1, 0, 0, 0, Ptr(dcb.data()), 16, 0}) == 0);
  CHECK(divaft::DivaxGraphicsFlipCount() == 2);
  CHECK(call.Call("bX5IbRvECXk", {1, 0, 0, 0}) == 0);   // DingDong
  CHECK(divaft::DivaxGraphicsFlipCount() == 3);
  CHECK(call.Call("byXlqupd8cE", {0, 1, 0, 0, 0}) == 0);
  CHECK(divaft::DivaxGraphicsFlipCount() == 4);

  // ── 工作负载流 ───────────────────────────────────────────────────────────
  std::printf("\n[工作负载]\n");
  uint32_t stream = 0xFFFF;
  CHECK(call.Call("5udAm+6boVg", {Ptr(&stream)}) == 0 && stream == 0);
  uint64_t workload = 0xFFFF;
  CHECK(call.Call("ihxrbsoSKWc", {5, Ptr(&workload)}) == 0);
  CHECK(workload == 1);
  CHECK(call.Call("ihxrbsoSKWc", {0x20, Ptr(&workload)}) == 1);
  CHECK(workload == 0);
  CHECK(call.Call("Fa3x75OOLRA", {workload}) == 0);
  CHECK(call.Call("UtObDRQiGbs", {stream}) == 0);

  // ── Resource 注册族：零售固件返回 FAILURE ────────────────────────────────
  std::printf("\n[Resource 注册族]\n");
  CHECK(call.Call("ZFqKFl23aMc", {Ptr(&workload), Ptr("owner")}) == Err(0x8EEE00FF));
  CHECK(call.Call("nvEwfYAImTs", {Ptr(&workload), Ptr(&workload), 0x1000, 0x100, Ptr("res"), 1, 0}) ==
        Err(0x8EEE00FF));
  CHECK(call.Call("4Mv9OXypBG8", {}) == Err(0x8EEE00FF));
  CHECK(call.Call("O0S96YnD04U", {}) == Err(0x8EEE00FF));

  // ── PM4 包发射：真实写入 DCB ─────────────────────────────────────────────
  std::printf("\n[PM4 包发射]\n");
  std::array<uint32_t, 64> draw_dcb{};
  // 7 dwords：header + [index_count, flags|2] + 3 dwords NOP
  CHECK(call.Call("GGsn7jMTxw4", {Ptr(draw_dcb.data()), 7, 3, 0}) == 0);
  const auto auto_draw = divaft::ParsePm4(draw_dcb.data(), 7);
  CHECK(auto_draw.commands.size() == 2);
  CHECK(auto_draw.commands[0].op == divaft::Pm4Op::DrawIndex);
  CHECK(auto_draw.commands[0].a == 3);         // index_count
  CHECK((auto_draw.commands[0].c & 2u) != 0);  // auto index 位
  CHECK(auto_draw.commands[1].op == divaft::Pm4Op::Nop);
  CHECK(draw_dcb[0] == divaft::Pm4MakeType3Header(divaft::kPm4DrawIndexAuto, 2, false, false));

  // 空间不足 → −1，且一个 dword 都不写
  std::array<uint32_t, 64> small{};
  CHECK(call.Call("GGsn7jMTxw4", {Ptr(small.data()), 4, 3, 0}) == Err(0xFFFFFFFF));
  CHECK(small[0] == 0);

  // flags 带非法位 → −1（与实机同校验）
  CHECK(call.Call("GGsn7jMTxw4", {Ptr(draw_dcb.data()), 7, 3, 0x4}) == Err(0xFFFFFFFF));

  // 着色器寄存器块：VS 需要 29 dwords，写 SH/CONTEXT 寄存器
  std::array<uint32_t, 64> vs_dcb{};
  const std::array<uint32_t, 12> vs_regs{0x12345000u, 0u,          0x00C00000u, 0x00000002u,
                                         2u,          0x00000001u, 0x00000040u, 0u,
                                         0u,          0u,          0u,          0u};
  CHECK(call.Call("gAhCn6UiU4Y", {Ptr(vs_dcb.data()), 29, Ptr(vs_regs.data()), 0}) == 0);
  const auto vs_pm4 = divaft::ParsePm4(vs_dcb.data(), vs_dcb.size());
  CHECK(vs_pm4.stats.reg_writes >= 6);  // 2 个 SH 寄存器 + 3 个 CONTEXT 寄存器
  CHECK(vs_pm4.stats.packets >= 5);

  // 地址高 32 位非 0 → 拒绝（实机同校验）
  auto bad_regs = vs_regs;
  bad_regs[1] = 1;
  CHECK(call.Call("gAhCn6UiU4Y", {Ptr(vs_dcb.data()), 29, Ptr(bad_regs.data()), 0}) ==
        Err(0xFFFFFFFF));

  // GS ring size：范围与对齐校验
  CHECK(call.Call("jtkqXpAOY6w", {0x400000, 0x400000}) == 0);
  CHECK(call.Call("jtkqXpAOY6w", {0x300000, 0x400000}) == 0x08000000);

  // 发射计数器
  CHECK(divaft::DivaxGnmPm4PacketCount() >= 2);
  CHECK(divaft::DivaxGnmPm4RejectCount() >= 2);
  divaft::DivaxGnmReset();
  return Summary("gnm");
}
