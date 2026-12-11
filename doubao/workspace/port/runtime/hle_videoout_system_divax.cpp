// Guest ABI and NIDs cross-checked against shadPS4 videoout, gnmdriver and systemservice.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/hle_videoout_system_divax.h"
#include "divaft/divax_pm4_backend.h"
#include "divaft/hle_gnm_divax.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <utility>

namespace divaft {
namespace {

constexpr uint32_t kValue = 0x80290001, kAddress = 0x80290002;
constexpr uint32_t kPitch = 0x80290004, kResolution = 0x80290005;
constexpr uint32_t kTiling = 0x80290007, kAspect = 0x80290008;
constexpr uint32_t kBusy = 0x80290009, kIndex = 0x8029000a;
constexpr uint32_t kHandle = 0x8029000b, kEqueue = 0x8029000c;
constexpr uint32_t kNoSlot = 0x8029000f, kOccupied = 0x80290010;
constexpr uint32_t kUnsupported = 0x80290016, kNoDevice = 0x80290018;
constexpr uint32_t kBadSubmit = 0x80d11000, kSubmitFailed = 0x80d110ff;
constexpr uint32_t kFlipRequestFailed = 0x80d11082;
constexpr uint32_t kSystemParam = 0x80a10003, kNoEvent = 0x80a10004;
constexpr uint32_t kMaxBatch = 64;  // This bridge's resource limit, not a hardware claim.
constexpr uint32_t kMaxCommandBytes = 0x3ffffc;
constexpr int32_t kOutput = 1, kGroups = 4, kSlots = 16;
constexpr unsigned kModeSize = 32;

static_assert(std::endian::native == std::endian::little);
uint64_t Error(uint32_t code) {
  return static_cast<uint64_t>(std::bit_cast<int32_t>(code));
}

template <typename T> T Load(uint64_t from) {
  T value;
  std::memcpy(&value, reinterpret_cast<const void*>(from), sizeof(T));
  return value;
}
template <typename T> void Store(uint64_t to, const T& value) {
  std::memcpy(reinterpret_cast<void*>(to), &value, sizeof(T));
}

struct GuestBufferAttr {
  DivaxBufferAttr attr;
  uint32_t reserved0;
  uint64_t reserved1;
};
struct GuestFlipStatus {
  uint64_t count = 0, process_time = 0, tsc = 0;
  int64_t flip_arg = -1;
  uint64_t submit_tsc = 0, reserved0 = 0;
  int32_t gc_queue_num = 0, pending = 0, current_buffer = -1;
  uint32_t reserved1 = 0;
};
struct GuestResolution {
  int32_t full_width = 1920, full_height = 1080, pane_width = 1920, pane_height = 1080;
  uint64_t refresh_rate = 3;  // 59.94 Hz enum
  float inches = 50.0f;
  uint16_t flags = 0, reserved0 = 0;
  uint32_t reserved1[4]{};  // final entry explicitly represents the ABI tail padding
};
struct GuestSystemEvent {
  int32_t type;
  std::array<uint8_t, 8192> payload{};
};
static_assert(sizeof(GuestBufferAttr) == 40 && offsetof(GuestBufferAttr, reserved1) == 32);
static_assert(sizeof(GuestFlipStatus) == 64 && offsetof(GuestFlipStatus, current_buffer) == 56);
static_assert(sizeof(GuestResolution) == 48 && offsetof(GuestResolution, refresh_rate) == 16);
static_assert(sizeof(GuestSystemEvent) == 8196 && offsetof(GuestSystemEvent, payload) == 4);

// Guest pointer accesses follow HleWire's identity-mapped memory contract.
struct Graphics {
  explicit Graphics(DivaxVideoBackend* b) : backend(b) { slots.fill(-1); }
  // 可选 PM4 录制：把宿主后端包一层装饰器，Submit 时顺带解析命令流。
  // owned_backend 必须与 backend 同生命期且析构顺序正确（见成员声明顺序）。
  Graphics(DivaxVideoBackend* b, DivaxPm4RecordingBackend::Mapper mapper)
      : owned_backend(b ? std::make_unique<DivaxPm4RecordingBackend>(*b, std::move(mapper))
                        : nullptr),
        backend(owned_backend ? owned_backend.get() : nullptr) {
    slots.fill(-1);
  }
  std::mutex mutex;
  // owned_backend 声明在 backend 之前，先构造后析构，保证 backend 指针始终有效。
  std::unique_ptr<DivaxPm4RecordingBackend> owned_backend;
  DivaxVideoBackend* backend;
  bool open = false;
  std::array<int32_t, kSlots> slots;
  std::array<bool, kGroups> groups{};
  GuestFlipStatus status;
  int32_t flip_rate = 0;

  bool IsOpen(int32_t handle) const { return handle == kOutput && open; }
  uint32_t CheckFlip(int32_t handle, int32_t index) const {
    if (!IsOpen(handle)) return kHandle;
    if (index < -1 || index >= kSlots || (index >= 0 && slots[index] < 0)) return kIndex;
    return 0;
  }
  void Flip(int32_t index, int32_t mode, int64_t arg) {
    if (backend) backend->Flip(index, mode, arg);
    ++status.count;
    status.current_buffer = index;
    status.flip_arg = arg;
    status.process_time = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
  }
};

std::mutex system_mutex;
std::deque<GuestSystemEvent> system_events;

// GnmDriver 与 VideoOut 共享的端口状态（RegisterGraphicsDivaxHle 时登记）。
std::mutex graphics_slot_mutex;
std::shared_ptr<Graphics> graphics_slot;

}  // namespace

namespace {
// 内部实现：enable_pm4 为真时用装饰器包住 backend，并保留在 Graphics 中。
size_t RegisterGraphicsImpl(HleWire& wire, DivaxVideoBackend* backend, bool enable_pm4,
                            DivaxPm4RecordingBackend::Mapper mapper) {
  auto state = enable_pm4 ? std::make_shared<Graphics>(backend, std::move(mapper))
                          : std::make_shared<Graphics>(backend);
  {
    std::lock_guard lock(graphics_slot_mutex);
    graphics_slot = state;
  }
  size_t n = 0;
  auto video = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libSceVideoOut", name, std::move(fn));
    ++n;
  };
  video("Up36PTk687E", "sceVideoOutOpen", [state](const uint64_t* a, unsigned) -> uint64_t {
    if (static_cast<int32_t>(a[1]) != 0 || static_cast<int32_t>(a[2]) != 0) return Error(kValue);
    std::lock_guard lock(state->mutex);
    if (state->open) return Error(kBusy);
    if (state->backend && !state->backend->Open(1920, 1080)) return Error(kNoDevice);
    state->open = true;
    return kOutput;
  });
  video("uquVH4-Du78", "sceVideoOutClose", [state](const uint64_t* a, unsigned) -> uint64_t {
    std::lock_guard lock(state->mutex);
    if (!state->IsOpen(a[0])) return Error(kHandle);
    if (state->backend) state->backend->Close();
    state->open = false;
    state->slots.fill(-1);
    state->groups.fill(false);
    state->status = {};
    state->flip_rate = 0;
    return 0;
  });
  video("i6-sR91Wt-4", "sceVideoOutSetBufferAttribute", [](const uint64_t* a, unsigned count) -> uint64_t {
    if (count < 7 || !a[0]) return 0;  // void guest ABI
    const GuestBufferAttr attr{{uint32_t(a[1]), uint32_t(a[2]), int32_t(a[3]),
                                uint32_t(a[4]), uint32_t(a[5]), uint32_t(a[6]), 0}, 0, 0};
    Store(a[0], attr);
    return 0;
  });
  video("w3BY+tAEiQY", "sceVideoOutRegisterBuffers", [state](const uint64_t* a, unsigned) -> uint64_t {
    const int32_t start = a[1], count = a[3];
    if (!a[2] || !a[4]) return Error(kAddress);
    if (start < 0 || start >= kSlots || count < 1 || count > kSlots - start) return Error(kValue);
    std::lock_guard lock(state->mutex);
    if (!state->IsOpen(a[0])) return Error(kHandle);
    const auto group = std::find(state->groups.begin(), state->groups.end(), false);
    if (group == state->groups.end()) return Error(kNoSlot);
    const auto index = static_cast<int32_t>(group - state->groups.begin());
    auto first = state->slots.begin() + start;
    if (std::any_of(first, first + count, [](int32_t slot) { return slot >= 0; }))
      return Error(kOccupied);
    const auto attr = Load<GuestBufferAttr>(a[4]);
    if (attr.reserved0 || attr.reserved1) return Error(kValue);
    if (attr.attr.aspect_ratio != 0) return Error(kAspect);
    if (attr.attr.tiling_mode > 1) return Error(kTiling);
    if (!attr.attr.width || !attr.attr.height) return Error(kResolution);
    if (attr.attr.pitch_in_pixel < attr.attr.width) return Error(kPitch);
    std::array<uint64_t, kSlots> addresses{};
    for (int32_t i = 0; i < count; ++i) {
      addresses[i] = Load<uint64_t>(a[2] + i * sizeof(uint64_t));
      if (!addresses[i]) return Error(kAddress);
    }
    if (state->backend) state->backend->RegisterBuffers(index, start, {addresses.data(), size_t(count)}, attr.attr);
    *group = true;
    std::fill_n(first, count, index);
    return index;
  });
  video("N5KDtkIjjJ4", "sceVideoOutUnregisterBuffers", [state](const uint64_t* a, unsigned) -> uint64_t {
    const int32_t group = a[1];
    std::lock_guard lock(state->mutex);
    if (!state->IsOpen(a[0])) return Error(kHandle);
    if (group < 0 || group >= kGroups || !state->groups[group]) return Error(kValue);
    if (state->backend) state->backend->UnregisterBuffers(group);
    state->groups[group] = false;
    std::replace(state->slots.begin(), state->slots.end(), group, -1);
    return 0;
  });
  video("CBiu4mCE1DA", "sceVideoOutSetFlipRate", [state](const uint64_t* a, unsigned) -> uint64_t {
    std::lock_guard lock(state->mutex);
    if (!state->IsOpen(a[0])) return Error(kHandle);
    state->flip_rate = static_cast<int32_t>(a[1]);  // no pacing in this synchronous model
    return 0;
  });
  video("zgXifHT9ErY", "sceVideoOutIsFlipPending", [state](const uint64_t* a, unsigned) -> uint64_t {
    std::lock_guard lock(state->mutex);
    return state->IsOpen(a[0]) ? 0 : Error(kHandle);
  });
  video("U46NwOiJpys", "sceVideoOutSubmitFlip", [state](const uint64_t* a, unsigned) -> uint64_t {
    std::lock_guard lock(state->mutex);
    if (auto error = state->CheckFlip(a[0], a[1])) return Error(error);
    state->Flip(a[1], a[2], std::bit_cast<int64_t>(a[3]));
    return 0;
  });
  video("SbU3dwp80lQ", "sceVideoOutGetFlipStatus", [state](const uint64_t* a, unsigned) -> uint64_t {
    std::lock_guard lock(state->mutex);
    if (!state->IsOpen(a[0])) return Error(kHandle);
    if (!a[1]) return Error(kAddress);
    Store(a[1], state->status);
    return 0;
  });
  video("6kPnj51T62Y", "sceVideoOutGetResolutionStatus", [state](const uint64_t* a, unsigned) -> uint64_t {
    std::lock_guard lock(state->mutex);
    if (!state->IsOpen(a[0])) return Error(kHandle);
    if (!a[1]) return Error(kAddress);
    Store(a[1], GuestResolution{});
    return 0;
  });
  auto vblank_unavailable = [state](const uint64_t* a, unsigned) -> uint64_t {
    std::lock_guard lock(state->mutex);
    // Do not claim registration if there's no kernel equeue adapter to deliver events.
    return Error(state->IsOpen(a[1]) ? kEqueue : kHandle);
  };
  video("Xru92wHJRmg", "sceVideoOutAddVblankEvent", vblank_unavailable);
  video("oNOQn3knW6s", "sceVideoOutDeleteVblankEvent", vblank_unavailable);
  wire.RegisterExt("DYhhWbJSeRg", "libSceVideoOut", "sceVideoOutColorSettingsSetGamma",
      [](const uint64_t* a, unsigned, const double* fp, HleReturn*) -> uint64_t {
    if (!a[0]) return Error(kAddress);
    if (!fp) return Error(kValue);
    const auto gamma = std::bit_cast<float>(uint32_t(std::bit_cast<uint64_t>(fp[0])));
    if (!(gamma >= 0.1f && gamma <= 2.0f)) return Error(kValue);
    Store(a[0], gamma);
    return 0;
  });
  ++n;
  video("pv9CI5VC+R0", "sceVideoOutAdjustColor", [state](const uint64_t* a, unsigned) -> uint64_t {
    std::lock_guard lock(state->mutex);
    if (!state->IsOpen(a[0])) return Error(kHandle);
    if (!a[1]) return Error(kAddress);
    const float gamma = Load<float>(a[1]);
    if (!(gamma >= 0.1f && gamma <= 2.0f)) return Error(kValue);
    if (state->backend) state->backend->SetGamma(gamma);
    return 0;
  });
  video("pjkDsgxli6c", "sceVideoOutModeSetAny_", [](const uint64_t* a, unsigned) -> uint64_t {
    const uint32_t size = a[1];
    if (a[0] && size == kModeSize) {
      std::memset(reinterpret_cast<void*>(a[0]), 0xff, kModeSize);
      Store(a[0], size);
    }
    return 0;
  });
  video("N1bEoJ4SRw4", "sceVideoOutConfigureOutputMode_", [state](const uint64_t* a, unsigned) -> uint64_t {
    std::lock_guard lock(state->mutex);
    if (!state->IsOpen(a[0])) return Error(kHandle);
    if (!a[2]) return Error(kAddress);
    if (uint32_t(a[1]) != 0 || uint32_t(a[4]) != kModeSize || Load<uint32_t>(a[2]) != kModeSize)
      return Error(kValue);
    const auto color = Load<uint8_t>(a[2] + 6);
    if (color == 12) return Error(kUnsupported);  // BT.2020 PQ / HDR not implemented
    return color == 0xff ? 0 : Error(kValue);
  });

  auto gnm = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libSceGnmDriver", name, std::move(fn));
    ++n;
  };
  auto submit = [state](bool workload, bool flip) -> HleFn {
    return [state, workload, flip](const uint64_t* a, unsigned argc) -> uint64_t {
      const unsigned base = workload ? 1 : 0;
      if (!a || argc < base + (flip ? 9u : 5u)) return Error(kBadSubmit);
      const uint32_t count = a[base];
      const auto* args = a + base;
      if (!count || count > kMaxBatch || !args[1] || !args[2] || (bool(args[3]) != bool(args[4])))
        return Error(kBadSubmit);
      std::lock_guard lock(state->mutex);
      if (flip && state->CheckFlip(args[5], args[6])) return Error(kFlipRequestFailed);
      if (!state->backend) return Error(kSubmitFailed);
      std::array<DivaxCommandPair, kMaxBatch> commands{};
      for (uint32_t i = 0; i < count; ++i) {
        const auto draw = Load<uint64_t>(args[1] + i * sizeof(uint64_t));
        const auto draw_bytes = Load<uint32_t>(args[2] + i * sizeof(uint32_t));
        const auto ccb_bytes = args[4] ? Load<uint32_t>(args[4] + i * sizeof(uint32_t)) : 0;
        const auto ccb = ccb_bytes ? Load<uint64_t>(args[3] + i * sizeof(uint64_t)) : 0;
        if (!draw || !draw_bytes || (draw & 3) || (draw_bytes & 3) || draw_bytes > kMaxCommandBytes ||
            (ccb_bytes && (!ccb || (ccb & 3) || (ccb_bytes & 3) || ccb_bytes > kMaxCommandBytes)))
          return Error(kBadSubmit);
        commands[i] = {draw, ccb, draw_bytes / 4, ccb_bytes / 4};
      }
      const auto work = workload ? std::optional<uint32_t>(a[0]) : std::nullopt;
      if (!state->backend->Submit({commands.data(), count}, work)) return Error(kSubmitFailed);
      if (flip) state->Flip(args[6], args[7], std::bit_cast<int64_t>(args[8]));
      return 0;
    };
  };
  gnm("zwY0YV91TTI", "sceGnmSubmitCommandBuffers", submit(false, false));
  gnm("jRcI8VcgTz4", "sceGnmSubmitCommandBuffersForWorkload", submit(true, false));
  gnm("xbxNatawohc", "sceGnmSubmitAndFlipCommandBuffers", submit(false, true));
  gnm("Ga6r7H6Y0RI", "sceGnmSubmitAndFlipCommandBuffersForWorkload", submit(true, true));
  gnm("b08AgtPlHPg", "sceGnmAreSubmitsAllowed", [state](const uint64_t*, unsigned) -> uint64_t {
    return state->backend != nullptr;
  });
  gnm("yvZ73uQUqrk", "sceGnmSubmitDone", [state](const uint64_t*, unsigned) -> uint64_t {
    std::lock_guard lock(state->mutex);
    if (!state->backend) return Error(kSubmitFailed);
    state->backend->SubmitDone();
    return 0;
  });
  return n;
}
}  // namespace

size_t RegisterGraphicsDivaxHle(HleWire& wire, DivaxVideoBackend* backend) {
  return RegisterGraphicsImpl(wire, backend, false, {});
}

const DivaxPm4RecordingBackend* RegisterGraphicsDivaxHleWithPm4(
    HleWire& wire, DivaxVideoBackend* backend,
    DivaxPm4RecordingBackend::Mapper mapper) {
  RegisterGraphicsImpl(wire, backend, true, std::move(mapper));
  std::lock_guard lock(graphics_slot_mutex);
  return graphics_slot && graphics_slot->owned_backend ? graphics_slot->owned_backend.get()
                                                       : nullptr;
}

const Pm4CommandList* DivaxGraphicsPm4Last() {
  std::lock_guard lock(graphics_slot_mutex);
  return graphics_slot && graphics_slot->owned_backend ? &graphics_slot->owned_backend->last()
                                                       : nullptr;
}

const Pm4CommandList::Stats* DivaxGraphicsPm4Total() {
  std::lock_guard lock(graphics_slot_mutex);
  return graphics_slot && graphics_slot->owned_backend ? &graphics_slot->owned_backend->total()
                                                       : nullptr;
}

size_t RegisterSystemServiceDivaxHle(HleWire& wire) {
  size_t n = 0;
  auto reg = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libSceSystemService", name, std::move(fn));
    ++n;
  };
  reg("Vo5V8KAwCmk", "sceSystemServiceHideSplashScreen", [](const uint64_t*, unsigned) { return 0; });
  reg("1n37q1Bvc5Y", "sceSystemServiceGetDisplaySafeAreaInfo", [](const uint64_t* a, unsigned) -> uint64_t {
    if (!a[0]) return Error(kSystemParam);
    Store(a[0], 1.0f);
    return 0;
  });
  reg("rPo6tV8D9bM", "sceSystemServiceGetStatus", [](const uint64_t* a, unsigned) -> uint64_t {
    if (!a[0]) return Error(kSystemParam);
    std::lock_guard lock(system_mutex);
    Store(a[0], int32_t(system_events.size()));
    Store(a[0] + 4, std::array<uint8_t, 5>{0, 0, 1, 0, 0});
    return 0;
  });
  reg("656LMQSrg6U", "sceSystemServiceReceiveEvent", [](const uint64_t* a, unsigned) -> uint64_t {
    if (!a[0]) return Error(kSystemParam);
    std::lock_guard lock(system_mutex);
    if (system_events.empty()) return Error(kNoEvent);
    Store(a[0], system_events.front());
    system_events.pop_front();
    return 0;
  });
  return n;
}

void DivaxPushSystemServiceEvent(int32_t event_type, const void* param, uint32_t param_size) {
  GuestSystemEvent event{event_type};
  if (param && param_size) std::memcpy(event.payload.data(), param, std::min<size_t>(param_size, event.payload.size()));
  std::lock_guard lock(system_mutex);
  if (system_events.size() == 256) system_events.pop_front();
  system_events.push_back(event);
}

// ── GnmDriver ↔ VideoOut 的共享状态桥 ───────────────────────────────────────
namespace {
std::shared_ptr<Graphics> LockedGraphics() {
  std::lock_guard lock(graphics_slot_mutex);
  return graphics_slot;
}
}  // namespace

bool DivaxGraphicsAvailable() {
  auto g = LockedGraphics();
  return g && g->open;
}

bool DivaxGraphicsSubmitDone() {
  auto g = LockedGraphics();
  if (!g || !g->backend) return false;
  std::lock_guard lock(g->mutex);
  g->backend->SubmitDone();
  return true;
}

bool DivaxGraphicsSubmitAndFlip(int32_t handle, int32_t index, int32_t mode, int64_t arg) {
  auto g = LockedGraphics();
  if (!g) return false;
  std::lock_guard lock(g->mutex);
  if (const uint32_t err = g->CheckFlip(handle, index)) return false;
  if (!g->backend) return false;
  g->backend->SubmitDone();
  g->Flip(index, mode, arg);
  // 真机上翻页完成由 GPU 写 VideoOut 的 buffer label；本机在提交路径置位，
  // 让 guest 侧轮询（含 sceGnmInsertWaitFlipDone 发出的 WaitRegMem 包）能看到进展。
  DivaxGnmSignalFlipLabel(handle, static_cast<uint32_t>(index), g->status.count);
  return true;
}

uint64_t DivaxGraphicsFlipCount() {
  auto g = LockedGraphics();
  if (!g) return 0;
  std::lock_guard lock(g->mutex);
  return g->status.count;
}

}  // namespace divaft
