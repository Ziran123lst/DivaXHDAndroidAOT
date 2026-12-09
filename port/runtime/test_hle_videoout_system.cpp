// 单元测试：DIVA X libSceVideoOut + libSceSystemService HLE
#include "divaft/hle_videoout_system_divax.h"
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

static uint64_t Err(int32_t e) { return static_cast<uint64_t>(static_cast<int64_t>(e)); }

// float -> uint64 位模式（模拟 XMM0 低 32 位放入整数参 a[1]）
static uint64_t FpBits(float f) {
  uint32_t u;
  std::memcpy(&u, &f, 4);
  return u;
}

int main(int argc, char** argv) {
  const char* contract = argc > 1 ? argv[1] : "data/contract_divax.tsv";
  HleWire wire;
  CHECK(wire.LoadContract(contract), "加载契约");

  size_t n1 = RegisterVideoOutDivaxHle(wire);  // 用默认空后端
  size_t n2 = RegisterSystemServiceDivaxHle(wire);
  std::printf("  VideoOut 注册 %zu, SystemService 注册 %zu\n", n1, n2);
  CHECK(n1 == 15, "VideoOut 注册 15 个函数");
  CHECK(n2 == 4, "SystemService 注册 4 个函数");

  auto call = [&](const char* nid, const uint64_t* a, unsigned c) -> uint64_t {
    const HleBinding* b = wire.Resolve(nid);
    if (!b) return ~0ULL;
    uint64_t args[8] = {0};
    for (unsigned i = 0; i < c && i < 8; ++i) args[i] = a[i];
    return b->fn(args, c, nullptr, nullptr);
  };

  // ── libSceVideoOut ────────────────────────────────────────────────────────
  uint64_t noargs[] = {0};
  // Open(userId=1, busType=0, index=0, param=0) -> handle=1
  uint64_t open_args[] = {1, 0, 0, 0};
  uint64_t handle = call("Up36PTk687E", open_args, 4);
  CHECK(handle == 1, "sceVideoOutOpen 返回句柄 1");
  // index != 0 -> INVALID_VALUE
  uint64_t bad_open[] = {1, 0, 1, 0};
  CHECK(call("Up36PTk687E", bad_open, 4) == Err(0x80290001), "Open index!=0 返回 INVALID_VALUE");

  // SetBufferAttribute(attr*, fmt=1, tiling=0, aspect=0, 1920,1080,1920)
  alignas(8) uint8_t attr[40] = {0};
  uint64_t attr_args[] = {reinterpret_cast<uint64_t>(attr), 1, 0, 0, 1920, 1080, 1920};
  CHECK(call("i6-sR91Wt-4", attr_args, 7) == 0, "sceVideoOutSetBufferAttribute 成功");
  CHECK(*reinterpret_cast<uint32_t*>(attr + 0) == 1, "BufferAttribute pixel_format 偏移 +0");
  CHECK(*reinterpret_cast<uint32_t*>(attr + 12) == 1920 &&
        *reinterpret_cast<uint32_t*>(attr + 16) == 1080, "BufferAttribute 分辨率 +12/+16");
  CHECK(*reinterpret_cast<uint32_t*>(attr + 20) == 1920, "BufferAttribute pitch +20");
  uint64_t attr_null[] = {0, 1, 0, 0, 1920, 1080, 1920};
  CHECK(call("i6-sR91Wt-4", attr_null, 7) == Err(0x80290002), "SetBufferAttribute 空指针 INVALID_ADDRESS");

  // RegisterBuffers(handle, start=0, addrs, num=2, attr*)
  uint64_t addrs[2] = {0x1000, 0x2000};
  uint64_t reg_args[] = {handle, 0, reinterpret_cast<uint64_t>(addrs), 2,
                         reinterpret_cast<uint64_t>(attr)};
  CHECK(call("w3BY+tAEiQY", reg_args, 5) == 0, "sceVideoOutRegisterBuffers 成功");
  uint64_t bad_reg[] = {handle, 0, 0, 2, reinterpret_cast<uint64_t>(attr)};
  CHECK(call("w3BY+tAEiQY", bad_reg, 5) == Err(0x80290002), "RegisterBuffers 空地址 INVALID_ADDRESS");
  uint64_t reg_bad_handle[] = {99, 0, reinterpret_cast<uint64_t>(addrs), 2,
                               reinterpret_cast<uint64_t>(attr)};
  CHECK(call("w3BY+tAEiQY", reg_bad_handle, 5) == Err(0x8029000B), "RegisterBuffers 无效句柄");

  // SubmitFlip(handle, index=0, flipMode=1, flipArg=42)
  uint64_t flip_args[] = {handle, 0, 1, 42};
  CHECK(call("U46NwOiJpys", flip_args, 4) == 0, "sceVideoOutSubmitFlip 成功");
  CHECK(call("U46NwOiJpys", flip_args, 4) == 0, "第二次 SubmitFlip 成功");
  uint64_t bad_flip[] = {handle, 16, 1, 0};
  CHECK(call("U46NwOiJpys", bad_flip, 4) == Err(0x8029000A), "SubmitFlip 越界索引 INVALID_INDEX");

  // GetFlipStatus(handle, status*)
  alignas(8) uint8_t status[64] = {0};
  uint64_t fs_args[] = {handle, reinterpret_cast<uint64_t>(status)};
  CHECK(call("SbU3dwp80lQ", fs_args, 2) == 0, "sceVideoOutGetFlipStatus 成功");
  CHECK(*reinterpret_cast<uint64_t*>(status + 0) == 2, "flip count = 2");
  CHECK(*reinterpret_cast<int64_t*>(status + 24) == -1, "flip_arg 默认 -1");
  CHECK(*reinterpret_cast<int32_t*>(status + 56) == 0, "current_buffer = 0");

  // IsFlipPending(handle) -> 0
  uint64_t isp_args[] = {handle};
  CHECK(call("zgXifHT9ErY", isp_args, 1) == 0, "IsFlipPending = 0");
  CHECK(DivaxVideoFlipCount() == 2, "空后端翻页计数 = 2");

  // GetResolutionStatus(handle, status*)
  alignas(8) uint8_t res[44] = {0};
  uint64_t res_args[] = {handle, reinterpret_cast<uint64_t>(res)};
  CHECK(call("6kPnj51T62Y", res_args, 2) == 0, "sceVideoOutGetResolutionStatus 成功");
  CHECK(*reinterpret_cast<int32_t*>(res + 0) == 1920 &&
        *reinterpret_cast<int32_t*>(res + 4) == 1080, "分辨率 1920x1080");
  CHECK(*reinterpret_cast<uint64_t*>(res + 16) == 3, "refresh_rate = 59.94Hz(3)");
  CHECK(*reinterpret_cast<float*>(res + 24) == 50.0f, "screen_size = 50 inch");

  // SetFlipRate(handle, 60)
  uint64_t rate_args[] = {handle, 60};
  CHECK(call("CBiu4mCE1DA", rate_args, 2) == 0, "sceVideoOutSetFlipRate 成功");

  // Vblank events
  uint64_t add_vb[] = {5, handle, 0};  // equeue=5
  CHECK(call("Xru92wHJRmg", add_vb, 3) == 0, "AddVblankEvent 成功");
  uint64_t del_vb[] = {5, handle};
  CHECK(call("oNOQn3knW6s", del_vb, 2) == 0, "DeleteVblankEvent 成功");
  uint64_t add_vb_bad[] = {0, handle, 0};
  CHECK(call("Xru92wHJRmg", add_vb_bad, 3) == Err(0x8029000C), "AddVblankEvent 空 equeue INVALID_EVENT_QUEUE");

  // ColorSettingsSetGamma
  alignas(8) uint8_t gamma_buf[16] = {0};
  uint64_t gamma_args[] = {reinterpret_cast<uint64_t>(gamma_buf), FpBits(1.0f)};
  CHECK(call("DYhhWbJSeRg", gamma_args, 2) == 0, "ColorSettingsSetGamma(1.0) 成功");
  CHECK(*reinterpret_cast<float*>(gamma_buf) == 1.0f, "gamma 写入 = 1.0");
  uint64_t bad_gamma[] = {reinterpret_cast<uint64_t>(gamma_buf), FpBits(5.0f)};
  CHECK(call("DYhhWbJSeRg", bad_gamma, 2) == Err(0x80290001), "gamma=5.0 返回 INVALID_VALUE");

  // AdjustColor(handle, settings*)
  uint64_t adj_args[] = {handle, reinterpret_cast<uint64_t>(gamma_buf)};
  CHECK(call("pv9CI5VC+R0", adj_args, 2) == 0, "sceVideoOutAdjustColor 成功");

  // ModeSetAny_(mode*, size) -> memset 0xFF, size 写回
  uint8_t mode[32] = {0};
  uint64_t mode_args[] = {reinterpret_cast<uint64_t>(mode), 32};
  CHECK(call("pjkDsgxli6c", mode_args, 2) == 0, "sceVideoOutModeSetAny_ 成功");
  // shadPS4：先 memset 0xFF，再把 size(uint32) 写到 +0..+3，故 +4 起仍是 0xFF
  CHECK(mode[4] == 0xFF && mode[31] == 0xFF, "ModeSetAny_ 除 size 外全 0xFF");
  CHECK(*reinterpret_cast<uint32_t*>(mode) == 32, "Mode->size = 32");

  // ConfigureOutputMode_(handle, reserved=0, mode*) -> OK
  uint64_t cfg_args[] = {handle, 0, reinterpret_cast<uint64_t>(mode), 0, 32, 0};
  CHECK(call("N1bEoJ4SRw4", cfg_args, 6) == 0, "ConfigureOutputMode_ 成功");
  uint64_t cfg_bad[] = {handle, 1, reinterpret_cast<uint64_t>(mode), 0, 32, 0};
  CHECK(call("N1bEoJ4SRw4", cfg_bad, 6) == Err(0x80290001), "ConfigureOutputMode_ reserved!=0 INVALID_VALUE");

  // UnregisterBuffers(handle, attrIndex)
  uint64_t unreg_args[] = {handle, 0};
  CHECK(call("N5KDtkIjjJ4", unreg_args, 2) == 0, "sceVideoOutUnregisterBuffers 成功");

  // ── libSceSystemService ───────────────────────────────────────────────────
  CHECK(call("Vo5V8KAwCmk", noargs, 0) == 0, "sceSystemServiceHideSplashScreen 成功");

  alignas(8) uint8_t safe[132] = {0};
  uint64_t safe_args[] = {reinterpret_cast<uint64_t>(safe)};
  CHECK(call("1n37q1Bvc5Y", safe_args, 1) == 0, "GetDisplaySafeAreaInfo 成功");
  CHECK(*reinterpret_cast<float*>(safe) == 1.0f, "safe area ratio = 1.0");
  uint64_t safe_null[] = {0};
  CHECK(call("1n37q1Bvc5Y", safe_null, 1) == Err(0x80A10003), "GetDisplaySafeAreaInfo 空指针 PARAMETER");

  alignas(8) uint8_t ss_status[16] = {0};
  uint64_t ss_status_args[] = {reinterpret_cast<uint64_t>(ss_status)};
  CHECK(call("rPo6tV8D9bM", ss_status_args, 1) == 0, "sceSystemServiceGetStatus 成功");
  CHECK(*reinterpret_cast<int32_t*>(ss_status + 0) == 0, "event_num = 0");
  CHECK(ss_status[6] == 1, "is_cpu_mode7_cpu_normal = true");

  // ReceiveEvent 无事件 -> NO_EVENT
  alignas(8) uint8_t ss_evt[64] = {0};
  uint64_t ss_evt_args[] = {reinterpret_cast<uint64_t>(ss_evt)};
  CHECK(call("656LMQSrg6U", ss_evt_args, 1) == Err(0x80A10004), "ReceiveEvent 无事件 NO_EVENT");

  // 注入事件（UrlOpen=0x10000006, LaunchApp=0x10000007）
  int32_t url_payload[2] = {0x10000006, 0};
  DivaxPushSystemServiceEvent(0x10000006, url_payload, sizeof(url_payload));
  CHECK(call("656LMQSrg6U", ss_evt_args, 1) == 0, "ReceiveEvent 取出 UrlOpen 成功");
  CHECK(*reinterpret_cast<int32_t*>(ss_evt) == 0x10000006, "事件类型 = UrlOpen");
  CHECK(*reinterpret_cast<int32_t*>(ss_evt + 4) == 0x10000006, "事件参数已拷贝");
  CHECK(call("656LMQSrg6U", ss_evt_args, 1) == Err(0x80A10004), "事件取完回到 NO_EVENT");

  std::printf("\n结果: %s (%d 失败)\n", failures ? "FAILED" : "ALL PASS", failures);
  return failures ? 1 : 0;
}
