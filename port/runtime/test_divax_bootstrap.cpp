// divax-port — 运行时装配层端到端 smoke 测试
// 证明：契约 → 606 HLE → 宿主陷阱 → PM4 录制后端 整条链能本机跑通。
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/divax_bootstrap.h"
#include "test_harness.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <span>
#include <vector>

using namespace divaft;
using namespace divax_test;

namespace {
uint64_t Ptr(const void* p) { return reinterpret_cast<uint64_t>(p); }
constexpr uint32_t Header(uint32_t opcode, uint32_t body) {
  return (3u << 30) | ((body - 1) & 0x3FFF) << 16 | (opcode & 0xFF) << 8;
}

// 模拟一次 guest → 宿主桩调用：栈顶放返回地址，寄存器按 SysV 传前 6 个整数参。
struct GuestCall {
  std::vector<uint64_t> stack{0xAABBCCDDEEFF0011ULL, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  DivaxRegs regs{};
  explicit GuestCall(uint64_t ret = 0xAABBCCDDEEFF0011ULL) {
    stack[0] = ret;
    regs.gpr[kRsp] = Ptr(stack.data());
  }
  void SetIntArg(unsigned i, uint64_t v) {
    static constexpr unsigned kRegs[6] = {kRdi, kRsi, kRdx, kRcx, kR8, kR9};
    if (i < 6) regs.gpr[kRegs[i]] = v;
    else stack[1 + (i - 6)] = v;
  }
};

struct RecordingBackend final : DivaxVideoBackend {
  bool Open(uint32_t, uint32_t) override { return true; }
  void Close() override {}
  void RegisterBuffers(uint32_t, uint32_t, std::span<const uint64_t>,
                       const DivaxBufferAttr&) override {}
  void UnregisterBuffers(uint32_t) override {}
  void Flip(int32_t, int32_t, int64_t) override { ++flips; }
  void SubmitDone() override {}
  bool Submit(std::span<const DivaxCommandPair>, std::optional<uint32_t>) override {
    ++submits;
    return true;
  }
  int submits = 0;
  int flips = 0;
};

void TestAssembly(const char* contract) {
  std::printf("\n[装配统计]\n");
  RecordingBackend backend;
  DivaxBootstrap boot(&backend, contract);
  CHECK(boot.stats().contract_entries >= 646);
  CHECK(boot.stats().hle_bindings == 606);
  // 只有已绑定 NID 才分配桩；40 条 bundled 由 PRX 提供，不占桩位。
  CHECK(boot.stats().trap_stubs == boot.stats().hle_bindings);
  CHECK(boot.import_nids().size() >= 646);
  CHECK(boot.recorder() != nullptr);
  CHECK(boot.wire().Resolve("4J2sUJmuHZQ") != nullptr);  // sceKernelGetProcessTime
  CHECK(boot.wire().Resolve("zwY0YV91TTI") != nullptr);  // sceGnmSubmitCommandBuffers
}

void TestTrapCall(const char* contract) {
  std::printf("\n[经陷阱调用 HLE]\n");
  RecordingBackend backend;
  DivaxBootstrap boot(&backend, contract);

  const uint64_t stub = boot.trap().StubAddress("4J2sUJmuHZQ");
  CHECK(stub != 0 && boot.trap().Contains(stub));
  GuestCall call;
  const uint64_t ret = boot.trap().Dispatch(stub, &call.regs);
  // sceKernelGetProcessTime 返回微秒级时刻；非 0 且写回 RAX，返回地址被弹出。
  CHECK(ret > 0);
  CHECK(call.regs.gpr[kRax] == ret);
  CHECK(call.regs.rip == 0xAABBCCDDEEFF0011ULL);
  CHECK(call.regs.gpr[kRsp] == Ptr(call.stack.data()) + 8);
  CHECK(boot.trap().stats().calls == 1);
  CHECK(boot.trap().stats().unknown == 0 && boot.trap().stats().unbound == 0);
}

void TestSubmitThroughTrap(const char* contract) {
  std::printf("\n[经陷阱提交 → PM4 录制]\n");
  RecordingBackend backend;
  DivaxBootstrap boot(&backend, contract);

  // PM4：一次 DrawIndex2 + 一次 DispatchDirect。
  const std::vector<uint32_t> cb = {
      Header(divaft::kPm4DrawIndex2, 5), 64, 0x2000, 0, 30, 1,
      Header(divaft::kPm4DispatchDirect, 4), 4, 4, 1, 0,
  };
  const uint64_t draw[] = {Ptr(cb.data())};
  const uint32_t ds[] = {static_cast<uint32_t>(cb.size() * sizeof(uint32_t))};

  // Gnm submit ABI: (count, draw_addrs*, draw_bytes*, ccb_addrs*, ccb_bytes*)
  const uint64_t stub = boot.trap().StubAddress("zwY0YV91TTI");
  CHECK(stub != 0);
  GuestCall call;
  call.SetIntArg(0, 1);
  call.SetIntArg(1, Ptr(draw));
  call.SetIntArg(2, Ptr(ds));
  call.SetIntArg(3, 0);
  call.SetIntArg(4, 0);
  const uint64_t ret = boot.trap().Dispatch(stub, &call.regs);
  CHECK(ret == 0);  // ORBIS_OK
  CHECK(backend.submits == 1);

  // 图形路径走的是 PM4 录制装饰器：命令流被解析并记录。
  const auto* last = divaft::DivaxGraphicsPm4Last();
  CHECK(last != nullptr);
  CHECK(last->stats.draws == 1 && last->stats.dispatches == 1);
  CHECK(boot.recorder()->submissions() == 1);
  CHECK(divaft::DivaxGraphicsPm4Total()->draws == 1);
}

void TestUnknownStub(const char* contract) {
  std::printf("\n[未知桩处理]\n");
  RecordingBackend backend;
  DivaxBootstrap boot(&backend, contract);
  // 不在桩表的地址：unknown 计数 +1，不改寄存器。
  DivaxRegs regs{};
  regs.gpr[kRax] = 0x1234;
  CHECK(boot.trap().Dispatch(0xDEADBEEF, &regs) == 0);
  CHECK(boot.trap().stats().unknown == 1);
  CHECK(regs.gpr[kRax] == 0x1234);
}

// loader → bootstrap handoff：从真实 eboot 导入表装配桩并核对覆盖率。
void TestLoaderHandoff(const char* contract) {
  DivaxLoader loader;
  const auto image = loader.Load("/workspace/ext/base/CUSA02908/eboot.bin");
  if (!image.ok) {
    std::printf("\n[loader 装配] 跳过（无 eboot）\n");
    return;
  }
  std::printf("\n[loader → bootstrap 装配]\n");
  RecordingBackend backend;
  DivaxBootstrap boot(&backend, contract, image);
  CHECK(boot.stats().hle_bindings == 606);
  // CUSA02908 base eboot 实测：461 唯一导入，398 已绑定，63 未绑定
  // （含 bundled PRX 提供的与契约外的）。允许小版本差异用区间。
  CHECK(boot.stats().import_total >= 450 && boot.stats().import_total <= 500);
  CHECK(boot.stats().import_bound >= 380 && boot.stats().import_bound <= 430);
  CHECK(boot.stats().import_unbound > 0);
  CHECK(boot.stats().import_bound + boot.stats().import_unbound == boot.stats().import_total);
  CHECK(boot.stats().trap_stubs == boot.stats().import_bound);
  // eboot 里真实的 Gnm submit NID 必须从导入表拿到桩。
  CHECK(boot.trap().StubAddress("zwY0YV91TTI") != 0);

  // ── 导入 GOT 槽绑定：把桩地址写进 eboot 映像的导入槽 ────────────────────
  auto writable = loader.Load("/workspace/ext/base/CUSA02908/eboot.bin");
  CHECK(writable.ok);
  if (writable.ok) {
    const auto bind = boot.ApplyImportsToImage(&writable);
    // import_bound 统计的是唯一 NID；bind.bound 统计的是 GOT 槽（一个 NID 可有多个槽）。
    CHECK(bind.bound >= boot.stats().import_bound);
    CHECK(bind.bound + bind.unbound + bind.out_of_bounds == writable.imports.size());
    CHECK(bind.out_of_bounds == 0);
    // 逐槽核对：image[reloc_target] == StubAddress(nid) + addend。
    bool all_bound = true;
    for (const auto& im : writable.imports) {
      const uint64_t stub = boot.trap().StubAddress(im.nid);
      if (stub == 0) continue;  // 未绑定的导入本就跳过
      uint64_t v = 0;
      std::memcpy(&v, writable.image.data() + im.reloc_target, sizeof(v));
      if (v != stub + im.addend) { all_bound = false; break; }
    }
    CHECK(all_bound);
    // Gnm submit 的 GOT 槽必须指向它的桩地址。
    for (const auto& im : writable.imports) {
      if (im.nid != "zwY0YV91TTI") continue;
      uint64_t v = 0;
      std::memcpy(&v, writable.image.data() + im.reloc_target, sizeof(v));
      CHECK(v == boot.trap().StubAddress("zwY0YV91TTI"));
      break;
    }
  }
}
}  // namespace

int main(int argc, char** argv) {
  const char* contract = argc > 1 ? argv[1] : "../../data/contract_divax.tsv";
  TestAssembly(contract);
  TestTrapCall(contract);
  TestSubmitThroughTrap(contract);
  TestUnknownStub(contract);
  TestLoaderHandoff(contract);
  return Summary("divax_bootstrap");
}
