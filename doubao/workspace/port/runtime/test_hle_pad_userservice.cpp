// 单元测试：DIVA X libScePad + libSceUserService HLE
#include "divaft/hle_pad_userservice_divax.h"
#include "divaft/hle_wire.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

using namespace divaft;

static int failures = 0;
#define CHECK(cond, msg) do { const std::string _m = (msg); \
    if (!(cond)) { std::printf("  FAIL: %s\n", _m.c_str()); ++failures; } \
    else std::printf("  ok:   %s\n", _m.c_str()); } while (0)

// 测试用注入源：固定返回一组已知按键/触摸状态。
static DivaxPadSnapshot g_test_pad;
static DivaxPadSnapshot TestPadSource() { return g_test_pad; }

// 误差码以 uint64 符号扩展返回（与实现一致）。
static uint64_t Err(int32_t e) { return static_cast<uint64_t>(static_cast<int64_t>(e)); }

int main(int argc, char** argv) {
  const char* contract = argc > 1 ? argv[1] : "data/contract_divax.tsv";
  HleWire wire;
  CHECK(wire.LoadContract(contract), "加载契约");

  size_t n1 = RegisterPadDivaxHle(wire, &TestPadSource);
  size_t n2 = RegisterUserServiceDivaxHle(wire);
  std::printf("  Pad 注册 %zu, UserService 注册 %zu\n", n1, n2);
  CHECK(n1 == 6, "Pad 注册 6 个函数");
  CHECK(n2 == 4, "UserService 注册 4 个函数");

  auto call = [&](const char* nid, const uint64_t* a, unsigned c) -> uint64_t {
    const HleBinding* b = wire.Resolve(nid);
    if (!b) return ~0ULL;
    uint64_t args[8] = {0};
    for (unsigned i = 0; i < c && i < 8; ++i) args[i] = a[i];
    return b->fn(args, c, nullptr, nullptr);
  };

  // ── libScePad ────────────────────────────────────────────────────────────
  // 未初始化时 scePadOpen 应失败
  uint64_t open_args[] = {1, 0, 0, 0};  // userId=1, type=0, index=0, param=0
  CHECK(call("xk0AcarP3V4", open_args, 4) == Err(0x80920005),
        "Open 未初始化返回 NOT_INITIALIZED");

  // scePadInit
  uint64_t noargs[] = {0};
  CHECK(call("hv1luiJrqQM", noargs, 0) == 0, "scePadInit 成功");

  // scePadOpen 成功，返回句柄
  uint64_t handle = call("xk0AcarP3V4", open_args, 4);
  CHECK(handle >= 1, "scePadOpen 返回有效句柄");

  // 重复 open（同 userId/type/index）应 ALREADY_OPENED
  CHECK(call("xk0AcarP3V4", open_args, 4) == Err(0x80920004),
        "重复 Open 返回 ALREADY_OPENED");

  // 设置注入状态并 scePadRead
  g_test_pad.buttons = 0x4000;  // Cross
  g_test_pad.touch_num = 2;
  g_test_pad.touch_x[0] = 100; g_test_pad.touch_y[0] = 200; g_test_pad.touch_id[0] = 0;
  g_test_pad.touch_x[1] = 300; g_test_pad.touch_y[1] = 400; g_test_pad.touch_id[1] = 1;
  alignas(8) uint8_t buf[2 * 120] = {0};
  uint64_t read_args[] = {handle, reinterpret_cast<uint64_t>(buf), 2};
  CHECK(call("q1cHNfGycLI", read_args, 3) == 2, "scePadRead 返回 2 份数据");
  CHECK(*reinterpret_cast<uint32_t*>(buf + 0) == 0x4000, "buttons 偏移 +0 正确");
  CHECK(buf[52] == 2, "touchNum 偏移 +52 正确");
  CHECK(*reinterpret_cast<uint16_t*>(buf + 60) == 100 &&
        *reinterpret_cast<uint16_t*>(buf + 62) == 200 && buf[64] == 0,
        "touch[0] 偏移 +60 正确");
  CHECK(*reinterpret_cast<uint16_t*>(buf + 68) == 300 &&
        *reinterpret_cast<uint16_t*>(buf + 70) == 400 && buf[72] == 1,
        "touch[1] 偏移 +68 正确");
  CHECK(buf[76] == 1, "connected 偏移 +76 = true");
  CHECK(*reinterpret_cast<uint64_t*>(buf + 80) > 0, "timestamp 偏移 +80 > 0");
  // 第二份数据步进 120 字节
  CHECK(*reinterpret_cast<uint32_t*>(buf + 120) == 0x4000, "第二份数据步进 120 字节");
  CHECK(buf[120 + 52] == 2, "第二份 touchNum 正确");

  // scePadRead 参数校验
  uint64_t bad_read[] = {handle, 0, 1};
  CHECK(call("q1cHNfGycLI", bad_read, 3) == Err(0x80920001), "Read 空指针返回 INVALID_ARG");
  uint64_t bad_num[] = {handle, reinterpret_cast<uint64_t>(buf), 0};
  CHECK(call("q1cHNfGycLI", bad_num, 3) == Err(0x80920001), "Read num=0 返回 INVALID_ARG");
  uint64_t bad_handle[] = {999, reinterpret_cast<uint64_t>(buf), 1};
  CHECK(call("q1cHNfGycLI", bad_handle, 3) == Err(0x80920003), "Read 无效句柄返回 INVALID_HANDLE");

  // scePadReadState
  alignas(8) uint8_t state_buf[120] = {0};
  uint64_t state_args[] = {handle, reinterpret_cast<uint64_t>(state_buf)};
  CHECK(call("YndgXqQVV7c", state_args, 2) == 0, "scePadReadState 成功");
  CHECK(*reinterpret_cast<uint32_t*>(state_buf + 0) == 0x4000, "ReadState buttons 正确");
  CHECK(state_buf[76] == 1, "ReadState connected = true");

  // scePadGetControllerInformation
  alignas(8) uint8_t info[28] = {0};
  uint64_t info_args[] = {handle, reinterpret_cast<uint64_t>(info)};
  CHECK(call("gjP9-KQzoUk", info_args, 2) == 0, "GetControllerInformation 成功");
  CHECK(*reinterpret_cast<float*>(info + 0) == 1.0f, "pixelDensity = 1.0");
  CHECK(*reinterpret_cast<uint16_t*>(info + 4) == 1920 &&
        *reinterpret_cast<uint16_t*>(info + 6) == 942, "resolution = 1920x942");
  CHECK(info[8] == 1 && info[9] == 1, "deadZoneLeft/Right = 1");
  CHECK(info[10] == 0 && info[11] == 1 && info[12] == 1, "connectionType/Count/connected 正确");
  CHECK(*reinterpret_cast<uint32_t*>(info + 16) == 0, "deviceClass = Standard");

  // scePadSetVibration
  uint8_t vib[2] = {128, 64};
  uint64_t vib_args[] = {handle, reinterpret_cast<uint64_t>(vib)};
  CHECK(call("yFVnOdGxvZY", vib_args, 2) == 0, "scePadSetVibration 成功");
  uint64_t vib_null[] = {handle, 0};
  CHECK(call("yFVnOdGxvZY", vib_null, 2) == Err(0x80920001), "SetVibration 空指针返回 INVALID_ARG");

  // ── libSceUserService ────────────────────────────────────────────────────
  CHECK(call("j3YMu1MVNNo", noargs, 0) == 0, "sceUserServiceInitialize 成功");
  int32_t uid = 0;
  uint64_t uid_args[] = {reinterpret_cast<uint64_t>(&uid)};
  CHECK(call("CdWp0oHWGr0", uid_args, 1) == 0, "GetInitialUser 成功");
  CHECK(uid == 1, "GetInitialUser 写入默认用户 ID=1");
  uint64_t uid_null[] = {0};
  CHECK(call("CdWp0oHWGr0", uid_null, 1) == Err(0x80960005), "GetInitialUser 空指针返回 INVALID_ARG");

  // 无事件时 GetEvent 返回 NO_EVENT
  alignas(8) uint8_t evt[8] = {0};
  uint64_t evt_args[] = {reinterpret_cast<uint64_t>(evt)};
  CHECK(call("yH17Q6NWtVg", evt_args, 1) == Err(0x80960007), "GetEvent 无事件返回 NO_EVENT");

  // 注入 Login 事件后 FIFO 取出
  DivaxPushUserServiceEvent(0, 1);
  DivaxPushUserServiceEvent(1, 1);
  CHECK(call("yH17Q6NWtVg", evt_args, 1) == 0, "GetEvent 取出 Login 成功");
  CHECK(reinterpret_cast<int32_t*>(evt)[0] == 0 && reinterpret_cast<int32_t*>(evt)[1] == 1,
        "Login 事件内容正确 (event=0,userId=1)");
  CHECK(call("yH17Q6NWtVg", evt_args, 1) == 0, "GetEvent 取出 Logout 成功");
  CHECK(reinterpret_cast<int32_t*>(evt)[0] == 1, "Logout 事件内容正确 (event=1)");
  CHECK(call("yH17Q6NWtVg", evt_args, 1) == Err(0x80960007), "事件取完后回到 NO_EVENT");

  CHECK(call("bwFjS+bX9mA", noargs, 0) == 0, "sceUserServiceTerminate 成功");

  std::printf("\n结果: %s (%d 失败)\n", failures ? "FAILED" : "ALL PASS", failures);
  return failures ? 1 : 0;
}
