// divax-port — guest 映像运行时骨架测试
// 验证：加载→恒等映射→重定位→GOT 绑定→最小 CPU 取指→落入 HLE 桩→回调 guest 的整条链。
// 真 eboot 只验证映射/取指可达（指令由 AOT 产物负责）；受控合成映像验证执行闭环。
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/divax_guest_runtime.h"
#include "divaft/divax_guest_call.h"
#include "test_harness.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <vector>

using namespace divaft;
using namespace divax_test;

namespace {

constexpr const char* kProcessTimeNid = "4J2sUJmuHZQ";  // sceKernelGetProcessTime

// 合成最小映像：
//   0x00: 48 B8 imm64       MOV RAX, 0x1234567812345678
//   0x0A: FF 15 disp32      CALL [rip+disp32]  -> GOT 槽 @0x100（写入 HLE 桩地址）
//   0x10: 90                NOP
//   0x11: F4                HLT
//   0x40: 48 B8 2A..        guest 回调体：MOV RAX, 42
//   0x4A: C3                RET（回到哨兵 HLT）
//   0x100: GOT 槽（8B）
//   0x180: RELATIVE 重定位目标（写入 image_base + 0x50）
LoadResult MakeControlledImage() {
  LoadResult img;
  img.ok = true;
  img.image.assign(0x200, 0);
  img.image_size = 0x200;
  img.entry = 0;

  uint8_t* p = img.image.data();
  auto put = [&](size_t off, std::initializer_list<uint8_t> bs) {
    for (uint8_t b : bs) p[off++] = b;
  };
  // MOV RAX, imm64
  put(0x00, {0x48, 0xB8, 0x78, 0x56, 0x34, 0x12, 0x78, 0x56, 0x34, 0x12});
  // CALL [rip+0xF0]：下一条 rip=0x10，目标 GOT=0x100 -> disp=0xF0
  put(0x0A, {0xFF, 0x15, 0xF0, 0x00, 0x00, 0x00});
  put(0x10, {0x90});  // NOP
  put(0x11, {0xF4});  // HLT
  // guest 回调体：MOV RAX, 42 ; RET
  put(0x40, {0x48, 0xB8, 0x2A, 0, 0, 0, 0, 0, 0, 0, 0xC3});

  // 导入 GOT 槽（reloc_target=0x100, addend=0）
  img.imports.push_back({kProcessTimeNid, "", "", 0x100, 0});
  // RELATIVE 重定位（target=0x180, addend=0x50）
  img.relative_relocs.push_back({0x180, 0x50});
  return img;
}

struct NullBackend final : DivaxVideoBackend {
  bool Open(uint32_t, uint32_t) override { return true; }
  void Close() override {}
  void RegisterBuffers(uint32_t, uint32_t, std::span<const uint64_t>,
                       const DivaxBufferAttr&) override {}
  void UnregisterBuffers(uint32_t) override {}
  void Flip(int32_t, int32_t, int64_t) override {}
  void SubmitDone() override {}
  bool Submit(std::span<const DivaxCommandPair>, std::optional<uint32_t>) override { return true; }
};

void TestControlledExecution(const char* contract) {
  std::printf("\n[受控映像执行闭环]\n");
  NullBackend backend;
  DivaxGuestRuntime rt(contract, &backend);
  std::string err;
  CHECK(rt.Adopt(MakeControlledImage(), &err));
  if (!rt.loaded()) {
    std::printf("  adopt failed: %s\n", err.c_str());
    return;
  }
  CHECK(rt.image_base() != 0);
  CHECK(rt.entry() == rt.image_base());  // entry=0
  CHECK(rt.memory().Contains(rt.entry()));

  // 恒等映射：image_base 即宿主缓冲区地址；GOT 槽已被写入桩地址。
  const uint64_t stub = rt.bootstrap().trap().StubAddress(kProcessTimeNid);
  CHECK(stub != 0 && rt.IsTrap(stub));
  uint64_t got = rt.memory().Read<uint64_t>(rt.image_base() + 0x100);
  CHECK(got == stub);

  // RELATIVE 重定位已应用：image[0x180] == image_base + 0x50
  uint64_t reloc = rt.memory().Read<uint64_t>(rt.image_base() + 0x180);
  CHECK(reloc == rt.image_base() + 0x50);

  // 从入口执行：MOV RAX → CALL [GOT] → 落入 sceKernelGetProcessTime 桩 → NOP → HLT
  const uint64_t steps = rt.cpu().Run(100);
  CHECK(steps == 4);  // mov, call(trap), nop, hlt
  CHECK(rt.cpu().state().rip == rt.image_base() + 0x12);  // HLT 之后
  CHECK(rt.cpu().state().gpr[kRax] > 0);  // 桩返回微秒时刻
  CHECK(rt.cpu().stats().traps == 1);
  CHECK(rt.cpu().stats().decode_errors == 0);
  CHECK(rt.cpu().stats().mem_faults == 0);
  CHECK(rt.bootstrap().trap().stats().calls == 1);
  CHECK(rt.bootstrap().trap().stats().unknown == 0);
}

void TestGuestCallback(const char* contract) {
  std::printf("\n[host→guest 回调闭环]\n");
  NullBackend backend;
  DivaxGuestRuntime rt(contract, &backend);
  CHECK(rt.Adopt(MakeControlledImage()));
  rt.InstallGuestInvoke();
  CHECK(DivaxHasGuestInvoke());

  // 注入后 HLE 里的 DivaxInvokeGuest 会路由到本运行时的 CallGuest。
  // 回调体 @0x40：MOV RAX,42 ; RET -> 哨兵 HLT，返回 42。
  const uint64_t ret = DivaxInvokeGuest(rt.image_base() + 0x40, nullptr, 0);
  CHECK(ret == 42);
  CHECK(rt.stats().guest_calls == 1);

  DivaxGuestRuntime::UninstallGuestInvoke();
  CHECK(!DivaxHasGuestInvoke());
  // 卸载后返回 0。
  CHECK(DivaxInvokeGuest(rt.image_base() + 0x40, nullptr, 0) == 0);
}

void TestErrorPaths(const char* contract) {
  std::printf("\n[错误路径]\n");
  NullBackend backend;
  DivaxGuestRuntime rt(contract, &backend);
  CHECK(rt.Adopt(MakeControlledImage()));

  // 1) 越界取指 -> mem fault，不改 RIP 有效执行。
  rt.cpu().state().rip = 0xDEADBEEF;
  const auto bad = rt.cpu().Step();
  CHECK(bad.status == DivaxStepStatus::kMemFault);
  CHECK(rt.cpu().stats().mem_faults == 1);

  // 2) 未知桩地址 Dispatch -> unknown 计数，不改 RAX。
  DivaxRegs regs{};
  regs.gpr[kRax] = 0x1234;
  CHECK(rt.Dispatch(0xDEADBEEF, &regs) == 0);
  CHECK(rt.bootstrap().trap().stats().unknown == 1);
  CHECK(regs.gpr[kRax] == 0x1234);

  // 3) 不支持的 opcode -> decode error。
  rt.cpu().state().rip = rt.image_base() + 0x180;  // 全 0 区（重定位值高字节可能非 0，选 0x190）
  rt.cpu().state().rip = rt.image_base() + 0x190;
  const auto dec = rt.cpu().Step();
  CHECK(dec.status == DivaxStepStatus::kDecodeError);
  CHECK(rt.cpu().stats().decode_errors == 1);
}

void TestRealEbootMapping(const char* contract, const char* eboot) {
  DivaxGuestRuntime rt(contract);
  std::string err;
  if (!rt.Load(eboot, &err)) {
    std::printf("\n[真实 eboot 映射] 跳过（%s）\n", err.c_str());
    return;
  }
  std::printf("\n[真实 eboot 映射]\n");
  CHECK(rt.loaded());
  CHECK(rt.image_base() != 0);
  CHECK(rt.entry() == rt.image_base() + 0x3e2ff0);  // 实测 eboot entry vaddr
  CHECK(rt.memory().Contains(rt.entry()));
  // 入口指令可经最小 CPU 取指（不执行全部指令）。
  const uint8_t op = rt.memory().Read<uint8_t>(rt.entry());
  CHECK(op != 0 || rt.memory().Read<uint8_t>(rt.entry() + 1) != 0);
  // HLE 装配统计仍完整。
  CHECK(rt.bootstrap().stats().hle_bindings == 640);
  CHECK(rt.bootstrap().trap().StubAddress("zwY0YV91TTI") != 0);
  // Gnm GOT 槽指向桩。
  DivaxLoader loader;
  const auto image = loader.Load(eboot);
  for (const auto& im : image.imports) {
    if (im.nid != "zwY0YV91TTI") continue;
    const uint64_t stub = rt.bootstrap().trap().StubAddress(im.nid);
    CHECK(stub != 0);
    const uint64_t got = rt.memory().Read<uint64_t>(rt.image_base() + im.reloc_target);
    CHECK(got == stub + im.addend);
    break;
  }
}

}  // namespace

int main(int argc, char** argv) {
  const char* contract = argc > 1 ? argv[1] : "../../data/contract_divax.tsv";
  const char* eboot = "/workspace/ext/base/CUSA02908/eboot.bin";
  if (argc > 2) eboot = argv[2];
  TestControlledExecution(contract);
  TestGuestCallback(contract);
  TestErrorPaths(contract);
  TestRealEbootMapping(contract, eboot);
  return Summary("divax_guest_runtime");
}
