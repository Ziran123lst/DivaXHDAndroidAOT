// 单元测试：验证 DIVA X Posix HLE 注册与基本行为
// 编译：见 port/runtime/Makefile
#include "divaft/hle_posix_divax.h"
#include "divaft/hle_wire.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>

using namespace divaft;

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { std::printf("  FAIL: %s\n", msg); ++failures; } \
                              else std::printf("  ok:   %s\n", msg); } while (0)

int main(int argc, char** argv) {
  const char* contract = argc > 1 ? argv[1] : "data/contract_divax.tsv";
  HleWire wire;
  bool loaded = wire.LoadContract(contract);
  CHECK(loaded, "加载 DIVA X 契约");

  size_t n = RegisterPosixDivaxHle(wire);
  std::printf("  注册函数数: %zu\n", n);
  CHECK(n == 23, "注册 23 个 libScePosix 函数");

  // 契约中 libScePosix 的 23 个有名 NID 应全部解析到绑定
  const char* nids[] = {
    "bY-PO6JhzhQ","wuCroIGjt2g","AqBioC2vF3I","UqDGjXA5yUM",
    "mkx2fVhNMsg","RXXqi4CtF8w","2MOy+rUfuhQ","27bAgiJmOh0",
    "Op8TBGY5KHg","NN01qLRhiqU","ltCfaGr2JGE","7H0iTOciTLo",
    "2Z+PpY6CaJg","yS8U2TGCe1A","zHchY8ft5pk","JKyG3SWyA10",
    "euKRgm0Vn2M","2Q0z6rnBrTE","+U1R4WtXvoc","7Xl257M4VNI",
    "h9CcP3J0oVM","EotR8a3ASf4","B5GmVDKwpn0",
  };
  int resolved = 0;
  for (auto nid : nids) if (wire.Resolve(nid)) ++resolved;
  std::printf("  解析到绑定: %d/23\n", resolved);
  CHECK(resolved == 23, "全部 23 个 NID 可 Resolve");

  auto call = [&](const char* nid, const uint64_t* a, unsigned c) -> uint64_t {
    const HleBinding* b = wire.Resolve(nid);
    if (!b) return ~0ULL;
    uint64_t args[8] = {0};
    for (unsigned i = 0; i < c && i < 8; ++i) args[i] = a[i];
    return b->fn(args, c, nullptr, nullptr);
  };

  // pthread_self / equal
  uint64_t self = call("EotR8a3ASf4", nullptr, 0);
  CHECK(self != 0, "pthread_self 返回非零");
  uint64_t eq_args[] = {self, self};
  CHECK(call("7Xl257M4VNI", eq_args, 2) == 1, "pthread_equal(自身,自身)=1");
  uint64_t ne_args[] = {self, self + 1};
  CHECK(call("7Xl257M4VNI", ne_args, 2) == 0, "pthread_equal(自身,其他)=0");

  // mutex lock/unlock（lazy 创建句柄 0x1000）
  uint64_t h = 0x1000;
  CHECK(call("7H0iTOciTLo", &h, 1) == 0, "mutex_lock 成功（lazy 创建）");
  CHECK(call("2Z+PpY6CaJg", &h, 1) == 0, "mutex_unlock 成功");
  CHECK(call("ltCfaGr2JGE", &h, 1) == 0, "mutex_destroy 成功");
  CHECK(call("7H0iTOciTLo", &h, 1) == 0, "销毁后再次 lock 可重建");

  // cond signal/broadcast（lazy 创建）
  uint64_t ch = 0x2000;
  CHECK(call("2MOy+rUfuhQ", &ch, 1) == 0, "cond_signal 成功（lazy 创建）");
  CHECK(call("mkx2fVhNMsg", &ch, 1) == 0, "cond_broadcast 成功");
  CHECK(call("RXXqi4CtF8w", &ch, 1) == 0, "cond_destroy 成功");

  // nanosleep（极短）
  struct TS { int64_t sec, nsec; } ts{0, 1000000};  // 1ms
  uint64_t tsargs[] = {reinterpret_cast<uint64_t>(&ts)};
  CHECK(call("yS8U2TGCe1A", tsargs, 1) == 0, "nanosleep(1ms) 成功");

  // yield / attr 形式函数
  CHECK(call("B5GmVDKwpn0", nullptr, 0) == 0, "pthread_yield 成功");
  CHECK(call("zHchY8ft5pk", nullptr, 0) == 0, "attr_destroy 成功");
  CHECK(call("2Q0z6rnBrTE", nullptr, 0) == 0, "attr_setstacksize 成功");

  // 契约名反查（未知 NID 的 name 应从契约取到）
  CHECK(wire.ContractName("Op8TBGY5KHg") == "posix_pthread_cond_wait",
        "ContractName 反查函数名");

  divaft::DivaxPosixSyncCleanup();

  std::printf("\n结果: %s (%d 失败)\n", failures ? "FAILED" : "ALL PASS", failures);
  return failures ? 1 : 0;
}
