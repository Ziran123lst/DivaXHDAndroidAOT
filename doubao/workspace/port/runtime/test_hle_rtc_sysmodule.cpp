// 单元测试：DIVA X RTC + Sysmodule HLE
#include "divaft/hle_rtc_sysmodule_divax.h"
#include "divaft/hle_wire.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <string>

using namespace divaft;

static int failures = 0;
#define CHECK(cond, msg) do { const std::string _m = (msg); \
    if (!(cond)) { std::printf("  FAIL: %s\n", _m.c_str()); ++failures; } \
    else std::printf("  ok:   %s\n", _m.c_str()); } while (0)

struct RtcTick { uint64_t tick; };
struct RtcDateTime { uint16_t year,month,day,hour,minute,second; uint32_t microsecond; };

int main(int argc, char** argv) {
  const char* contract = argc > 1 ? argv[1] : "data/contract_divax.tsv";
  HleWire wire;
  CHECK(wire.LoadContract(contract), "加载契约");

  size_t n1 = RegisterRtcDivaxHle(wire);
  size_t n2 = RegisterSysmoduleDivaxHle(wire);
  std::printf("  RTC 注册 %zu, Sysmodule 注册 %zu\n", n1, n2);
  CHECK(n1 == 7, "RTC 注册 7 个函数");
  CHECK(n2 == 3, "Sysmodule 注册 3 个函数");

  auto call = [&](const char* nid, const uint64_t* a, unsigned c) -> uint64_t {
    const HleBinding* b = wire.Resolve(nid);
    if (!b) return ~0ULL;
    uint64_t args[8] = {0};
    for (unsigned i = 0; i < c && i < 8; ++i) args[i] = a[i];
    return b->fn(args, c, nullptr, nullptr);
  };

  // --- RTC ---
  RtcTick now{};
  uint64_t a0[] = {reinterpret_cast<uint64_t>(&now)};
  CHECK(call("18B2NS1y9UU", a0, 1) == 0, "GetCurrentTick 成功");
  CHECK(now.tick > 0xdcbffeff2bc000LL, "tick 大于 UNIX epoch");

  // tick -> DateTime -> tick 往返
  RtcDateTime dt{};
  uint64_t set_args[] = {reinterpret_cast<uint64_t>(&dt), reinterpret_cast<uint64_t>(&now)};
  CHECK(call("ueega6v3GUw", set_args, 2) == 0, "SetTick 成功");
  CHECK(dt.year >= 2020, "SetTick 年份合理");
  RtcTick round{};
  uint64_t get_args[] = {reinterpret_cast<uint64_t>(&dt), reinterpret_cast<uint64_t>(&round)};
  CHECK(call("8w-H19ip48I", get_args, 2) == 0, "GetTick 成功");
  // 允许 1 秒误差（tick->DateTime 丢微秒精度）
  int64_t diff = static_cast<int64_t>(round.tick) - static_cast<int64_t>(now.tick);
  CHECK(diff >= -1000000 && diff <= 1000000, "tick 往返误差 <1 秒 (实际 " + std::to_string(diff) + "us)");

  // 已知时间：2020-01-01 00:00:00 UTC
  RtcDateTime y2k{2020,1,1,0,0,0,0};
  int64_t unix_sec = 0;
  uint64_t tm_args[] = {reinterpret_cast<uint64_t>(&y2k), reinterpret_cast<uint64_t>(&unix_sec)};
  CHECK(call("BtqmpTRXHgk", tm_args, 2) == 0, "GetTime_t 成功");
  CHECK(unix_sec == 1577836800LL, "2020-01-01 = 1577836800 (实际 " + std::to_string(unix_sec) + ")");

  RtcDateTime back{};
  uint64_t st_args[] = {reinterpret_cast<uint64_t>(&back), static_cast<uint64_t>(1577836800LL)};
  CHECK(call("bDEVVP4bTjQ", st_args, 2) == 0, "SetTime_t 成功");
  CHECK(back.year==2020 && back.month==1 && back.day==1 && back.hour==0,
        "SetTime_t(1577836800) = 2020-01-01 00:00:00");

  // 空指针错误码
  uint64_t null_args[] = {0, 0};
  CHECK(call("18B2NS1y9UU", null_args, 1) == static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(0x80B50002))),
        "GetCurrentTick(nullptr) 返回 INVALID_POINTER");

  // --- Sysmodule ---
  uint64_t id[] = {42};
  CHECK(call("fMP5NHUOaMk", id, 1) == 0, "IsLoaded(42) 初始为 0");
  CHECK(call("g8cM39EUZ6o", id, 1) == 0, "LoadModule(42) 成功");
  CHECK(call("fMP5NHUOaMk", id, 1) == 1, "IsLoaded(42) 加载后为 1");
  CHECK(call("g8cM39EUZ6o", id, 1) == 0, "LoadModule(42) 重复加载幂等");
  CHECK(call("eR2bZFAAU0Q", id, 1) == 0, "UnloadModule(42) 成功");
  CHECK(call("fMP5NHUOaMk", id, 1) == 0, "IsLoaded(42) 卸载后为 0");

  std::printf("\n结果: %s (%d 失败)\n", failures ? "FAILED" : "ALL PASS", failures);
  return failures ? 1 : 0;
}
