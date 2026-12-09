// divax-port — libSceVideoOut + libSceSystemService HLE（DIVA X / CUSA02908）
//
// NID 来自 DIVA X 导入分析（contract_divax.tsv），与 shadPS4 Export 完全一致。
// 语义/布局参考 shadPS4 videoout 与 systemservice。用宿主标准库重写，可本机测试。
//
// ── 错误码（32 位负数，返回时符号扩展到 uint64）──────────────────────────────
//   ORBIS_VIDEO_OUT_ERROR_INVALID_VALUE      0x80290001
//   ORBIS_VIDEO_OUT_ERROR_INVALID_ADDRESS    0x80290002
//   ORBIS_VIDEO_OUT_ERROR_INVALID_INDEX      0x8029000A
//   ORBIS_VIDEO_OUT_ERROR_INVALID_HANDLE     0x8029000B
//   ORBIS_VIDEO_OUT_ERROR_INVALID_EVENT_QUEUE 0x8029000C
//   ORBIS_SYSTEM_SERVICE_ERROR_PARAMETER     0x80A10003
//   ORBIS_SYSTEM_SERVICE_ERROR_NO_EVENT      0x80A10004
//
// ── 关键结构布局（shadPS4 x86-64 小端）──────────────────────────────────────
//   BufferAttribute(40B): +0 pixel_format +4 tiling +8 aspect(i32) +12 w +16 h
//                         +20 pitch +24 option +28 reserved0(u32) +32 reserved1(u64)
//   FlipStatus(64B):      +0 count(u64) +8 process_time(u64) +16 tsc(u64)
//                         +24 flip_arg(i64=-1) +32 submit_tsc(u64) +40 reserved0(u64)
//                         +48 gc_queue_num(i32) +52 flip_pending_num(i32)
//                         +56 current_buffer(i32=-1) +60 reserved1(u32)
//   ResolutionStatus(44B):+0 full_w +4 full_h +8 pane_w +12 pane_h +16 refresh(u64=3)
//                         +24 screen_inch(f32=50) +28 flags(u16) +30 reserved(u16) +32 reserved[3](u32)
//   ColorSettings(16B):   +0 gamma(f32) +4 reserved[3](u32)
//   SysServiceStatus:     +0 event_num(i32) +4..9 各 bool 标志
//   SysServiceSafeArea(132B): +0 ratio(f32=1.0) +4 reserved[128]
//
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/hle_videoout_system_divax.h"

#include <cstring>
#include <cstdint>
#include <ctime>
#include <mutex>
#include <deque>
#include <vector>

namespace divaft {
namespace {

constexpr int ORBIS_OK = 0;
constexpr int32_t ERR_INVALID_VALUE = static_cast<int32_t>(0x80290001u);
constexpr int32_t ERR_INVALID_ADDRESS = static_cast<int32_t>(0x80290002u);
constexpr int32_t ERR_INVALID_INDEX = static_cast<int32_t>(0x8029000Au);
constexpr int32_t ERR_INVALID_HANDLE = static_cast<int32_t>(0x8029000Bu);
constexpr int32_t ERR_INVALID_EQUEUE = static_cast<int32_t>(0x8029000Cu);
constexpr int32_t ERR_SS_PARAMETER = static_cast<int32_t>(0x80A10003u);
constexpr int32_t ERR_SS_NO_EVENT = static_cast<int32_t>(0x80A10004u);

uint64_t Err(int32_t e) {
  return static_cast<uint64_t>(static_cast<int64_t>(e));
}

// ── 记录型空后端（默认）──────────────────────────────────────────────────────
class NullVideoBackend final : public DivaxVideoBackend {
 public:
  bool Open(uint32_t w, uint32_t h) override { w_ = w; h_ = h; open_ = true; return true; }
  void Close() override { open_ = false; }
  void SetBufferAttribute(const DivaxBufferAttr& a) override { attr_ = a; }
  void RegisterBuffers(uint32_t, const uint64_t*, uint32_t num) override { buffers_ += num; }
  void UnregisterBuffers(uint32_t) override {}
  void Flip(int32_t, int64_t) override { ++flips_; }
  void WaitVblank() override { ++vblanks_; }
  uint64_t flips() const override { return flips_; }
  uint64_t cmdbufs() const override { return 0; }
  uint32_t width() const { return w_; }
  uint32_t height() const { return h_; }
  bool is_open() const { return open_; }
  DivaxBufferAttr attr() const { return attr_; }
 private:
  uint32_t w_ = 0, h_ = 0;
  bool open_ = false;
  DivaxBufferAttr attr_;
  uint64_t flips_ = 0, buffers_ = 0, vblanks_ = 0;
};

// ── VideoOut 端口状态 ────────────────────────────────────────────────────────
struct Port {
  bool is_open = true;
  int32_t flip_rate = 0;
  uint64_t flip_count = 0;
  int32_t current_buffer = -1;
  bool registered = false;
  DivaxBufferAttr attr;
};

std::mutex g_vo_mu;
int32_t g_next_handle = 1;
std::vector<Port> g_ports;  // index = handle - 1
DivaxVideoBackend* g_backend = nullptr;
NullVideoBackend g_null_backend;

DivaxVideoBackend& Backend() { return g_backend ? *g_backend : g_null_backend; }

Port* GetPort(int32_t handle) {
  if (handle < 1) return nullptr;
  size_t idx = static_cast<size_t>(handle - 1);
  if (idx >= g_ports.size()) return nullptr;
  return &g_ports[idx];
}

// ── SystemService 事件队列 ───────────────────────────────────────────────────
std::mutex g_ss_mu;
struct SsEvent {
  int32_t event_type;
  std::vector<uint8_t> param;
};
std::deque<SsEvent> g_ss_events;

void FillResolutionStatus(uint8_t* d) {
  std::memset(d, 0, 44);
  *reinterpret_cast<int32_t*>(d + 0) = 1920;   // full_width
  *reinterpret_cast<int32_t*>(d + 4) = 1080;   // full_height
  *reinterpret_cast<int32_t*>(d + 8) = 1920;   // pane_width
  *reinterpret_cast<int32_t*>(d + 12) = 1080;  // pane_height
  *reinterpret_cast<uint64_t*>(d + 16) = 3;    // refresh_rate = 59.94Hz
  *reinterpret_cast<float*>(d + 24) = 50.0f;   // screen_size_in_inch
}

void FillFlipStatus(uint8_t* d, const Port& port) {
  std::memset(d, 0, 64);
  *reinterpret_cast<uint64_t*>(d + 0) = port.flip_count;   // count
  *reinterpret_cast<int64_t*>(d + 24) = -1;                // flip_arg
  *reinterpret_cast<int32_t*>(d + 48) = 0;                 // gc_queue_num
  *reinterpret_cast<int32_t*>(d + 52) = 0;                 // flip_pending_num
  *reinterpret_cast<int32_t*>(d + 56) = port.current_buffer;
}

}  // namespace

// ════════════════════════ libSceVideoOut ════════════════════════════════════
size_t RegisterVideoOutDivaxHle(HleWire& wire, DivaxVideoBackend* backend) {
  g_backend = backend;
  size_t n = 0;
  auto reg = [&](const char* nid, HleFn fn) {
    wire.Register(nid, "libSceVideoOut", nid, std::move(fn));
    ++n;
  };

  // sceVideoOutOpen(userId, busType, index, param) -> handle
  reg("Up36PTk687E", [](const uint64_t* a, unsigned) -> uint64_t {
    int32_t bus_type = static_cast<int32_t>(a[1]);
    int32_t index = static_cast<int32_t>(a[2]);
    (void)bus_type;  // shadPS4 ASSERT(busType==MAIN)，本机宽松处理
    if (index != 0) return Err(ERR_INVALID_VALUE);
    std::lock_guard<std::mutex> lk(g_vo_mu);
    if (g_ports.size() >= 4) return Err(0x80290009);  // RESOURCE_BUSY
    int32_t handle = g_next_handle++;
    g_ports.push_back(Port{});
    // 默认 1920x1080；实际尺寸由后续 SetBufferAttribute 更新
    Backend().Open(1920, 1080);
    return static_cast<uint64_t>(handle);
  });

  // sceVideoOutSetBufferAttribute(attr*, pixelFormat, tiling, aspect, w, h, pitch)
  reg("i6-sR91Wt-4", [](const uint64_t* a, unsigned) -> uint64_t {
    uint64_t out = a[0];
    if (!out) return Err(ERR_INVALID_ADDRESS);
    DivaxBufferAttr attr;
    attr.pixel_format = static_cast<uint32_t>(a[1]);
    attr.tiling_mode = static_cast<uint32_t>(a[2]);
    attr.aspect_ratio = static_cast<int32_t>(a[3]);
    attr.width = static_cast<uint32_t>(a[4]);
    attr.height = static_cast<uint32_t>(a[5]);
    attr.pitch_in_pixel = static_cast<uint32_t>(a[6]);
    // 填 guest BufferAttribute（40B）
    uint8_t* d = reinterpret_cast<uint8_t*>(out);
    std::memset(d, 0, 40);
    *reinterpret_cast<uint32_t*>(d + 0) = attr.pixel_format;
    *reinterpret_cast<uint32_t*>(d + 4) = attr.tiling_mode;
    *reinterpret_cast<int32_t*>(d + 8) = attr.aspect_ratio;
    *reinterpret_cast<uint32_t*>(d + 12) = attr.width;
    *reinterpret_cast<uint32_t*>(d + 16) = attr.height;
    *reinterpret_cast<uint32_t*>(d + 20) = attr.pitch_in_pixel;
    // option=0 (NONE)
    std::lock_guard<std::mutex> lk(g_vo_mu);
    // 更新最近打开的端口属性；后端也接收
    if (!g_ports.empty()) g_ports.back().attr = attr;
    Backend().SetBufferAttribute(attr);
    return ORBIS_OK;
  });

  // sceVideoOutRegisterBuffers(handle, startIndex, addresses, bufferNum, attr*)
  reg("w3BY+tAEiQY", [](const uint64_t* a, unsigned) -> uint64_t {
    int32_t handle = static_cast<int32_t>(a[0]);
    int32_t start = static_cast<int32_t>(a[1]);
    uint64_t addrs = a[2];
    int32_t num = static_cast<int32_t>(a[3]);
    if (!addrs || !a[4]) return Err(ERR_INVALID_ADDRESS);
    std::lock_guard<std::mutex> lk(g_vo_mu);
    Port* port = GetPort(handle);
    if (!port || !port->is_open) return Err(ERR_INVALID_HANDLE);
    port->registered = true;
    Backend().RegisterBuffers(static_cast<uint32_t>(start),
                              reinterpret_cast<const uint64_t*>(addrs),
                              static_cast<uint32_t>(num));
    return ORBIS_OK;
  });

  // sceVideoOutUnregisterBuffers(handle, attributeIndex)
  reg("N5KDtkIjjJ4", [](const uint64_t* a, unsigned) -> uint64_t {
    int32_t handle = static_cast<int32_t>(a[0]);
    std::lock_guard<std::mutex> lk(g_vo_mu);
    Port* port = GetPort(handle);
    if (!port || !port->is_open) return Err(ERR_INVALID_HANDLE);
    port->registered = false;
    Backend().UnregisterBuffers(static_cast<uint32_t>(a[1]));
    return ORBIS_OK;
  });

  // sceVideoOutSetFlipRate(handle, rate)
  reg("CBiu4mCE1DA", [](const uint64_t* a, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_vo_mu);
    Port* port = GetPort(static_cast<int32_t>(a[0]));
    if (!port) return Err(ERR_INVALID_HANDLE);
    port->flip_rate = static_cast<int32_t>(a[1]);
    return ORBIS_OK;
  });

  // sceVideoOutIsFlipPending(handle) -> pending 数（本机翻页即时完成，恒 0）
  reg("zgXifHT9ErY", [](const uint64_t* a, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_vo_mu);
    Port* port = GetPort(static_cast<int32_t>(a[0]));
    if (!port) return Err(ERR_INVALID_HANDLE);
    return 0;
  });

  // sceVideoOutSubmitFlip(handle, bufferIndex, flipMode, flipArg)
  reg("U46NwOiJpys", [](const uint64_t* a, unsigned) -> uint64_t {
    int32_t handle = static_cast<int32_t>(a[0]);
    int32_t buffer_index = static_cast<int32_t>(a[1]);
    int64_t flip_arg = static_cast<int64_t>(a[3]);
    if (buffer_index < -1 || buffer_index > 15) return Err(ERR_INVALID_INDEX);
    std::lock_guard<std::mutex> lk(g_vo_mu);
    Port* port = GetPort(handle);
    if (!port) return Err(ERR_INVALID_HANDLE);
    ++port->flip_count;
    port->current_buffer = buffer_index;
    Backend().Flip(buffer_index, flip_arg);
    return ORBIS_OK;
  });

  // sceVideoOutGetFlipStatus(handle, status*)
  reg("SbU3dwp80lQ", [](const uint64_t* a, unsigned) -> uint64_t {
    uint64_t status = a[1];
    if (!status) return Err(ERR_INVALID_ADDRESS);
    std::lock_guard<std::mutex> lk(g_vo_mu);
    Port* port = GetPort(static_cast<int32_t>(a[0]));
    if (!port) return Err(ERR_INVALID_HANDLE);
    FillFlipStatus(reinterpret_cast<uint8_t*>(status), *port);
    return ORBIS_OK;
  });

  // sceVideoOutGetResolutionStatus(handle, status*)
  reg("6kPnj51T62Y", [](const uint64_t* a, unsigned) -> uint64_t {
    uint64_t status = a[1];
    if (!status) return Err(ERR_INVALID_ADDRESS);
    std::lock_guard<std::mutex> lk(g_vo_mu);
    Port* port = GetPort(static_cast<int32_t>(a[0]));
    if (!port || !port->is_open) return Err(ERR_INVALID_HANDLE);
    FillResolutionStatus(reinterpret_cast<uint8_t*>(status));
    return ORBIS_OK;
  });

  // sceVideoOutAddVblankEvent(eq, handle, udata)
  reg("Xru92wHJRmg", [](const uint64_t* a, unsigned) -> uint64_t {
    int32_t equeue = static_cast<int32_t>(a[0]);
    int32_t handle = static_cast<int32_t>(a[1]);
    if (equeue == 0) return Err(ERR_INVALID_EQUEUE);
    std::lock_guard<std::mutex> lk(g_vo_mu);
    Port* port = GetPort(handle);
    if (!port) return Err(ERR_INVALID_HANDLE);
    return ORBIS_OK;  // 无 equeue 实体，记录型成功
  });

  // sceVideoOutDeleteVblankEvent(eq, handle)
  reg("oNOQn3knW6s", [](const uint64_t* a, unsigned) -> uint64_t {
    int32_t equeue = static_cast<int32_t>(a[0]);
    int32_t handle = static_cast<int32_t>(a[1]);
    if (equeue == 0) return Err(ERR_INVALID_EQUEUE);
    std::lock_guard<std::mutex> lk(g_vo_mu);
    if (!GetPort(handle)) return Err(ERR_INVALID_HANDLE);
    return ORBIS_OK;
  });

  // sceVideoOutColorSettingsSetGamma(settings*, gamma)
  reg("DYhhWbJSeRg", [](const uint64_t* a, unsigned) -> uint64_t {
    uint64_t settings = a[0];
    if (!settings) return Err(ERR_INVALID_ADDRESS);
    float gamma = 0.0f;
    std::memcpy(&gamma, &a[1], sizeof(float));  // gamma 以 fp 位模式放在整数参
    if (gamma < 0.1f || gamma > 2.0f) return Err(ERR_INVALID_VALUE);
    *reinterpret_cast<float*>(settings) = gamma;
    return ORBIS_OK;
  });

  // sceVideoOutAdjustColor(handle, settings*)
  reg("pv9CI5VC+R0", [](const uint64_t* a, unsigned) -> uint64_t {
    int32_t handle = static_cast<int32_t>(a[0]);
    uint64_t settings = a[1];
    if (!settings) return Err(ERR_INVALID_ADDRESS);
    std::lock_guard<std::mutex> lk(g_vo_mu);
    if (!GetPort(handle)) return Err(ERR_INVALID_HANDLE);
    return ORBIS_OK;
  });

  // sceVideoOutModeSetAny_(mode*, size) — memset 0xFF，mode->size = size
  reg("pjkDsgxli6c", [](const uint64_t* a, unsigned) -> uint64_t {
    uint64_t mode = a[0];
    uint32_t size = static_cast<uint32_t>(a[1]);
    if (!mode) return ORBIS_OK;
    std::memset(reinterpret_cast<void*>(mode), 0xFF, size);
    *reinterpret_cast<uint32_t*>(mode) = size;
    return ORBIS_OK;
  });

  // sceVideoOutConfigureOutputMode_(handle, reserved, mode*, options, size_mode, size_options)
  reg("N1bEoJ4SRw4", [](const uint64_t* a, unsigned) -> uint64_t {
    int32_t handle = static_cast<int32_t>(a[0]);
    uint32_t reserved = static_cast<uint32_t>(a[1]);
    uint64_t mode = a[2];
    if (reserved != 0 || !mode) return Err(ERR_INVALID_VALUE);
    std::lock_guard<std::mutex> lk(g_vo_mu);
    if (!GetPort(handle)) return Err(ERR_INVALID_HANDLE);
    return ORBIS_OK;  // 接受 Any/Bt2020PQ，本机不区分 HDR
  });

  return n;
}

// ════════════════════════ libSceSystemService ═══════════════════════════════
size_t RegisterSystemServiceDivaxHle(HleWire& wire) {
  size_t n = 0;
  auto reg = [&](const char* nid, HleFn fn) {
    wire.Register(nid, "libSceSystemService", nid, std::move(fn));
    ++n;
  };

  // sceSystemServiceHideSplashScreen() -> OK
  reg("Vo5V8KAwCmk", [](const uint64_t*, unsigned) -> uint64_t { return ORBIS_OK; });

  // sceSystemServiceGetDisplaySafeAreaInfo(info*) -> ratio=1.0
  reg("1n37q1Bvc5Y", [](const uint64_t* a, unsigned) -> uint64_t {
    uint64_t out = a[0];
    if (!out) return Err(ERR_SS_PARAMETER);
    uint8_t* d = reinterpret_cast<uint8_t*>(out);
    std::memset(d, 0, 132);
    *reinterpret_cast<float*>(d) = 1.0f;
    return ORBIS_OK;
  });

  // sceSystemServiceGetStatus(status*)
  reg("rPo6tV8D9bM", [](const uint64_t* a, unsigned) -> uint64_t {
    uint64_t out = a[0];
    if (!out) return Err(ERR_SS_PARAMETER);
    uint8_t* d = reinterpret_cast<uint8_t*>(out);
    std::memset(d, 0, 16);
    {
      std::lock_guard<std::mutex> lk(g_ss_mu);
      *reinterpret_cast<int32_t*>(d + 0) = static_cast<int32_t>(g_ss_events.size());
    }
    d[6] = 1;  // is_cpu_mode7_cpu_normal = true
    return ORBIS_OK;
  });

  // sceSystemServiceReceiveEvent(event*) -> FIFO，无事件 NO_EVENT
  reg("656LMQSrg6U", [](const uint64_t* a, unsigned) -> uint64_t {
    uint64_t out = a[0];
    if (!out) return Err(ERR_SS_PARAMETER);
    std::lock_guard<std::mutex> lk(g_ss_mu);
    if (g_ss_events.empty()) return Err(ERR_SS_NO_EVENT);
    SsEvent e = std::move(g_ss_events.front());
    g_ss_events.pop_front();
    uint8_t* d = reinterpret_cast<uint8_t*>(out);
    *reinterpret_cast<int32_t*>(d) = e.event_type;
    if (!e.param.empty()) {
      std::memcpy(d + 4, e.param.data(), e.param.size());
    }
    return ORBIS_OK;
  });

  return n;
}

void DivaxPushSystemServiceEvent(int32_t event_type, const void* param, uint32_t param_size) {
  SsEvent e;
  e.event_type = event_type;
  if (param && param_size) {
    e.param.resize(param_size);
    std::memcpy(e.param.data(), param, param_size);
  }
  std::lock_guard<std::mutex> lk(g_ss_mu);
  g_ss_events.push_back(std::move(e));
}

uint64_t DivaxVideoFlipCount() {
  if (g_backend) return 0;
  return g_null_backend.flips();
}

uint64_t DivaxVideoCmdBufCount() {
  if (g_backend) return 0;
  return g_null_backend.cmdbufs();
}

}  // namespace divaft
