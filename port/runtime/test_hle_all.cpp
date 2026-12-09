// 统一入口测试：640 个 HLE 绑定（606 契约内 + 34 eboot gap）、无重复覆盖、各库抽查。
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/hle_divax_all.h"
#include "divaft/hle_wire.h"

#include <cstdint>
#include <cstdio>
#include <string>

using namespace divaft;

static int failures = 0;
#define CHECK(cond, msg) do { const std::string _m = (msg); \
    if (!(cond)) { std::printf("  FAIL: %s\n", _m.c_str()); ++failures; } \
    else std::printf("  ok:   %s\n", _m.c_str()); } while (0)

int main(int argc, char** argv) {
  const char* contract = argc > 1 ? argv[1] : "data/contract_divax.tsv";
  HleWire wire;
  CHECK(wire.LoadContract(contract), "加载契约");

  const size_t n = RegisterAllDivaxHle(wire);
  const size_t bound = wire.registered();
  std::printf("  统一入口注册: %zu，HleWire 绑定: %zu，契约: %zu\n",
              n, bound, wire.contract_size());
  CHECK(n == 640, "注册 640 个函数（606 契约内 + 34 eboot gap）");
  CHECK(bound == n, "HleWire 绑定数 = 注册数（无覆盖丢失）");

  // 各库抽查：必须命中实现，而不是落到兜底 stub。
  struct Spot { const char* nid; const char* what; };
  const Spot spots[] = {
      {"7H0iTOciTLo", "posix: pthread_mutex_lock"},
      {"18B2NS1y9UU", "rtc: sceRtcGetCurrentTick"},
      {"fMP5NHUOaMk", "sysmodule: sceSysmoduleIsLoaded"},
      {"hv1luiJrqQM", "pad: scePadInit"},
      {"CdWp0oHWGr0", "userservice: sceUserServiceGetInitialUser"},
      {"Up36PTk687E", "videoout: sceVideoOutOpen"},
      {"xbxNatawohc", "gnmdriver: sceGnmSubmitAndFlipCommandBuffers"},
      {"Vo5V8KAwCmk", "systemservice: sceSystemServiceHideSplashScreen"},
      {"b44anV2D7K0", "fios2: sceFiosFHOpenSync"},
      {"3HAgZPl1v+4", "fios2: sceFiosTerminate"},
      {"rTXw65xmLIA", "kernel: sceKernelAllocateDirectMemory"},
      {"Ou3iL1abvng", "kernel: stack_chk_fail"},
      {"fJnpuVVBbKk", "libc: operator new"},
      {"8zTFvBIAIN8", "libc: memset"},
      {"HlTPoZ-oY7Y", "gnm: sceGnmDrawIndex"},
      {"0BzLGljcwBo", "gnm: sceGnmDispatchDirect"},
      {"0z45PIH+SNI", "storage: sceSaveDataMount2"},
      {"U546k6orxQo", "audio: sceNgs2RackCreateWithAllocator"},
      {"CNNRoRYd8XI", "codec: sceVideodec2CreateDecoder"},
      {"lDqxaY1UbEo", "ui: sceMsgDialogInitialize"},
      {"thDt9upZlp8", "vr: sceHmdGetDeviceInformation"},
      {"BWY-qKM5hxE", "unknown: 未命名导入（记录型占位）"},
  };
  for (const auto& s : spots) {
    const HleBinding* b = wire.Resolve(s.nid);
    CHECK(b != nullptr, std::string("已绑定 ") + s.what);
  }

  // 每个绑定都应带库名与函数名（未知项的库名仍需正确）。
  size_t named = 0;
  for (const auto& s : spots) {
    const HleBinding* b = wire.Resolve(s.nid);
    if (b && !b->lib.empty()) ++named;
  }
  CHECK(named == sizeof(spots) / sizeof(spots[0]), "抽查项库名齐全");

  std::printf("\n结果: %s (%d 失败)\n", failures ? "FAILED" : "ALL PASS", failures);
  return failures ? 1 : 0;
}
