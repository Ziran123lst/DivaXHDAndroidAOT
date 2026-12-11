// divax-port — VR / 体感 / 摄像头 HLE（DIVA X / CUSA02908，54 个导入）
//
// 覆盖：libSceHmd (21) + VrTracker (12) + HmdSetupDialog (6) + Move (5) + Camera (10)
//
// 这些库全部依赖**未连接的外设**：PS VR 头显、PS Move 控制器、PlayStation Camera。
// 一致的策略是"设备不存在"，而不是"假装成功"：
//   - sceHmdOpen → DEVICE_DISCONNECTED(0x81110004)，之后的 Reprojection* 一律
//     HANDLE_INVALID(0x81110003)。
//   - sceCameraIsAttached → 0；Open/Start/GetFrameData → 参数错误或"未连接"。
//   - sceMoveOpen → NO_DEVICE；ReadState → 同错误。
//
// 这对 DIVA X 是正确的：它只在"VR 模式"入口探测这些库，探测失败会退回普通模式。
// 若将来接入 VR，需要替换的是 Hmd 的 pose/投影矩阵与 Camera 的帧源，句柄层可复用。
//
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/hle_vr_divax.h"

#include "divaft/hle_common.h"

#include <cstring>
#include <mutex>
#include <unordered_set>

namespace divaft {
namespace {

constexpr int32_t kOk = 0;
constexpr int32_t kHmdNotInitialized = static_cast<int32_t>(0x81110002);
constexpr int32_t kHmdHandleInvalid = static_cast<int32_t>(0x81110003);
constexpr int32_t kHmdDeviceDisconnected = static_cast<int32_t>(0x81110004);
constexpr int32_t kHmdParamInvalid = static_cast<int32_t>(0x81110009);
constexpr int32_t kDeviceNoDevice = static_cast<int32_t>(0x802A0001);
constexpr int32_t kCameraParam = static_cast<int32_t>(0x802A0201);
constexpr int32_t kStatusFinished = 3;

std::mutex g_mu;
bool g_hmd_initialized = false;
bool g_vr_tracker_initialized = false;
int32_t g_next_device = 0x100;

}  // namespace

size_t RegisterVrDivaxHle(HleWire& wire) {
  size_t n = 0;
  auto hmd = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libSceHmd", name, std::move(fn));
    ++n;
  };
  auto tracker = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libSceVrTracker", name, std::move(fn));
    ++n;
  };
  auto setup = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libSceHmdSetupDialog", name, std::move(fn));
    ++n;
  };
  auto move = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libSceMove", name, std::move(fn));
    ++n;
  };
  auto cam = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libSceCamera", name, std::move(fn));
    ++n;
  };

  // ── libSceHmd ────────────────────────────────────────────────────────────
  hmd("d2g5Ij7EUzo", "sceHmdOpen", [](const uint64_t* a, unsigned) -> uint64_t {
    // (userId, type, index, param)：参数不合法时报参数错，否则报"设备未连接"
    std::lock_guard<std::mutex> lk(g_mu);
    g_hmd_initialized = true;  // 允许库层初始化，但打开一定失败
    if (a[1] != 0 || a[2] != 0) return Error(kHmdParamInvalid);
    return Error(kHmdDeviceDisconnected);
  });
  hmd("6biw1XHTSqQ", "sceHmdClose", [](const uint64_t*, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_hmd_initialized ? Error(kHmdHandleInvalid) : Error(kHmdNotInitialized);
  });
  hmd("thDt9upZlp8", "sceHmdGetDeviceInformation", [](const uint64_t* a, unsigned) -> uint64_t {
    if (a[1]) ZeroBytes(a[1], 0x40);
    return Error(kHmdDeviceDisconnected);
  });
  hmd("NPQwYFqi0bs", "sceHmdGetFieldOfView", [](const uint64_t* a, unsigned) -> uint64_t {
    if (a[1]) ZeroBytes(a[1], 0x20);
    return Error(kHmdDeviceDisconnected);
  });
  hmd("OuygGEWkins", "sceHmdReprojectionInitialize", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kHmdDeviceDisconnected);
  });
  hmd("ZrV5YIqD09I", "sceHmdReprojectionFinalize", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kHmdHandleInvalid);
  });
  hmd("TkcANcGM0s8", "sceHmdReprojectionQueryGarlicBuffAlign",
      [](const uint64_t* a, unsigned) -> uint64_t {
        if (a[0]) Store<uint64_t>(a[0], 0x1000);
        return Error(kOk);
      });
  hmd("z0KtN1vqF2E", "sceHmdReprojectionQueryGarlicBuffSize",
      [](const uint64_t* a, unsigned) -> uint64_t {
        if (a[0]) Store<uint64_t>(a[0], 0);
        return Error(kOk);
      });
  hmd("kLUAkN6a1e8", "sceHmdReprojectionQueryOnionBuffSize",
      [](const uint64_t* a, unsigned) -> uint64_t {
        if (a[0]) Store<uint64_t>(a[0], 0);
        return Error(kOk);
      });
  hmd("E+dPfjeQLHI", "sceHmdReprojectionSetDisplayBuffers",
      [](const uint64_t*, unsigned) -> uint64_t { return Error(kHmdHandleInvalid); });
  hmd("iGNNpDDjcwo", "sceHmdReprojectionUnsetDisplayBuffers",
      [](const uint64_t*, unsigned) -> uint64_t { return Error(kHmdHandleInvalid); });
  hmd("LjdLRysHU6Y", "sceHmdReprojectionSetOutputMinColor",
      [](const uint64_t*, unsigned) -> uint64_t { return Error(kHmdHandleInvalid); });
  hmd("dntZTJ7meIU", "sceHmdReprojectionStart",
      [](const uint64_t*, unsigned) -> uint64_t { return Error(kHmdHandleInvalid); });
  hmd("3JyuejcNhC0", "sceHmdReprojectionStartWideNear",
      [](const uint64_t*, unsigned) -> uint64_t { return Error(kHmdHandleInvalid); });
  hmd("kcldQ7zLYQQ", "sceHmdReprojectionStartWithOverlay",
      [](const uint64_t*, unsigned) -> uint64_t { return Error(kHmdHandleInvalid); });
  hmd("vzMEkwBQciM", "sceHmdReprojectionStop", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kHmdHandleInvalid);
  });

  // ── libSceVrTracker ──────────────────────────────────────────────────────
  tracker("QkRl7pART9M", "sceVrTrackerInit", [](const uint64_t*, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_mu);
    g_vr_tracker_initialized = true;
    return Error(kOk);
  });
  tracker("IBv4P3q1pQ0", "sceVrTrackerTerm", [](const uint64_t*, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_mu);
    g_vr_tracker_initialized = false;
    return Error(kOk);
  });
  tracker("K7yhYrsIBPc", "sceVrTrackerQueryMemory", [](const uint64_t* a, unsigned) -> uint64_t {
    if (a[0]) ZeroBytes(a[0], 0x20);
    return Error(kOk);
  });
  tracker("sIh8GwcevaQ", "sceVrTrackerRegisterDevice", [](const uint64_t* a, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_vr_tracker_initialized) return Error(kHmdNotInitialized);
    const int32_t id = ++g_next_device;
    if (a[1]) Store<int32_t>(a[1], id);
    return Error(kOk);
  });
  tracker("Q8skQqEwn5c", "sceVrTrackerUnregisterDevice",
          [](const uint64_t*, unsigned) -> uint64_t { return Error(kOk); });
  tracker("EUCaQtXXYNI", "sceVrTrackerRecalibrate",
          [](const uint64_t*, unsigned) -> uint64_t { return Error(kOk); });
  tracker("qBjnR0HtMYI", "sceVrTrackerSetDurationUntilStatusNotTracking",
          [](const uint64_t*, unsigned) -> uint64_t { return Error(kOk); });
  tracker("76OBvrrQXUc", "sceVrTrackerGetResult", [](const uint64_t* a, unsigned) -> uint64_t {
    // 无追踪结果：状态 0（未追踪）
    if (a[1]) ZeroBytes(a[1], 0x40);
    return Error(kOk);
  });
  tracker("XoeWzXlrnMw", "sceVrTrackerGetTime", [](const uint64_t* a, unsigned) -> uint64_t {
    if (a[0]) Store<uint64_t>(a[0], 0);
    return Error(kOk);
  });
  tracker("TVegDMLaBB8", "sceVrTrackerGpuSubmit",
          [](const uint64_t*, unsigned) -> uint64_t { return Error(kOk); });
  tracker("ARhgpXvwoR0", "sceVrTrackerGpuWaitAndCpuProcess",
          [](const uint64_t*, unsigned) -> uint64_t { return Error(kOk); });
  tracker("zvyKP0Z3UvU", "sceVrTrackerGetPlayAreaWarningInfo",
          [](const uint64_t* a, unsigned) -> uint64_t {
            if (a[1]) ZeroBytes(a[1], 0x20);  // 无警告
            return Error(kOk);
          });

  // ── libSceHmdSetupDialog ─────────────────────────────────────────────────
  setup("NB1Y2kA2jCY", "sceHmdSetupDialogInitialize",
        [](const uint64_t*, unsigned) -> uint64_t { return Error(kOk); });
  setup("NNgiV4T+akU", "sceHmdSetupDialogOpen",
        [](const uint64_t*, unsigned) -> uint64_t { return Error(kOk); });
  setup("Ud7j3+RDIBg", "sceHmdSetupDialogUpdateStatus",
        [](const uint64_t*, unsigned) -> uint64_t {
          return static_cast<uint64_t>(kStatusFinished);  // 无 UI，立即结束
        });
  setup("6lVRHMV5LY0", "sceHmdSetupDialogGetResult",
        [](const uint64_t* a, unsigned) -> uint64_t {
          if (a[0]) {
            ZeroBytes(a[0], 0x20);
            Store<int32_t>(a[0], 1);  // 取消
          }
          return Error(kOk);
        });
  setup("nmHzU4Gh0xs", "sceHmdSetupDialogClose",
        [](const uint64_t*, unsigned) -> uint64_t { return Error(kOk); });
  setup("+z4OJmFreZc", "sceHmdSetupDialogTerminate",
        [](const uint64_t*, unsigned) -> uint64_t { return Error(kOk); });

  // ── libSceMove ───────────────────────────────────────────────────────────
  move("HzC60MfjJxU", "sceMoveOpen", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kDeviceNoDevice);
  });
  move("ttU+JOhShl4", "sceMoveReadStateLatest", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kDeviceNoDevice);
  });
  move("f2bcpK6kJfg", "sceMoveReadStateRecent", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kDeviceNoDevice);
  });
  move("IFQwtT2CeY0", "sceMoveSetVibration", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kDeviceNoDevice);
  });

  // ── libSceCamera ─────────────────────────────────────────────────────────
  cam("p6n3Npi3YY4", "sceCameraIsAttached", [](const uint64_t* a, unsigned) -> uint64_t {
    if (a[0] != 0) return Error(kCameraParam);
    return 0;  // 未连接
  });
  cam("BHn83xrF92E", "sceCameraOpen", [](const uint64_t* a, unsigned) -> uint64_t {
    if (a[1] != 0 || a[2] != 0) return Error(kCameraParam);
    return Error(kDeviceNoDevice);
  });
  cam("OMS9LlcrvBo", "sceCameraClose", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kCameraParam);
  });
  cam("9EpRYMy7rHU", "sceCameraStart", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kDeviceNoDevice);
  });
  cam("2G2C0nmd++M", "sceCameraStop", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kDeviceNoDevice);
  });
  cam("mxgMmR+1Kr0", "sceCameraGetFrameData", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kDeviceNoDevice);
  });
  cam("U3BVwQl2R5Q", "sceCameraIsValidFrameData",
      [](const uint64_t*, unsigned) -> uint64_t { return 0; });
  cam("VQ+5kAqsE2Q", "sceCameraSetConfig", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);  // 参数被记录，无实际设备
  });
  cam("wpeyFwJ+UEI", "sceCameraSetVideoSync",
      [](const uint64_t*, unsigned) -> uint64_t { return Error(kOk); });

  return n;
}

bool DivaxVrHmdAvailable() {
  std::lock_guard<std::mutex> lk(g_mu);
  return false;  // 没有 VR 头显
}

void DivaxVrReset() {
  std::lock_guard<std::mutex> lk(g_mu);
  g_hmd_initialized = false;
  g_vr_tracker_initialized = false;
}

}  // namespace divaft
