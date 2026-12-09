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

// 29 个未绑定 NID（全部由 bundled PRX 提供：18 libc + 11 Fios2）。
static const char* kBundledNids[] = {
    "EH-x713A99c", "DuW5ZqZv-70", "ob5xAW4ln-0", "tcVi5SivF7Q", "c41UEHVtiEA",
    "9yDWMxEFdJU", "CkY0AVa-frg", "VUzjXknPPBs", "zvl6nrvd0sE", "b-xTWRgI1qw",
    "6ei1eQn2WIc", "mnufPlYbnN0", "nlaojL9hDtA", "m5wN+SwZOR4", "fiOgmWkP+Xc",
    "uVRcM2yFdP4", "Lyx2DzUL7Lc", "iU0z6SdUNbI",
    "bfgo2Otmqz0", "X+7rIfY97Ps", "6jTNxzXckKU", "YlKCkfJL+Y8", "q8CfetImdIY",
    "w13Ojm7ON9o", "FdjoqFQOlt0", "OY8v8WDzn3s", "2wvqS7Odb6M", "vtHd00f0O50",
    "U6Qhv-QWXTc",
};

void TestBundledPrxLinking(const char* contract, const char* eboot) {
  NullBackend backend;
  DivaxGuestRuntime rt(contract, &backend);
  std::string err;
  if (!rt.Load(eboot, &err)) {
    std::printf("\n[bundled PRX 接线] 跳过（%s）\n", err.c_str());
    return;
  }
  std::printf("\n[bundled PRX 接线]\n");

  // 加载前：29 个 NID 无 HLE 桩，ResolveImport=0。
  const size_t before = rt.UnresolvedImportCount();
  CHECK(before == 29);
  for (const char* nid : kBundledNids) CHECK(rt.ResolveImport(nid) == 0);

  // 加载两个 bundled PRX。
  const char* base = "/workspace/ext/base/CUSA02908/sce_module/";
  std::string p1 = std::string(base) + "libc.prx";
  std::string p2 = std::string(base) + "libSceFios2.prx";
  const auto* libc = rt.LoadModule(p1, &err);
  CHECK(libc != nullptr);
  if (!libc) std::printf("  libc: %s\n", err.c_str());
  const auto* fios = rt.LoadModule(p2, &err);
  CHECK(fios != nullptr);
  if (!fios) std::printf("  fios: %s\n", err.c_str());
  if (!libc || !fios) return;

  CHECK(libc->exports.size() == 2165);
  CHECK(fios->exports.size() == 170);
  CHECK(libc->base != 0 && fios->base != 0);
  CHECK(libc->base != rt.image_base());  // 独立于主映像

  // 加载后：29 个全部解析为 PRX 导出地址（非 HLE 桩）。
  CHECK(rt.UnresolvedImportCount() == 0);
  size_t resolved = 0;
  for (const char* nid : kBundledNids) {
    const uint64_t addr = rt.ResolveImport(nid);
    CHECK(addr != 0);
    CHECK(!rt.IsTrap(addr));  // 是 PRX 导出，不是 HLE 桩
    if (addr) ++resolved;
  }
  CHECK(resolved == 29);

  // 逐 NID 核对地址确实来自 PRX 导出表（base + export.addr）。
  auto expect = [&](const DivaxBundledModule* m, const char* nid) -> uint64_t {
    auto it = m->exports.find(nid);
    return it == m->exports.end() ? 0 : it->second;
  };
  size_t from_libc = 0, from_fios = 0;
  for (const char* nid : kBundledNids) {
    const uint64_t addr = rt.ResolveImport(nid);
    const uint64_t e1 = expect(libc, nid), e2 = expect(fios, nid);
    if (e1) { CHECK(addr == e1); ++from_libc; }
    else if (e2) { CHECK(addr == e2); ++from_fios; }
    else CHECK(false);  // 必须来自其中一个 PRX
  }
  CHECK(from_libc == 18);
  CHECK(from_fios == 11);

  // LinkImports 把主映像 GOT 槽填成解析地址；未绑定降为 0。
  const auto stats = rt.LinkImports(rt.image());
  CHECK(stats.unresolved == 0);
  CHECK(stats.out_of_bounds == 0);
  CHECK(stats.bundled == 29);  // 29 个由 PRX 提供
  // 守恒：所有 GOT 槽要么走 HLE、要么走 PRX，无未解析/越界。
  CHECK(stats.hle + stats.bundled + stats.unresolved + stats.out_of_bounds ==
        rt.image()->imports.size());

  // 逐槽核对：image[reloc_target] == ResolveImport(nid) + addend。
  bool all_wired = true;
  for (const auto& im : rt.image()->imports) {
    uint64_t v = 0;
    std::memcpy(&v, rt.image()->image.data() + im.reloc_target, sizeof(v));
    if (v != rt.ResolveImport(im.nid) + im.addend) { all_wired = false; break; }
  }
  CHECK(all_wired);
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
  TestBundledPrxLinking(contract, eboot);
  return Summary("divax_guest_runtime");
}
