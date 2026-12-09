// 统一入口测试：69 个 HLE 绑定无重复。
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

  size_t n = RegisterAllDivaxHle(wire);
  std::printf("  统一入口注册: %zu\n", n);
  CHECK(n == 69, "注册 69 个函数");
  CHECK(wire.registered() == 69, "HleWire 绑定数 = 69（无覆盖）");

  // 抽查各库 NID
  CHECK(wire.Resolve("7H0iTOciTLo") != nullptr, "posix: mutex_lock 已绑定");
  CHECK(wire.Resolve("18B2NS1y9UU") != nullptr, "rtc: GetCurrentTick 已绑定");
  CHECK(wire.Resolve("fMP5NHUOaMk") != nullptr, "sysmodule: IsLoaded 已绑定");
  CHECK(wire.Resolve("hv1luiJrqQM") != nullptr, "pad: scePadInit 已绑定");
  CHECK(wire.Resolve("CdWp0oHWGr0") != nullptr, "userservice: GetInitialUser 已绑定");
  CHECK(wire.Resolve("Up36PTk687E") != nullptr, "videoout: sceVideoOutOpen 已绑定");
  CHECK(wire.Resolve("xbxNatawohc") != nullptr, "gnmdriver: SubmitAndFlip 已绑定");
  CHECK(wire.Resolve("Vo5V8KAwCmk") != nullptr, "systemservice: HideSplashScreen 已绑定");

  std::printf("\n结果: %s (%d 失败)\n", failures ? "FAILED" : "ALL PASS", failures);
  return failures ? 1 : 0;
}
