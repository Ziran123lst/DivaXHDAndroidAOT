// SPDX-License-Identifier: GPL-2.0-or-later
// AOT 宿主桩编组层测试：寄存器/栈/浮点参数编组、返回值写回、返回地址弹出，
// 以及经由本层调用真实 HLE（gamma 浮点参、scePadRead 写 guest 内存）的端到端路径。
#include "divaft/divax_host_trap.h"
#include "divaft/hle_pad_userservice_divax.h"
#include "divaft/hle_videoout_system_divax.h"

#include <array>
#include <bit>
#include <cstdio>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <vector>

using namespace divaft;

namespace {
int failures = 0;
#define CHECK(...) do { \
    if (!(__VA_ARGS__)) { std::printf("  FAIL: %d: %s\n", __LINE__, #__VA_ARGS__); ++failures; } \
    else std::printf("  ok:   %s\n", #__VA_ARGS__); \
  } while (0)

uint64_t Error(uint32_t code) { return static_cast<uint64_t>(std::bit_cast<int32_t>(code)); }
uint64_t Ptr(const void* p) { return reinterpret_cast<uint64_t>(p); }
uint32_t FloatBits(float f) { return std::bit_cast<uint32_t>(f); }
uint64_t DoubleBits(double d) { return std::bit_cast<uint64_t>(d); }

// 模拟一次 call：栈顶放返回地址，其后是第 7 个起的栈参。
struct GuestCall {
  // 12 槽：返回地址 + 8 个栈参 + 余量，保证编组层读满 8 个栈槽也不越界。
  std::vector<uint64_t> stack{0x1122334455667788ULL, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  DivaxRegs regs{};

  explicit GuestCall(uint64_t ret_addr = 0x1122334455667788ULL) {
    stack[0] = ret_addr;
    regs.gpr[kRsp] = Ptr(stack.data());
  }
  void SetIntArg(unsigned i, uint64_t v) {
    static constexpr unsigned kRegs[6] = {kRdi, kRsi, kRdx, kRcx, kR8, kR9};
    if (i < 6) regs.gpr[kRegs[i]] = v;
    else stack[1 + (i - 6)] = v;
  }
};

// 记录收到的参数。
struct Capture {
  std::vector<uint64_t> ints;
  std::vector<double> fps;
  unsigned count = 0;
  HleReturn ret{};
};

HostFn CaptureFn(Capture* c) {
  return [c](const uint64_t* a, unsigned n, const double* fp, HleReturn* r) -> uint64_t {
    c->ints.assign(a, a + n);
    c->fps.assign(fp, fp + 8);
    c->count = n;
    if (r) *r = c->ret;
    return 0x1234;
  };
}

void TestTrapTable() {
  std::printf("\n[桩表]\n");
  HleWire wire;
  wire.Register("NID_A", "libTest", "a", [](const uint64_t*, unsigned) { return 1ull; });
  wire.Register("NID_B", "libTest", "b", [](const uint64_t*, unsigned) { return 2ull; });
  DivaxHostTrap traps(wire);

  CHECK(traps.Allocate("NID_MISSING") == 0);
  const uint64_t a = traps.Allocate("NID_A");
  CHECK(a == traps.base());
  CHECK(traps.Allocate("NID_A") == a);
  const uint64_t b = traps.Allocate("NID_B");
  CHECK(b == a + DivaxHostTrap::kStubStride && traps.size() == 2);

  CHECK(traps.Contains(a) && traps.Contains(b));
  CHECK(!traps.Contains(a + 8));                     // 桩内偏移不是入口
  CHECK(!traps.Contains(a + 3 * DivaxHostTrap::kStubStride));  // 未分配
  CHECK(!traps.Contains(a - 8));                     // 桩区之外

  const std::string nids[] = {"NID_A", "NID_B", "NID_MISSING"};
  DivaxHostTrap fresh(wire);
  CHECK(fresh.AllocateAll(std::span<const std::string>(nids, 3)) == 2);
  CHECK(fresh.StubAddress("NID_MISSING") == 0);
  CHECK(fresh.StubAddress("NID_B") == fresh.base() + DivaxHostTrap::kStubStride);
}

void TestIntegerArgs() {
  std::printf("\n[整数参：6 寄存器 + 3 栈]\n");
  HleWire wire;
  Capture cap;
  wire.RegisterExt("NID_INT", "libTest", "ints", CaptureFn(&cap));
  DivaxHostTrap traps(wire);
  const uint64_t trap = traps.Allocate("NID_INT");

  GuestCall call;
  for (unsigned i = 0; i < 9; ++i) call.SetIntArg(i, 0x1000 + i);
  CHECK(traps.Dispatch(trap, &call.regs) == 0x1234);
  CHECK(cap.count == 14);  // HostFn 固定拿到 14 个整数槽（6 + 8 栈）
  bool ok = true;
  for (unsigned i = 0; i < 9; ++i) ok = ok && cap.ints[i] == 0x1000 + i;
  CHECK(ok);
  CHECK(cap.ints[9] == 0 && cap.ints[13] == 0);  // 未提供的栈槽为 0，不越界读
}

void TestFloatArgs() {
  std::printf("\n[浮点参：XMM0..7]\n");
  HleWire wire;
  Capture cap;
  wire.RegisterExt("NID_FP", "libTest", "fps", CaptureFn(&cap));
  DivaxHostTrap traps(wire);
  const uint64_t trap = traps.Allocate("NID_FP");

  GuestCall call;
  call.regs.xmm[0] = FloatBits(1.5f);          // float 参：低 32 位
  call.regs.xmm[1] = DoubleBits(2.25);         // double 参：全部 64 位
  call.regs.xmm[2] = FloatBits(-0.125f);
  call.regs.xmm[7] = DoubleBits(1e-3);
  traps.Dispatch(trap, &call.regs);

  CHECK(std::bit_cast<uint32_t>(static_cast<uint32_t>(std::bit_cast<uint64_t>(cap.fps[0]))) == FloatBits(1.5f));
  CHECK(std::bit_cast<float>(static_cast<uint32_t>(std::bit_cast<uint64_t>(cap.fps[0]))) == 1.5f);
  CHECK(cap.fps[1] == 2.25);
  CHECK(std::bit_cast<float>(static_cast<uint32_t>(std::bit_cast<uint64_t>(cap.fps[2]))) == -0.125f);
  CHECK(cap.fps[3] == 0.0 && cap.fps[6] == 0.0);
  CHECK(cap.fps[7] == 1e-3);
}

void TestReturnMarshalling() {
  std::printf("\n[返回值写回]\n");
  HleWire wire;
  Capture cap;
  wire.RegisterExt("NID_RET", "libTest", "ret", CaptureFn(&cap));
  DivaxHostTrap traps(wire);
  const uint64_t trap = traps.Allocate("NID_RET");

  {
    GuestCall call;
    traps.Dispatch(trap, &call.regs);
    CHECK(call.regs.gpr[kRax] == 0x1234);
    CHECK(call.regs.gpr[kRdx] == 0);  // 未声明 rdx_set 时不改写
  }
  {
    cap.ret = HleReturn{};
    cap.ret.fp = true;
    cap.ret.xmm0 = DoubleBits(0.5);
    cap.ret.xmm1 = FloatBits(3.0f);
    GuestCall call;
    call.regs.xmm[0] = 0;  // 覆盖旧值，确认由 HLE 写回
    traps.Dispatch(trap, &call.regs);
    CHECK(call.regs.xmm[0] == DoubleBits(0.5) && call.regs.xmm[1] == FloatBits(3.0f));
  }
  {
    cap.ret = HleReturn{};
    cap.ret.rdx_set = true;
    cap.ret.rdx = 0xfeedfacecafebeefULL;
    GuestCall call;
    traps.Dispatch(trap, &call.regs);
    CHECK(call.regs.gpr[kRdx] == 0xfeedfacecafebeefULL);
  }
}

void TestReturnAddressPop() {
  std::printf("\n[返回地址弹出]\n");
  HleWire wire;
  Capture cap;
  wire.RegisterExt("NID_POP", "libTest", "pop", CaptureFn(&cap));
  DivaxHostTrap traps(wire);
  const uint64_t trap = traps.Allocate("NID_POP");

  GuestCall call(0x4001234);
  const uint64_t sp_before = call.regs.gpr[kRsp];
  traps.Dispatch(trap, &call.regs);
  CHECK(call.regs.rip == 0x4001234);
  CHECK(call.regs.gpr[kRsp] == sp_before + 8);

  // 栈指针不可用：不崩、不弹地址、记一次 bad_sp
  GuestCall bad;
  bad.regs.gpr[kRsp] = 0;
  bad.regs.gpr[kRdi] = 0xabc;
  traps.Dispatch(trap, &bad.regs);
  CHECK(bad.regs.rip == 0 && bad.regs.gpr[kRsp] == 0);
  CHECK(bad.regs.gpr[kRax] == 0x1234);  // HLE 仍被调用
  CHECK(traps.stats().bad_sp == 1);

  // 未分配地址：不改动寄存器
  GuestCall miss;
  const uint64_t rax_before = miss.regs.gpr[kRax];
  CHECK(traps.Dispatch(traps.base() + 0x1000, &miss.regs) == 0);
  CHECK(miss.regs.gpr[kRax] == rax_before && miss.regs.rip == 0);
  CHECK(traps.stats().unknown == 1);
}

// ── 端到端：真实 HLE 经编组层被调用 ────────────────────────────────────────
struct Backend final : DivaxVideoBackend {
  float gamma = 0;
  bool Open(uint32_t, uint32_t) override { return true; }
  void Close() override {}
  void RegisterBuffers(uint32_t, uint32_t, std::span<const uint64_t>, const DivaxBufferAttr&) override {}
  void UnregisterBuffers(uint32_t) override {}
  void Flip(int32_t, int32_t, int64_t) override {}
  void SetGamma(float g) override { gamma = g; }
  bool Submit(std::span<const DivaxCommandPair>, std::optional<uint32_t>) override { return true; }
  void SubmitDone() override {}
};

void TestGammaThroughTrap() {
  std::printf("\n[端到端：VideoOut 浮点参经 XMM 传入]\n");
  HleWire wire;
  Backend backend;
  RegisterGraphicsDivaxHle(wire, &backend);
  DivaxHostTrap traps(wire);

  const uint64_t open = traps.Allocate("Up36PTk687E");
  const uint64_t set_gamma = traps.Allocate("DYhhWbJSeRg");
  const uint64_t adjust = traps.Allocate("pv9CI5VC+R0");
  CHECK(open && set_gamma && adjust && traps.Contains(set_gamma));

  GuestCall call_open;
  call_open.SetIntArg(0, 1);  // userId
  call_open.SetIntArg(1, 0);  // busType
  call_open.SetIntArg(2, 0);  // index
  const uint64_t handle = traps.Dispatch(open, &call_open.regs);
  CHECK(handle == 1);

  // sceVideoOutColorSettingsSetGamma(settings*, float gamma)：浮点参在 XMM0，写回 guest 内存。
  float settings = 0.25f;
  GuestCall call_gamma;
  call_gamma.SetIntArg(0, Ptr(&settings));
  call_gamma.regs.xmm[0] = FloatBits(1.5f);
  CHECK(traps.Dispatch(set_gamma, &call_gamma.regs) == 0);
  CHECK(settings == 1.5f);

  GuestCall call_bad;
  call_bad.SetIntArg(0, Ptr(&settings));
  call_bad.regs.xmm[0] = FloatBits(5.0f);  // 超出 [0.1, 2.0]
  CHECK(traps.Dispatch(set_gamma, &call_bad.regs) == Error(0x80290001));
  CHECK(settings == 1.5f);  // 未写入

  // sceVideoOutAdjustColor(handle, settings*)：从 guest 内存读 gamma 并下发后端。
  float adjust_settings = 0.75f;
  GuestCall call_adjust;
  call_adjust.SetIntArg(0, handle);
  call_adjust.SetIntArg(1, Ptr(&adjust_settings));
  CHECK(traps.Dispatch(adjust, &call_adjust.regs) == 0);
  CHECK(backend.gamma == 0.75f);
}

DivaxPadSnapshot g_snapshot{};
DivaxPadSnapshot PadSource() { return g_snapshot; }

void TestPadThroughTrap() {
  std::printf("\n[端到端：scePadOpen/Read 经桩写 guest 内存]\n");
  HleWire wire;
  RegisterPadDivaxHle(wire, &PadSource);
  DivaxHostTrap traps(wire);

  const uint64_t init = traps.Allocate("hv1luiJrqQM");
  const uint64_t open = traps.Allocate("xk0AcarP3V4");
  const uint64_t read = traps.Allocate("q1cHNfGycLI");
  CHECK(init && open && read);

  GuestCall call_init;
  CHECK(traps.Dispatch(init, &call_init.regs) == 0);

  GuestCall call_open;
  call_open.SetIntArg(0, 1);  // userId = 1
  call_open.SetIntArg(1, 0);  // type
  call_open.SetIntArg(2, 0);  // index
  const uint64_t handle = traps.Dispatch(open, &call_open.regs);
  CHECK(handle > 0 && traps.stats().calls == 2);

  g_snapshot.buttons = 0x4000;  // ORBIS_PAD_BUTTON_CROSS
  g_snapshot.touch_num = 1;
  g_snapshot.touch_x[0] = 100;
  g_snapshot.touch_y[0] = 200;

  std::array<uint8_t, 120> data{};
  data.fill(0x5a);
  GuestCall call_read;
  call_read.SetIntArg(0, handle);
  call_read.SetIntArg(1, Ptr(data.data()));  // guest 指针 = 宿主指针
  call_read.SetIntArg(2, 1);
  CHECK(traps.Dispatch(read, &call_read.regs) == 1);
  uint32_t buttons = 0;
  std::memcpy(&buttons, data.data(), sizeof(buttons));
  CHECK(buttons == 0x4000);
  CHECK(data[52] == 1 && data[76] == 1);
  uint16_t x = 0, y = 0;
  std::memcpy(&x, data.data() + 60, 2);
  std::memcpy(&y, data.data() + 62, 2);
  CHECK(x == 100 && y == 200);
  CHECK(data[119] == 0);  // 结构体内其余字节被清零（缓冲区 120 字节以内）
}

}  // namespace

int main(int argc, char** argv) {
  std::printf("== AOT 宿主桩编组层 ==\n");
  if (argc > 1) {
    HleWire wire;
    if (!wire.LoadContract(argv[1])) {
      std::printf("  契约加载失败: %s\n", argv[1]);
      return 1;
    }
    std::printf("  契约 %zu 条（本套测试不依赖契约内容）\n", wire.contract_size());
  }
  TestTrapTable();
  TestIntegerArgs();
  TestFloatArgs();
  TestReturnMarshalling();
  TestReturnAddressPop();
  TestGammaThroughTrap();
  TestPadThroughTrap();
  std::printf("\n结果: %s (%d 失败)\n", failures ? "FAILED" : "ALL PASS", failures);
  return failures ? 1 : 0;
}
