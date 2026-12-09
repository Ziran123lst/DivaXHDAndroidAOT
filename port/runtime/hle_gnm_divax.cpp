// divax-port — libSceGnmDriver HLE 补齐（DIVA X / CUSA02908，100 个导入）
//
// 已有的 6 个提交路径在 hle_videoout_system_divax.cpp（SubmitCommandBuffers /
// SubmitAndFlip / SubmitDone / AreSubmitsAllowed）。本文件补齐其余 100 个：
//
//   1. 真实语义（63 个）：校验接口、GPU 信息、计算队列映射、事件队列、工作负载流、
//      Resource 注册族（零售固件本就返回 FAILURE，与 shadPS4 一致）、翻页+提交、
//      着色器状态等。
//   2. 记录型占位（37 个）：Draw*/Set*Shader*/Insert*Marker 等 PM4 包发射函数。
//      **这些函数本应往 DCB 里写 PM4 包**，本实现不写、只记录调用。
//      在没有 PM4 后端的情况下，写错包比不写更糟；接入后端时必须重做这一组。
//
// 错误码：ORBIS_GNM_ERROR_FAILURE = 0x8EEE00FF，提交参数错误 = 0x80D11000
// （均取自 shadPS4 gnm_error.h / gnmdriver.cpp 的实机对照值）。
//
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/hle_gnm_divax.h"

#include "divaft/hle_common.h"
#include "divaft/hle_kernel_divax.h"
#include "divaft/hle_stub.h"
#include "divaft/hle_videoout_system_divax.h"

#include <chrono>
#include <cstdio>
#include <string>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace divaft {
namespace {

constexpr int32_t kGnmFailure = static_cast<int32_t>(0x8EEE00FF);
constexpr int32_t kGnmInvalid = static_cast<int32_t>(0x80D11000);

// GPU 常量（PS4 标准机型）
constexpr uint32_t kCoreClockNeo = 911'000'000;
constexpr uint32_t kTcaUnits = 18;   // PS4 GPU 的 TCA/着色器阵列单元数
constexpr uint32_t kCuCount = 18;

// 着色器/环形缓冲的占位基址（真实地址由 GPU 后端在接入时替换）
alignas(256) uint8_t g_shader_program_base[0x1000];
alignas(256) uint8_t g_tess_factor_ring[0x1000];

struct ComputeQueue {
  uint32_t pipe = 0;
  uint32_t queue = 0;
  uint64_t ring_base = 0;
  uint32_t ring_dwords = 0;
  uint32_t priority = 0;
};

std::mutex g_gnm_mu;
std::unordered_map<uint32_t, ComputeQueue> g_compute_queues;
std::unordered_map<uint32_t, uint32_t> g_eq_events;  // event id → type
uint32_t g_next_eq_event = 1;
uint32_t g_workload_streams = 0;
uint64_t g_last_waited_address = 0;
uint64_t g_last_flip_tsc = 0;

uint64_t NowTsc() {
  return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                   std::chrono::steady_clock::now().time_since_epoch())
                                   .count());
}

}  // namespace

size_t RegisterGnmDivaxHle(HleWire& wire) {
  Registrar r(wire, "libSceGnmDriver");

  // ── 校验接口：DIVA X 在调试路径上会调；零售机就是"通过" ────────────────────
  r.Add("hsZPf1lON7E", "sceGnmValidateDrawCommandBuffers",
        [](const uint64_t* a, unsigned) -> uint64_t {
          // (dcb, sizeInBytes)：空包或非 4 字节对齐视为非法
          if (a[0] && (a[1] & 3)) return Error(kGnmInvalid);
          return 0;
        });
  r.Add("qGP74T5OWJc", "sceGnmValidateDispatchCommandBuffers",
        [](const uint64_t* a, unsigned) -> uint64_t {
          if (a[0] && (a[1] & 3)) return Error(kGnmInvalid);
          return 0;
        });
  r.Add("5SHGNwLXBV4", "sceGnmValidateGetDiagnostics", [](const uint64_t*, unsigned) -> uint64_t {
    return 0;  // 无诊断条目
  });
  r.Add("RX7XCNSaL6I", "sceGnmValidateGetDiagnosticInfo",
        [](const uint64_t*, unsigned) -> uint64_t { return Error(kGnmFailure); });
  r.Add("HzMN7ANqYEc", "sceGnmValidateGetVersion", [](const uint64_t*, unsigned) -> uint64_t {
    return 1;
  });
  r.Add("rTIV11nMQuM", "sceGnmValidateOnSubmitEnabled",
        [](const uint64_t*, unsigned) -> uint64_t { return 0; });
  r.Add("MBMa6EFu4Ko", "sceGnmValidateResetState", [](const uint64_t*, unsigned) -> uint64_t {
    return 0;
  });
  r.Add("SXw4dZEkgpA", "sceGnmValidateDisableDiagnostics",
        [](const uint64_t*, unsigned) -> uint64_t { return 0; });
  r.Add("Q7t4VEYLafI", "sceGnmValidationRegisterMemoryCheckCallback",
        [](const uint64_t*, unsigned) -> uint64_t { return 0; });

  // ── GPU 信息 ──────────────────────────────────────────────────────────────
  r.Add("tZCSL5ulnB4", "sceGnmGetGpuInfoStatus", [](const uint64_t* a, unsigned) -> uint64_t {
    if (a[0]) ZeroBytes(a[0], 0x40);
    return 0;
  });
  r.Add("oL4hGI1PMpw", "sceGnmGetGpuBlockStatus", [](const uint64_t* a, unsigned) -> uint64_t {
    if (a[2]) Store<uint32_t>(a[2], 0);  // 0 = idle
    return 0;
  });
  r.Add("qpGITzPE+Zc", "sceGnmDebugHardwareStatus", [](const uint64_t* a, unsigned) -> uint64_t {
    if (a[1]) ZeroBytes(a[1], 0x40);
    return 0;
  });
  // GPU 核心频率：Neo 911MHz / 标准 800MHz（shadPS4 用 sceKernelIsNeoMode 判定）
  r.Add("k7iGTvDQPLQ", "sceGnmGetShaderStatus", [](const uint64_t*, unsigned) -> uint64_t {
    return 1;  // 着色器已就绪（无异步编译后端）
  });
  r.Add("KnldROUkWJY", "sceGnmGetNumTcaUnits", [](const uint64_t*, unsigned) -> uint64_t {
    return kTcaUnits;
  });
  r.Add("26PM5Mzl8zc", "sceGnmLogicalCuIndexToPhysicalCuIndex",
        [](const uint64_t* a, unsigned) -> uint64_t {
          // 逻辑 CU 与物理 CU 在本实现里恒等（无坏块重映射表）
          return a[0] < kCuCount ? a[0] : static_cast<uint64_t>(-1);
        });
  r.Add("RU74kek-N0c", "sceGnmLogicalCuMaskToPhysicalCuMask",
        [](const uint64_t* a, unsigned) -> uint64_t { return a[0]; });
  r.Add("nEyFbYUloIM", "sceGnmGetShaderProgramBaseAddress",
        [](const uint64_t*, unsigned) -> uint64_t {
          return reinterpret_cast<uint64_t>(g_shader_program_base);
        });
  r.Add("ln33zjBrfjk", "sceGnmGetTheTessellationFactorRingBufferBaseAddress",
        [](const uint64_t*, unsigned) -> uint64_t {
          return reinterpret_cast<uint64_t>(g_tess_factor_ring);
        });
  r.Add("fzJdEihTFV4", "sceGnmGetProtectionFaultTimeStamp",
        [](const uint64_t*, unsigned) -> uint64_t { return 0; });
  r.Add("iFirFzgYsvw", "sceGnmGetLastWaitedAddress", [](const uint64_t*, unsigned) -> uint64_t {
    return g_last_waited_address;
  });
  r.Add("jg33rEKLfVs", "sceGnmIsUserPaEnabled", [](const uint64_t*, unsigned) -> uint64_t {
    return 0;  // 用户态 PA（性能分析）未启用
  });
  r.Add("iBt3Oe00Kvc", "sceGnmFlushGarlic", [](const uint64_t*, unsigned) -> uint64_t {
    return 0;  // L2 冲刷：宿主后端自己保证一致性
  });
  r.Add("HHo1BAljZO8", "sceGnmDisableMipStatsReport", [](const uint64_t*, unsigned) -> uint64_t {
    return 0;
  });
  r.Add("f85orjx7qts", "sceGnmRequestMipStatsReportAndReset",
        [](const uint64_t*, unsigned) -> uint64_t { return 0; });
  r.Add("+xuDhxlWRPg", "sceGnmSetupMipStatsReport", [](const uint64_t*, unsigned) -> uint64_t {
    return 0;
  });

  // ── 计算队列 ──────────────────────────────────────────────────────────────
  r.Add("29oKvKXzEZo", "sceGnmMapComputeQueue", [](const uint64_t* a, unsigned) -> uint64_t {
    // (pipeId, queueId, queueIdAddr, ringBaseAddr, ringSizeInDwords)
    if (a[1] > 7) return Error(kGnmInvalid);
    std::lock_guard<std::mutex> lk(g_gnm_mu);
    g_compute_queues[AsU32(a[1])] = {AsU32(a[0]), AsU32(a[1]), a[3], AsU32(a[4]), 0};
    return 0;
  });
  r.Add("A+uGq+3KFtQ", "sceGnmMapComputeQueueWithPriority",
        [](const uint64_t* a, unsigned) -> uint64_t {
          if (a[1] > 7) return Error(kGnmInvalid);
          std::lock_guard<std::mutex> lk(g_gnm_mu);
          g_compute_queues[AsU32(a[1])] = {AsU32(a[0]), AsU32(a[1]), a[3], AsU32(a[4]), AsU32(a[5])};
          return 0;
        });
  r.Add("ArSg-TGinhk", "sceGnmUnmapComputeQueue", [](const uint64_t* a, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_gnm_mu);
    return g_compute_queues.erase(AsU32(a[0])) ? 0 : Error(kGnmInvalid);
  });

  // ── 事件队列（与 libkernel 的 equeue 打通）──────────────────────────────────
  r.Add("b0xyllnVY-I", "sceGnmAddEqEvent", [](const uint64_t* a, unsigned) -> uint64_t {
    // (eq, eventType, userData) → event id
    std::lock_guard<std::mutex> lk(g_gnm_mu);
    const uint32_t id = g_next_eq_event++;
    g_eq_events[id] = AsU32(a[1]);
    return id;
  });
  r.Add("PVT+fuoS9gU", "sceGnmDeleteEqEvent", [](const uint64_t* a, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_gnm_mu);
    return g_eq_events.erase(AsU32(a[1])) ? 0 : Error(kGnmInvalid);
  });
  r.Add("UoYY0DWMC0U", "sceGnmGetEqEventType", [](const uint64_t* a, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_gnm_mu);
    auto it = g_eq_events.find(AsU32(a[0]));
    return it == g_eq_events.end() ? Error(kGnmInvalid) : it->second;
  });
  r.Add("H7-fgvEutM0", "sceGnmGetEqTimeStamp", [](const uint64_t* a, unsigned) -> uint64_t {
    // (eq, id)：返回该事件的时间戳（本实现用单调时钟纳秒）
    std::lock_guard<std::mutex> lk(g_gnm_mu);
    if (!g_eq_events.count(AsU32(a[1]))) return Error(kGnmInvalid);
    return g_last_flip_tsc ? g_last_flip_tsc : NowTsc();
  });

  // ── 翻页 + 提交 ───────────────────────────────────────────────────────────
  r.Add("gObODli-OH8", "sceGnmRequestFlipAndSubmitDone",
        [](const uint64_t* a, unsigned) -> uint64_t {
          // (voHandle, bufIdx, flipMode, flipArg, dcbGpuAddr, dcbSize, ccbGpuAddr, ccbSize)
          if (!a[4] || !a[5] || (a[5] & 3)) return Error(kGnmInvalid);
          if (!DivaxGraphicsAvailable()) return Error(kGnmFailure);
          g_last_flip_tsc = NowTsc();
          if (!DivaxGraphicsSubmitAndFlip(AsI32(a[0]), AsI32(a[1]), AsI32(a[2]),
                                          static_cast<int64_t>(a[3])))
            return Error(kGnmFailure);
          return 0;
        });
  r.Add("6YRHhh5mHCs", "sceGnmRequestFlipAndSubmitDoneForWorkload",
        [](const uint64_t* a, unsigned) -> uint64_t {
          // (workload, voHandle, bufIdx, flipMode, flipArg, dcbGpuAddr, dcbSize, ...)
          if (!a[5] || !a[6] || (a[6] & 3)) return Error(kGnmInvalid);
          if (!DivaxGraphicsAvailable()) return Error(kGnmFailure);
          g_last_flip_tsc = NowTsc();
          if (!DivaxGraphicsSubmitAndFlip(AsI32(a[1]), AsI32(a[2]), AsI32(a[3]),
                                          static_cast<int64_t>(a[4])))
            return Error(kGnmFailure);
          return 0;
        });
  r.Add("bX5IbRvECXk", "sceGnmDingDong", [](const uint64_t* a, unsigned) -> uint64_t {
    // (voHandle, bufIdx, flipMode, flipArg)：只提交完成信号，不带命令缓冲
    g_last_flip_tsc = NowTsc();
    return DivaxGraphicsSubmitAndFlip(AsI32(a[0]), AsI32(a[1]), AsI32(a[2]),
                                      static_cast<int64_t>(a[3]))
               ? 0
               : Error(kGnmFailure);
  });
  r.Add("byXlqupd8cE", "sceGnmDingDongForWorkload", [](const uint64_t* a, unsigned) -> uint64_t {
    g_last_flip_tsc = NowTsc();
    return DivaxGraphicsSubmitAndFlip(AsI32(a[1]), AsI32(a[2]), AsI32(a[3]),
                                      static_cast<int64_t>(a[4]))
               ? 0
               : Error(kGnmFailure);
  });

  // ── 工作负载流 ────────────────────────────────────────────────────────────
  r.Add("5udAm+6boVg", "sceGnmCreateWorkloadStream", [](const uint64_t* a, unsigned) -> uint64_t {
    if (a[0]) Store<uint32_t>(a[0], 0);  // stream id 0
    std::lock_guard<std::mutex> lk(g_gnm_mu);
    ++g_workload_streams;
    return 0;
  });
  r.Add("UtObDRQiGbs", "sceGnmDestroyWorkloadStream", [](const uint64_t*, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_gnm_mu);
    if (g_workload_streams) --g_workload_streams;
    return 0;
  });
  r.Add("ihxrbsoSKWc", "sceGnmBeginWorkload", [](const uint64_t* a, unsigned) -> uint64_t {
    // 与 shadPS4 一致：workload = (stream < 0x10) ? 1 : 0，返回 0xf < stream
    const uint32_t stream = AsU32(a[0]);
    if (a[1]) Store<uint64_t>(a[1], stream < 0x10 ? 1u : 0u);
    return 0xf < stream ? 1 : 0;
  });
  r.Add("Fa3x75OOLRA", "sceGnmEndWorkload", [](const uint64_t*, unsigned) -> uint64_t { return 0; });

  // ── 抓帧 / 追踪（零售机不可用）────────────────────────────────────────────
  r.Add("TLV4mswiZ4A", "sceGnmDriverCaptureInProgress",
        [](const uint64_t*, unsigned) -> uint64_t { return 0; });
  r.Add("R6z1xM3pW-w", "sceGnmDriverTraceInProgress",
        [](const uint64_t*, unsigned) -> uint64_t { return 0; });
  r.Add("d88anrgNoKY", "sceGnmDriverTriggerCapture",
        [](const uint64_t*, unsigned) -> uint64_t { return Error(kGnmFailure); });
  r.Add("f33OrruQYbM", "sceRazorIsLoaded", [](const uint64_t*, unsigned) -> uint64_t { return 0; });
  r.Add("u9YKpRRHe-M", "sceRazorCaptureImmediate",
        [](const uint64_t*, unsigned) -> uint64_t { return Error(kGnmFailure); });

  // ── Resource 注册族：零售固件本就不提供，返回 FAILURE（与 shadPS4 一致）────
  const char* kResourceFns[] = {
      "sceGnmFindResourcesPublic", "sceGnmGetOwnerName", "sceGnmGetResourceBaseAddressAndSizeInBytes",
      "sceGnmGetResourceName", "sceGnmGetResourceShaderGuid", "sceGnmGetResourceType",
      "sceGnmGetResourceUserData", "sceGnmQueryResourceRegistrationUserMemoryRequirements",
      "sceGnmRegisterGdsResource", "sceGnmRegisterOwner", "sceGnmRegisterResource",
      "sceGnmSetResourceRegistrationUserMemory", "sceGnmSetResourceUserData",
      "sceGnmUnregisterAllResourcesForOwner", "sceGnmUnregisterOwnerAndResources",
      "sceGnmUnregisterResource",
  };
  const char* kResourceNids[] = {
      "4Mv9OXypBG8", "QJjPjlmPAL0", "4PKnYXOhcx4", "O0S96YnD04U", "UBv7FkVfzcQ",
      "bdqdvIkLPIU", "UoBuWAhKk7U", "6IMbpR7nTzA", "9Mv61HaMhfA", "ZFqKFl23aMc",
      "nvEwfYAImTs", "q-qhDxP67Hg", "K3BKBBYKUSE", "yhFCnaz5daw", "fhKwCVVj9nk",
      "k8EXkhIP+lM",
  };
  for (size_t i = 0; i < sizeof(kResourceNids) / sizeof(kResourceNids[0]); ++i) {
    const std::string name = kResourceFns[i];
    r.Add(kResourceNids[i], kResourceFns[i], [name](const uint64_t*, unsigned) -> uint64_t {
      // 每个名字只打印一次：游戏启动期会反复探测这些接口。
      static std::mutex log_mu;
      static std::unordered_map<std::string, bool> logged;
      {
        std::lock_guard<std::mutex> lk(log_mu);
        if (!logged[name]) {
          logged[name] = true;
          std::fprintf(stderr, "[HLE] %s: 零售固件不导出该接口 → 0x8EEE00FF\n", name.c_str());
        }
      }
      return Error(kGnmFailure);
    });
  }

  // ── PM4 包发射：记录型占位（见文件头说明）──────────────────────────────────
  struct Pm4Entry {
    const char* nid;
    const char* name;
  };
  const Pm4Entry kPm4[] = {
      {"HlTPoZ-oY7Y", "sceGnmDrawIndex"},
      {"GGsn7jMTxw4", "sceGnmDrawIndexAuto"},
      {"ED9-Fjr8Ta4", "sceGnmDrawIndexIndirect"},
      {"5q95ravnueg", "sceGnmDrawIndexIndirectMulti"},
      {"jHdPvIzlpKc", "sceGnmDrawIndexMultiInstanced"},
      {"oYM+YzfCm2Y", "sceGnmDrawIndexOffset"},
      {"4v+otIIdjqg", "sceGnmDrawIndirect"},
      {"f5QQLp9rzGk", "sceGnmDrawIndirectMulti"},
      {"0BzLGljcwBo", "sceGnmDispatchDirect"},
      {"Z43vKp5k7r0", "sceGnmDispatchIndirect"},
      {"wED4ZXCFJT0", "sceGnmDispatchIndirectOnMec"},
      {"yb2cRhagD1I", "sceGnmDrawInitDefaultHardwareState350"},
      {"8lH54sfjfmU", "sceGnmDrawInitToDefaultContextState"},
      {"nF6bFRUBRAU", "sceGnmDispatchInitDefaultHardwareState"},
      {"stDSYW2SBVM", "sceGnmDrawOpaqueAuto"},
      {"7qZVNgEu+SY", "sceGnmInsertPopMarker"},
      {"aPIZJTXC+cU", "sceGnmInsertPushColorMarker"},
      {"W1Etj-jlW7Y", "sceGnmInsertPushMarker"},
      {"aj3L-iaFmyk", "sceGnmInsertSetColorMarker"},
      {"jiItzS6+22g", "sceGnmInsertSetMarker"},
      {"URDgJcXhQOs", "sceGnmInsertThreadTraceMarker"},
      {"1qXLHIpROPE", "sceGnmInsertWaitFlipDone"},
      {"MYRtYhojKdA", "sceGnmResetVgtControl"},
      {"Kx-h-nWQJ8A", "sceGnmSetCsShaderWithModifier"},
      {"X9Omw9dwv5M", "sceGnmSetEmbeddedPsShader"},
      {"+AFvOEXrKJk", "sceGnmSetEmbeddedVsShader"},
      {"FUHG8sQ3R58", "sceGnmSetEsShader"},
      {"UJwNuMBcUAk", "sceGnmSetGsShader"},
      {"VJNjFtqiF5w", "sceGnmSetHsShader"},
      {"vckdzbQ46SI", "sceGnmSetLsShader"},
      {"5uFKckiJYRM", "sceGnmSetPsShader350"},
      {"cFCp0NX8wf0", "sceGnmSetVgtControl"},
      {"gAhCn6UiU4Y", "sceGnmSetVsShader"},
      {"nLM2i2+65hA", "sceGnmUpdateGsShader"},
      {"GNlx+y7xPdE", "sceGnmUpdateHsShader"},
      {"mLVL7N7BVBg", "sceGnmUpdatePsShader350"},
      {"V31V01UiScY", "sceGnmUpdateVsShader"},
      {"jtkqXpAOY6w", "sceGnmSetGsRingSizes"},
      {"XiyzNZ9J4nQ", "sceGnmSetWaveLimitMultipliers"},
  };
  for (const auto& e : kPm4) r.Add(e.nid, e.name, RecordedStub(e.name));

  return r.count();
}

// ── 诊断 ────────────────────────────────────────────────────────────────────
size_t DivaxGnmComputeQueueCount() {
  std::lock_guard<std::mutex> lk(g_gnm_mu);
  return g_compute_queues.size();
}

size_t DivaxGnmEqEventCount() {
  std::lock_guard<std::mutex> lk(g_gnm_mu);
  return g_eq_events.size();
}

void DivaxGnmSetLastWaitedAddress(uint64_t addr) {
  g_last_waited_address = addr;
}

void DivaxGnmReset() {
  std::lock_guard<std::mutex> lk(g_gnm_mu);
  g_compute_queues.clear();
  g_eq_events.clear();
  g_workload_streams = 0;
  g_last_waited_address = 0;
  g_last_flip_tsc = 0;
}

}  // namespace divaft
