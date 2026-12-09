// divax-port — libScePad + libSceUserService HLE（DIVA X / CUSA02908）
//
// NID 来自 DIVA X 导入分析（contract_divax.tsv）。语义参考 shadPS4：
//   src/core/libraries/pad/pad.cpp / pad.h / pad_errors.h
//   src/core/libraries/system/userservice.cpp / userservice.h / userservice_error.h
// 逻辑用宿主标准库重写，不依赖 FEX/shadPS4，可本机编译测试。
//
// ── OrbisPadData 布局（x86-64 小端，偏移来自 shadPS4 pad.h）──────────────────
//   +0   buttons              u32
//   +4   leftStick            {u8 x; u8 y;}                      (2B)
//   +6   rightStick           {u8 x; u8 y;}                      (2B)
//   +8   analogButtons        {u8 l2; u8 r2; u8 pad[2];}         (4B)
//   +12  orientation          {f32 x,y,z,w;}                     (16B)
//   +28  acceleration         {f32 x,y,z;}                       (12B)
//   +40  angularVelocity      {f32 x,y,z;}                       (12B)
//   +52  touchData:
//          +52  touchNum      u8
//          +53  reserve[3]
//          +56  time_since_touch_held_down  u32
//          +60  touch[0]      {u16 x; u16 y; u8 id; u8 reserve[3];}  (8B)
//          +68  touch[1]      (8B)
//   +76  connected            bool (1B)
//   +77  (padding 到 +80 对齐 timestamp)
//   +80  timestamp            u64
//   ...  extensionUnitData / connectedCount / deviceUniqueData（本 HLE 置零）
//
// ── OrbisPadControllerInformation 布局（shadPS4 pad.h）─────────────────────
//   +0   touchPadInfo { f32 pixelDensity; {u16 x; u16 y;} resolution; } (8B)
//   +8   stickInfo    {u8 deadZoneLeft; u8 deadZoneRight;} (2B)
//   +10  connectionType u8
//   +11  connectedCount u8
//   +12  connected      bool
//   +13  (padding)
//   +16  deviceClass    u32 (enum)
//   +20  reserve[8]
//
// ── 错误码（PS4 32 位负数，返回时符号扩展到 uint64）──────────────────────────
//   ORBIS_PAD_ERROR_INVALID_ARG         0x80920001
//   ORBIS_PAD_ERROR_INVALID_HANDLE      0x80920003
//   ORBIS_PAD_ERROR_ALREADY_OPENED      0x80920004
//   ORBIS_PAD_ERROR_NOT_INITIALIZED     0x80920005
//   ORBIS_DEVICE_SERVICE_ERROR_INVALID_USER 0x809b0001
//   ORBIS_USER_SERVICE_ERROR_INVALID_ARGUMENT 0x80960005
//   ORBIS_USER_SERVICE_ERROR_NO_EVENT   0x80960007
//
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/hle_pad_userservice_divax.h"

#include <cstring>
#include <cstdint>
#include <ctime>
#include <mutex>
#include <set>
#include <map>
#include <deque>

namespace divaft {
namespace {

constexpr int ORBIS_OK = 0;

// 错误码以 int32 有符号保存，返回时符号扩展到 64 位（与 hle_rtc_sysmodule_divax 一致）。
constexpr int32_t ERR_PAD_INVALID_ARG = static_cast<int32_t>(0x80920001u);
constexpr int32_t ERR_PAD_INVALID_HANDLE = static_cast<int32_t>(0x80920003u);
constexpr int32_t ERR_PAD_NOT_INITIALIZED = static_cast<int32_t>(0x80920005u);
constexpr int32_t ERR_DEVICE_INVALID_USER = static_cast<int32_t>(0x809b0001u);
constexpr int32_t ERR_US_INVALID_ARG = static_cast<int32_t>(0x80960005u);
constexpr int32_t ERR_US_NO_EVENT = static_cast<int32_t>(0x80960007u);

uint64_t Err(int32_t e) {
  return static_cast<uint64_t>(static_cast<int64_t>(e));
}

// 当前时钟的微秒时间戳（供 OrbisPadData.timestamp）。
int64_t timespec_now_us() {
  struct timespec ts;
  clock_gettime(CLOCK_REALTIME, &ts);
  return static_cast<int64_t>(ts.tv_sec) * 1000000LL + ts.tv_nsec / 1000;
}

// ── Pad 共享状态 ────────────────────────────────────────────────────────────
std::mutex g_pad_mu;
bool g_pad_initialized = false;
int32_t g_next_handle = 1;
// (userId, type, index) → handle；以及 handle → 有效集合
struct OpenKey {
  int32_t user_id, type, index;
  bool operator<(const OpenKey& o) const {
    if (user_id != o.user_id) return user_id < o.user_id;
    if (type != o.type) return type < o.type;
    return index < o.index;
  }
};
std::map<OpenKey, int32_t> g_handle_map;
std::set<int32_t> g_valid_handles;

constexpr int32_t kUserIdSystem = 0xFF;  // ORBIS_USER_SERVICE_USER_ID_SYSTEM
constexpr int32_t kUserIdInvalid = -1;
constexpr int32_t kPortTypeRemoteControl = 4;  // ORBIS_PAD_PORT_TYPE_REMOTE_CONTROL
constexpr int32_t kMaxDataNum = 64;            // ORBIS_PAD_MAX_DATA_NUM

DivaxPadSnapshot DefaultSnapshot() {
  DivaxPadSnapshot s;
  s.touch_id[0] = 0;
  s.touch_id[1] = 1;
  return s;  // connected 恒为 1（FillPadData 写死），无按键
}

// 把一份快照填进 guest 的 OrbisPadData 缓冲（至少 120 字节）。
void FillPadData(uint64_t guest_buf, const DivaxPadSnapshot& s, uint64_t timestamp) {
  if (!guest_buf) return;
  uint8_t* d = reinterpret_cast<uint8_t*>(guest_buf);
  std::memset(d, 0, 120);
  *reinterpret_cast<uint32_t*>(d + 0) = s.buttons;       // buttons
  // 摇杆/模拟量保持 0（居中）
  d[52] = s.touch_num;                                   // touchData.touchNum
  for (int i = 0; i < 2 && i < s.touch_num; ++i) {
    uint8_t* t = d + 60 + i * 8;                         // touch[i]
    *reinterpret_cast<uint16_t*>(t + 0) = s.touch_x[i];  // x
    *reinterpret_cast<uint16_t*>(t + 2) = s.touch_y[i];  // y
    t[4] = s.touch_id[i];                                // id
  }
  d[76] = 1;                                             // connected = true
  *reinterpret_cast<uint64_t*>(d + 80) = timestamp;      // timestamp
}

// ── UserService 共享状态 ────────────────────────────────────────────────────
std::mutex g_us_mu;
bool g_us_initialized = false;
constexpr int32_t kDefaultUserId = 1;
struct UsEvent {
  int32_t event;   // 0=Login, 1=Logout
  int32_t user_id;
};
std::deque<UsEvent> g_us_events;

}  // namespace

// ═══════════════════════════ libScePad ═════════════════════════════════════
size_t RegisterPadDivaxHle(HleWire& wire, DivaxPadSource pad_source) {
  size_t n = 0;
  auto reg = [&](const char* nid, HleFn fn) {
    wire.Register(nid, "libScePad", nid, std::move(fn));
    ++n;
  };
  // 取当前快照：注入源优先，否则默认。
  auto snapshot = [pad_source]() -> DivaxPadSnapshot {
    return pad_source ? pad_source() : DefaultSnapshot();
  };

  // scePadInit() — 置 g_initialized，返回 OK
  reg("hv1luiJrqQM", [](const uint64_t*, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_pad_mu);
    g_pad_initialized = true;
    return ORBIS_OK;
  });

  // scePadOpen(userId, type, index, pParam) -> handle
  reg("xk0AcarP3V4", [](const uint64_t* a, unsigned) -> uint64_t {
    int32_t user_id = static_cast<int32_t>(a[0]);
    int32_t type = static_cast<int32_t>(a[1]);
    int32_t index = static_cast<int32_t>(a[2]);
    std::lock_guard<std::mutex> lk(g_pad_mu);
    if (!g_pad_initialized) return Err(ERR_PAD_NOT_INITIALIZED);
    if (user_id == kUserIdInvalid) return Err(ERR_DEVICE_INVALID_USER);
    // system 用户仅允许 remote control；普通用户不允许 remote control（对齐 shadPS4）
    if (user_id == kUserIdSystem && type != kPortTypeRemoteControl) {
      return Err(ERR_DEVICE_INVALID_USER);
    }
    if (user_id != kUserIdSystem && type == kPortTypeRemoteControl) {
      return Err(ERR_PAD_INVALID_ARG);
    }
    OpenKey key{user_id, type, index};
    auto it = g_handle_map.find(key);
    if (it != g_handle_map.end()) return Err(0x80920004);  // ALREADY_OPENED
    int32_t h = g_next_handle++;
    g_handle_map[key] = h;
    g_valid_handles.insert(h);
    return static_cast<uint64_t>(h);
  });

  // scePadRead(handle, pData, num) -> 读到的数据份数
  reg("q1cHNfGycLI", [snapshot](const uint64_t* a, unsigned) -> uint64_t {
    int32_t handle = static_cast<int32_t>(a[0]);
    uint64_t data = a[1];
    int32_t num = static_cast<int32_t>(a[2]);
    if (!data || num < 1 || num > kMaxDataNum) return Err(ERR_PAD_INVALID_ARG);
    {
      std::lock_guard<std::mutex> lk(g_pad_mu);
      if (!g_valid_handles.count(handle)) return Err(ERR_PAD_INVALID_HANDLE);
    }
    DivaxPadSnapshot s = snapshot();
    uint64_t ts = static_cast<uint64_t>(timespec_now_us());
    // 每份数据用同一快照（无历史缓冲），每份 120 字节步进。
    for (int i = 0; i < num; ++i) {
      FillPadData(data + static_cast<uint64_t>(i) * 120, s, ts);
    }
    return static_cast<uint64_t>(num);
  });

  // scePadReadState(handle, pData) -> 成功返回 OK（shadPS4: read<0 ? read : OK）
  reg("YndgXqQVV7c", [snapshot](const uint64_t* a, unsigned) -> uint64_t {
    int32_t handle = static_cast<int32_t>(a[0]);
    uint64_t data = a[1];
    if (!data) return Err(ERR_PAD_INVALID_ARG);
    {
      std::lock_guard<std::mutex> lk(g_pad_mu);
      if (!g_valid_handles.count(handle)) return Err(ERR_PAD_INVALID_HANDLE);
    }
    DivaxPadSnapshot s = snapshot();
    FillPadData(data, s, static_cast<uint64_t>(timespec_now_us()));
    return ORBIS_OK;
  });

  // scePadGetControllerInformation(handle, pInfo) -> OK
  reg("gjP9-KQzoUk", [](const uint64_t* a, unsigned) -> uint64_t {
    int32_t handle = static_cast<int32_t>(a[0]);
    uint64_t pinfo = a[1];
    if (!pinfo) return Err(ERR_PAD_INVALID_ARG);
    {
      std::lock_guard<std::mutex> lk(g_pad_mu);
      if (!g_valid_handles.count(handle)) return Err(ERR_PAD_INVALID_HANDLE);
    }
    uint8_t* d = reinterpret_cast<uint8_t*>(pinfo);
    std::memset(d, 0, 28);
    *reinterpret_cast<float*>(d + 0) = 1.0f;        // pixelDensity
    *reinterpret_cast<uint16_t*>(d + 4) = 1920;     // resolution.x
    *reinterpret_cast<uint16_t*>(d + 6) = 942;      // resolution.y
    d[8] = 1;                                       // deadZoneLeft
    d[9] = 1;                                       // deadZoneRight
    d[10] = 0;                                      // connectionType = LOCAL
    d[11] = 1;                                      // connectedCount
    d[12] = 1;                                      // connected = true
    *reinterpret_cast<uint32_t*>(d + 16) = 0;       // deviceClass = Standard
    return ORBIS_OK;
  });

  // scePadSetVibration(handle, pParam) -> OK（本机无震动硬件，记录型成功）
  reg("yFVnOdGxvZY", [](const uint64_t* a, unsigned) -> uint64_t {
    int32_t handle = static_cast<int32_t>(a[0]);
    uint64_t param = a[1];
    if (!param) return Err(ERR_PAD_INVALID_ARG);
    std::lock_guard<std::mutex> lk(g_pad_mu);
    if (!g_valid_handles.count(handle)) return Err(ERR_PAD_INVALID_HANDLE);
    return ORBIS_OK;
  });

  return n;
}

// ═════════════════════ libSceUserService ═══════════════════════════════════
size_t RegisterUserServiceDivaxHle(HleWire& wire) {
  size_t n = 0;
  auto reg = [&](const char* nid, HleFn fn) {
    wire.Register(nid, "libSceUserService", nid, std::move(fn));
    ++n;
  };

  // sceUserServiceInitialize(pParams) -> OK（shadPS4 为 dummy，直接 OK）
  reg("j3YMu1MVNNo", [](const uint64_t*, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_us_mu);
    g_us_initialized = true;
    return ORBIS_OK;
  });

  // sceUserServiceTerminate() -> OK
  reg("bwFjS+bX9mA", [](const uint64_t*, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_us_mu);
    g_us_initialized = false;
    return ORBIS_OK;
  });

  // sceUserServiceGetInitialUser(int* userId) -> OK，写入默认用户 ID
  reg("CdWp0oHWGr0", [](const uint64_t* a, unsigned) -> uint64_t {
    uint64_t out = a[0];
    if (!out) return Err(ERR_US_INVALID_ARG);
    std::lock_guard<std::mutex> lk(g_us_mu);
    *reinterpret_cast<int32_t*>(out) = kDefaultUserId;
    return ORBIS_OK;
  });

  // sceUserServiceGetEvent(OrbisUserServiceEvent* event) -> OK / NO_EVENT
  // 事件结构：+0 event(i32), +4 userId(i32)。无事件时返回 NO_EVENT。
  reg("yH17Q6NWtVg", [](const uint64_t* a, unsigned) -> uint64_t {
    uint64_t out = a[0];
    if (!out) return Err(ERR_US_INVALID_ARG);
    std::lock_guard<std::mutex> lk(g_us_mu);
    if (g_us_events.empty()) return Err(ERR_US_NO_EVENT);
    UsEvent e = g_us_events.front();
    g_us_events.pop_front();
    int32_t* evt = reinterpret_cast<int32_t*>(out);
    evt[0] = e.event;
    evt[1] = e.user_id;
    return ORBIS_OK;
  });

  return n;
}

void DivaxPushUserServiceEvent(int32_t event, int32_t user_id) {
  std::lock_guard<std::mutex> lk(g_us_mu);
  g_us_events.push_back(UsEvent{event, user_id});
}

}  // namespace divaft
