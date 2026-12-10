// divax-port — libSceGnmDriver HLE 补齐（DIVA X / CUSA02908，100 个导入）
//
// 已有的 6 个提交路径在 hle_videoout_system_divax.cpp（SubmitCommandBuffers /
// SubmitAndFlip / SubmitDone / AreSubmitsAllowed）。本文件补齐其余 100 个：
//
//   1. 真实语义（63 个）：校验接口、GPU 信息、计算队列映射、事件队列、工作负载流、
//      Resource 注册族（零售固件本就返回 FAILURE，与 shadPS4 一致）、翻页+提交、
//      着色器状态等。
//   2. PM4 包发射（39 个）：Draw*/Dispatch*/Set*Shader*/Insert*Marker 等。
//      **这些函数按实机包头布局把 Type-3 包真实写进 guest 的 DCB**，
//      再由 divax_pm4 → divax_gfx_ir → divax_vulkan_cmd 翻译并提交到真实 Vulkan。
//      包体字段顺序、flags 掩码、包尾 NOP 预留逐条对照 shadPS4 gnmdriver.cpp
//      （divaft-aot 的驱动同源），默认硬件状态序列由 tools/gen_gnm_init.py 生成。
//
// 错误码：ORBIS_GNM_ERROR_FAILURE = 0x8EEE00FF，提交参数错误 = 0x80D11000
// （均取自 shadPS4 gnm_error.h / gnmdriver.cpp 的实机对照值）。
//
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/hle_gnm_divax.h"

#include "divaft/divax_pm4.h"
#include "divaft/divax_pm4_emit.h"
#include "divaft/gnm_init_sequences.h"
#include "divaft/hle_common.h"
#include "divaft/hle_kernel_divax.h"
#include "divaft/hle_stub.h"
#include "divaft/hle_videoout_system_divax.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <span>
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


// ── PM4 发射助手 ─────────────────────────────────────────────────────────────
// 驱动侧所有 Draw*/Dispatch*/Set*Shader* 都往 guest 传入的 DCB 写 Type-3 包。
// 这里集中放：DCB 视图、计数器、默认状态序列、着色器寄存器块、调试标记。
constexpr uint32_t kHwInitPacketSize = 0x100;   // 实机默认硬件状态包固定长度
constexpr uint32_t kCtxInitPacketSize = 0x20;   // 默认上下文状态包固定长度
constexpr uint32_t kMarkerPush = 0x02;          // PM4CmdNop::PayloadType::DebugMarkerPush
constexpr uint32_t kMarkerPop = 0x03;           // DebugMarkerPop
constexpr uint32_t kMarkerColorPush = 0x04;     // DebugColorMarkerPush
constexpr uint32_t kMarkerSet = 0x05;           // DebugSetMarker

std::atomic<uint64_t> g_pm4_packets{0};   // 成功写入 DCB 的 PM4 包数
std::atomic<uint64_t> g_pm4_dwords{0};    // 累计写入的 dword 数
std::atomic<uint64_t> g_pm4_rejects{0};   // 被拒绝的调用数
std::atomic<bool> g_neo_mode{true};       // PS4 Pro（Neo）模式，默认开

bool NeoMode() { return g_neo_mode.load(std::memory_order_relaxed); }

// 一块由 guest 提供、用于写 PM4 包的命令缓冲
struct DcbView {
  uint32_t* buf = nullptr;
  uint32_t size = 0;  // 调用方给出的容量（dwords）
  bool ok = false;
};

DcbView MakeDcb(uint64_t ptr, uint64_t size_dwords) {
  DcbView v;
  v.buf = reinterpret_cast<uint32_t*>(static_cast<uintptr_t>(ptr));
  v.size = static_cast<uint32_t>(size_dwords);
  v.ok = v.buf != nullptr && v.size > 0;
  return v;
}

uint64_t PtrOf(const void* p) { return reinterpret_cast<uint64_t>(p); }

void CountPm4(size_t dwords) {
  g_pm4_packets.fetch_add(1, std::memory_order_relaxed);
  g_pm4_dwords.fetch_add(dwords, std::memory_order_relaxed);
}

// 参数/空间不合法：与实机一致返回 −1（按 64 位符号扩展）
uint64_t RejectPm4() {
  g_pm4_rejects.fetch_add(1, std::memory_order_relaxed);
  return Error(-1);
}

uint64_t AcceptPm4(size_t dwords) {
  CountPm4(dwords);
  return 0;
}

// ── 默认硬件状态 / 上下文状态 ────────────────────────────────────────────────
// 序列来自实机抓包（gnm_init_sequences.h 由 tools/gen_gnm_init.py 从参考实现生成）。
// 结构：先写 ClearContextState（12 dwords），再写状态序列，最后用 NOP 补齐到固定长度。
size_t WriteHwInitState(uint32_t* buf, uint32_t capacity) {
  constexpr uint32_t kClearState[] = {0xc0012800u, 0x80000000u, 0x80000000u, 0xc0001200u, 0u,
                                      0xc0055800u, 0x2ec47fc0u, 0xffffffffu, 0u, 0u, 0u, 10u};
  // 直接按 dword 拷贝：这些序列本身就是完整的 PM4 包流，不能再包一层头
  if (capacity < kHwInitPacketSize) return 0;
  std::memcpy(buf, kClearState, sizeof(kClearState));
  size_t pos = sizeof(kClearState) / sizeof(uint32_t);
  const uint32_t* seq = gnm_init::kInitSequence350Neo;
  size_t seq_len = gnm_init::kInitSequence350NeoSize;
  if (!NeoMode()) {
    seq = gnm_init::kInitSequence350;
    seq_len = gnm_init::kInitSequence350Size;
  }
  // 跳过序列开头的假前导（IT_CLEAR_STATE），前导已由 kClearState 写过
  std::memcpy(buf + pos, seq + 2, (seq_len - 2) * sizeof(uint32_t));
  pos += seq_len - 2;
  // 余下空间用 NOP 包补齐（实机同样以一条长 NOP 收尾）
  const size_t left = kHwInitPacketSize - pos;
  if (left >= 2) {
    buf[pos++] = Pm4MakeType3Header(kPm4Nop, static_cast<uint32_t>(left - 1), false, false);
    std::memset(buf + pos, 0, (left - 1) * sizeof(uint32_t));
    pos += left - 1;
  }
  return pos;
}

size_t WriteCtxInitState(uint32_t* buf, uint32_t capacity) {
  if (capacity < kCtxInitPacketSize) return 0;
  const uint32_t* seq = NeoMode() ? gnm_init::kCtxInitSequenceNeo : gnm_init::kCtxInitSequence;
  const size_t len = NeoMode() ? gnm_init::kCtxInitSequenceNeoSize : gnm_init::kCtxInitSequenceSize;
  std::memcpy(buf, seq, len * sizeof(uint32_t));
  if (len < kCtxInitPacketSize) std::memset(buf + len, 0, (kCtxInitPacketSize - len) * 4);
  return kCtxInitPacketSize;
}

size_t WriteComputeInitState(uint32_t* buf, uint32_t capacity) {
  Pm4Writer w(buf, capacity);
  auto set_sh = [&w](uint32_t reg, uint32_t value) {
    w.SetShReg(reg, std::span<const uint32_t>(&value, 1), /*compute=*/true);
  };
  set_sh(0x216u, 0xFFFFFFFFu);  // COMPUTE_STATIC_THREAD_MGMT_SE0
  set_sh(0x217u, 0xFFFFFFFFu);  // COMPUTE_STATIC_THREAD_MGMT_SE1
  if (NeoMode()) {
    set_sh(0x219u, 0xFFFFFFFFu);  // SE2
    set_sh(0x21Au, 0xFFFFFFFFu);  // SE3
  }
  set_sh(0x215u, 0x170u);  // COMPUTE_RESOURCE_LIMITS
  const uint32_t acquire[6] = {0x28000000u, 0u, 0u, 0u, 0u, 0xAu};
  w.Packet(kPm4AcquireMem, acquire);
  // 余下空间用一条长 NOP 补齐
  const size_t used = w.used();
  const size_t left = kHwInitPacketSize - used;
  if (left >= 2 && used + left <= capacity) {
    buf[used] = Pm4MakeType3Header(kPm4Nop, static_cast<uint32_t>(left - 1), false, false);
    std::memset(buf + used + 1, 0, (left - 1) * sizeof(uint32_t));
  }
  return kHwInitPacketSize;
}

// ── 着色器寄存器块 ──────────────────────────────────────────────────────────
enum class ShaderStageKind { Vs, Ps, Es, Gs, Hs, Ls, Cs };

// 各阶段最小包长（dwords）：Set 与 Update 变体一致（实机同样校验）
uint32_t MinShaderPacketSize(ShaderStageKind k) {
  switch (k) {
    case ShaderStageKind::Vs: return 29;
    case ShaderStageKind::Ps: return 40;
    case ShaderStageKind::Es: return 20;
    case ShaderStageKind::Gs: return 29;
    case ShaderStageKind::Hs: return 30;
    case ShaderStageKind::Ls: return 23;
    case ShaderStageKind::Cs: return 26;
  }
  return 0;
}

// 着色器寄存器块写包。a[0]=dcb a[1]=size a[2]=regs 指针 a[3]=modifier。
// regs[0]=程序地址低 32 位, regs[1]=地址高 32 位（必须 0）, regs[2..]=RSRC/格式字段。
uint64_t WriteShaderRegs(const uint64_t* a, unsigned n, ShaderStageKind kind, bool update) {
  if (n < 3) return RejectPm4();
  DcbView dcb = MakeDcb(a[0], a[1]);
  if (!dcb.ok || dcb.size < MinShaderPacketSize(kind)) return RejectPm4();
  const uint64_t regs_addr = a[2];
  if (!regs_addr) return RejectPm4();
  const uint32_t modifier = n >= 4 ? AsU32(a[3]) : 0u;

  uint32_t r[12];
  for (unsigned i = 0; i < 12; ++i) r[i] = Load<uint32_t>(regs_addr + 4ull * i);
  if (r[1] != 0) return RejectPm4();  // 着色器地址高 32 位必须为 0（实机同校验）

  // modifier 掩码：不同阶段允许改写的位不同
  uint32_t mod_mask = 0;
  switch (kind) {
    case ShaderStageKind::Cs: mod_mask = 0xFFFFFC3Fu; break;
    case ShaderStageKind::Ls: mod_mask = (modifier & 0xFFFFFC3Fu) ? 0xFFFFFC3Fu : 0xFCFFFC3Fu; break;
    default: mod_mask = 0xFCFFFC3Fu; break;
  }
  if (modifier & mod_mask) return RejectPm4();

  Pm4Writer w(dcb.buf, dcb.size);
  const bool compute = kind == ShaderStageKind::Cs;
  auto sh = [&](uint32_t reg, std::initializer_list<uint32_t> vals) {
    w.SetShReg(reg, std::span<const uint32_t>(vals.begin(), vals.size()), compute);
  };
  auto ctx = [&](uint32_t reg, std::initializer_list<uint32_t> vals) {
    w.SetContextReg(reg, std::span<const uint32_t>(vals.begin(), vals.size()));
  };
  // Update 变体：驱动用 NOP 包内联「寄存器 + 新值」实现增量更新（实机行为）
  auto upd = [&](uint32_t reg, uint32_t value) {
    const uint32_t body[2] = {0xC01E0000u | (reg & 0xFFFFu), value};
    w.Packet(kPm4Nop, body);
  };
  const uint32_t var = modifier == 0 ? r[2] : ((r[2] & mod_mask) | modifier);

  switch (kind) {
    case ShaderStageKind::Vs:
      sh(0x48u, {r[0], 0u});   // SPI_SHADER_PGM_LO_VS / HI
      sh(0x4Au, {var, r[3]});  // SPI_SHADER_PGM_RSRC1_VS / RSRC2
      if (update) {
        upd(0x207u, r[6]);  // PA_CL_VS_OUT_CNTL
        upd(0x1B1u, r[4]);  // SPI_VS_OUT_CONFIG
        upd(0x1C3u, r[5]);  // SPI_SHADER_POS_FORMAT
      } else {
        ctx(0x207u, {r[6]});
        ctx(0x1B1u, {r[4]});
        ctx(0x1C3u, {r[5]});
      }
      break;
    case ShaderStageKind::Ps:
      sh(8u, {r[0], 0u});    // SPI_SHADER_PGM_LO_PS / HI
      sh(10u, {var, r[3]});  // SPI_SHADER_PGM_RSRC1_PS / RSRC2
      if (update) {
        upd(0x1C4u, r[4]);
        upd(0x1C4u + 1, r[5]);
        upd(0x1B3u, r[6]);
        upd(0x1B3u + 1, r[7]);
        upd(0x1B6u, r[8]);
        upd(0x1B8u, r[9]);
        upd(0x203u, r[10]);
        upd(0x08Fu, r[11]);
      } else {
        ctx(0x1C4u, {r[4], r[5]});  // SPI_SHADER_Z_FORMAT / COL_FORMAT
        ctx(0x1B3u, {r[6], r[7]});  // SPI_PS_INPUT_ENA / ADDR
        ctx(0x1B6u, {r[8]});        // SPI_PS_IN_CONTROL
        ctx(0x1B8u, {r[9]});        // SPI_BARYC_CNTL
        ctx(0x203u, {r[10]});       // DB_SHADER_CONTROL
        ctx(0x08Fu, {r[11]});       // CB_SHADER_MASK
      }
      break;
    case ShaderStageKind::Es:
      sh(0xC8u, {r[0], 0u});   // SPI_SHADER_PGM_LO_ES
      sh(0xCAu, {var, r[3]});  // SPI_SHADER_PGM_RSRC1_ES / RSRC2
      break;
    case ShaderStageKind::Gs:
      sh(0x88u, {r[0], 0u});   // SPI_SHADER_PGM_LO_GS
      sh(0x8Au, {var, r[3]});  // SPI_SHADER_PGM_RSRC1_GS / RSRC2
      if (update) {
        upd(0x2E5u, r[4]);  // VGT_STRMOUT_CONFIG
        upd(0x29Bu, r[5]);  // VGT_GS_OUT_PRIM_TYPE
        upd(0x2E4u, r[6]);  // VGT_GS_INSTANCE_CNT
      } else {
        ctx(0x2E5u, {r[4]});
        ctx(0x29Bu, {r[5]});
        ctx(0x2E4u, {r[6]});
      }
      break;
    case ShaderStageKind::Hs:
      sh(0x108u, {r[0], 0u});   // SPI_SHADER_PGM_LO_HS
      sh(0x10Au, {var, r[3]});  // SPI_SHADER_PGM_RSRC1_HS / RSRC2
      if (update) {
        upd(0x286u, r[5]);
        upd(0x286u + 1, r[6]);
        upd(0x2DBu, r[4]);
        upd(0x2D6u, AsU32(a[3]));  // VGT_LS_HS_CONFIG（Update 变体把 param4 放这里）
      } else {
        ctx(0x286u, {r[5], r[6]});  // VGT_HOS_MAX/MIN_TESS_LEVEL
        ctx(0x2DBu, {r[4]});        // VGT_TF_PARAM
        ctx(0x2D6u, {AsU32(a[3])}); // VGT_LS_HS_CONFIG
      }
      break;
    case ShaderStageKind::Ls:
      sh(0x148u, {r[0], 0u});    // SPI_SHADER_PGM_LO_LS
      sh(0x14Bu, {r[3]});        // SPI_SHADER_PGM_RSRC2_LS
      sh(0x14Au, {var, r[3]});   // SPI_SHADER_PGM_RSRC1_LS
      break;
    case ShaderStageKind::Cs:
      sh(0x20Cu, {r[0], 0u});         // COMPUTE_PGM_LO / HI
      sh(0x212u, {var, r[3]});        // COMPUTE_PGM_RSRC1 / RSRC2
      sh(0x207u, {r[4], r[5], r[6]}); // COMPUTE_NUM_THREAD_X/Y/Z
      break;
  }
  if (!w.Nop(11)) return RejectPm4();
  return AcceptPm4(w.used());
}

// ── 调试标记（NOP 包 payload 携带类型 + 字符串）──────────────────────────────
// 包长按实机公式：((len + 8) >> 2) + ((len + 0xc) >> 3) * 2，再留 2 个 dword 的头部余量。
size_t WriteStringMarker(const DcbView& dcb, uint32_t marker_type, const std::string& text,
                         const uint32_t* color) {
  const size_t len = text.size();
  const uint32_t packet_size =
      static_cast<uint32_t>(((len + (color ? 0xC : 0x8)) >> 2) + ((len + (color ? 0x10 : 0xC)) >> 3) * 2);
  if (packet_size + 2 > dcb.size || packet_size < 2) return 0;
  Pm4Writer w(dcb.buf, dcb.size);
  if (!w.NopTagged(packet_size + 1, marker_type)) return 0;
  // 标记字符串紧跟在 payload 第 1 个 dword 之后
  uint8_t* base = reinterpret_cast<uint8_t*>(dcb.buf + 2);  // header + tag
  std::memcpy(base, text.c_str(), len + 1);
  if (color) {
    uint32_t c = *color;
    std::memcpy(base + len + 1 + 8, &c, sizeof(c));
  }
  return w.used();
}

// VideoOut 的 flip label：GPU/CPU 轮询"这一帧是否已经翻过去"。
// 每个 handle 4 个缓冲槽，翻页时由 DivaxGraphicsSubmitAndFlip 置位。
constexpr int32_t kMaxVideoOutHandles = 16;
alignas(8) uint64_t g_flip_labels[kMaxVideoOutHandles][4];

uint64_t BufferLabelAddress(int32_t handle, uint32_t index) {
  if (handle < 0 || handle >= kMaxVideoOutHandles || index >= 4) return 0;
  return PtrOf(&g_flip_labels[handle][index]);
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

  // ── PM4 包发射：真实写入 DCB ───────────────────────────────────────────────
  //
  // 这一组以前是"只记录不写包"的占位。现在按实机驱动的包头布局把 Type-3 包真实
  // 写进 guest 传来的 DCB：包体字段顺序、flags 掩码、包尾 NOP 预留都与实机一致
  // （对照 shadPS4 gnmdriver.cpp / pm4_cmds.h，divaft-aot 的驱动同源）。
  //
  // 返回值约定：成功 0；参数或空间不合法 −1（0xFFFFFFFF…）；Gnm 级失败 0x8EEE00FF。
  // size 校验取「≥ 本包所需」而非实机的「恰等于」：既接得住更宽裕的宿主缓冲，
  // 也仍然拒绝空间不足的调用（差异已在 docs/GNM驱动PM4发射.md 记录）。

  // 绘制：索引缓冲地址在包内（DrawIndex2）
  r.Add("HlTPoZ-oY7Y", "sceGnmDrawIndex", [](const uint64_t* a, unsigned n) -> uint64_t {
    if (n < 5) return RejectPm4();
    DcbView dcb = MakeDcb(a[0], a[1]);
    const uint32_t count = AsU32(a[2]);
    const uint64_t index_addr = a[3];
    const uint32_t flags = AsU32(a[4]);
    if (!dcb.ok || dcb.size < 10 || !index_addr || (index_addr & 1u) || (flags & 0x1FFFFFFEu))
      return RejectPm4();
    Pm4Writer w(dcb.buf, dcb.size);
    if (!w.DrawIndex2(count, index_addr, flags) || !w.Nop(3)) return RejectPm4();
    return AcceptPm4(w.used());
  });

  // 绘制：顶点按顺序取（auto index），无索引缓冲
  r.Add("GGsn7jMTxw4", "sceGnmDrawIndexAuto", [](const uint64_t* a, unsigned n) -> uint64_t {
    if (n < 4) return RejectPm4();
    DcbView dcb = MakeDcb(a[0], a[1]);
    const uint32_t count = AsU32(a[2]);
    const uint32_t flags = AsU32(a[3]);
    if (!dcb.ok || dcb.size < 7 || (flags & 0x1FFFFFFEu)) return RejectPm4();
    Pm4Writer w(dcb.buf, dcb.size);
    if (!w.DrawIndexAuto(count, flags) || !w.Nop(3)) return RejectPm4();
    return AcceptPm4(w.used());
  });

  // 绘制：索引从 index_offset 起（索引基址由此前的 IndexBase 设置）
  r.Add("oYM+YzfCm2Y", "sceGnmDrawIndexOffset", [](const uint64_t* a, unsigned n) -> uint64_t {
    if (n < 5) return RejectPm4();
    DcbView dcb = MakeDcb(a[0], a[1]);
    const uint32_t index_offset = AsU32(a[2]);
    const uint32_t index_count = AsU32(a[3]);
    const uint32_t flags = AsU32(a[4]);
    if (!dcb.ok || dcb.size < 9) return RejectPm4();
    Pm4Writer w(dcb.buf, dcb.size);
    if (!w.DrawIndexOffset2(index_offset, index_count, flags) || !w.Nop(3)) return RejectPm4();
    return AcceptPm4(w.used());
  });

  // 间接绘制族：参数在 GPU 缓冲里，包内只放参数地址与 SGPR 偏移
  auto draw_indirect = [](const uint64_t* a, unsigned n, bool indexed, bool multi) -> uint64_t {
    const unsigned need = multi ? 7u : 6u;
    if (n < need) return RejectPm4();
    DcbView dcb = MakeDcb(a[0], a[1]);
    const uint32_t data_offset = AsU32(a[2]);
    uint32_t max_count = 0, vs_sgpr = 0, inst_sgpr = 0, flags = 0;
    if (multi) {
      max_count = AsU32(a[3]);
      vs_sgpr = AsU32(a[4]);
      inst_sgpr = AsU32(a[5]);
      flags = AsU32(a[6]);
    } else {
      vs_sgpr = AsU32(a[3]);
      inst_sgpr = AsU32(a[4]);
      flags = AsU32(a[5]);
    }
    if (!dcb.ok || dcb.size < (multi ? 11u : 9u) || vs_sgpr >= 0x10 || inst_sgpr >= 0x10)
      return RejectPm4();
    Pm4Writer w(dcb.buf, dcb.size);
    bool ok;
    if (indexed)
      ok = multi ? w.DrawIndexIndirectMulti(data_offset, max_count, vs_sgpr, inst_sgpr, flags)
                 : w.DrawIndexIndirect(data_offset, vs_sgpr, inst_sgpr, flags);
    else
      ok = multi ? w.DrawIndirectMulti(data_offset, max_count, vs_sgpr, inst_sgpr, flags)
                 : w.DrawIndirect(data_offset, vs_sgpr, inst_sgpr, flags);
    if (!ok || !w.Nop(3)) return RejectPm4();
    return AcceptPm4(w.used());
  };
  r.Add("ED9-Fjr8Ta4", "sceGnmDrawIndexIndirect",
        [draw_indirect](const uint64_t* a, unsigned n) -> uint64_t {
          return draw_indirect(a, n, true, false);
        });
  r.Add("5q95ravnueg", "sceGnmDrawIndexIndirectMulti",
        [draw_indirect](const uint64_t* a, unsigned n) -> uint64_t {
          return draw_indirect(a, n, true, true);
        });
  r.Add("4v+otIIdjqg", "sceGnmDrawIndirect",
        [draw_indirect](const uint64_t* a, unsigned n) -> uint64_t {
          return draw_indirect(a, n, false, false);
        });
  r.Add("f5QQLp9rzGk", "sceGnmDrawIndirectMulti",
        [draw_indirect](const uint64_t* a, unsigned n) -> uint64_t {
          return draw_indirect(a, n, false, true);
        });
  // 实机该入口本身即不可用（shadPS4 同样 UNREACHABLE），保持"未实现"语义
  r.Add("jHdPvIzlpKc", "sceGnmDrawIndexMultiInstanced",
        [](const uint64_t*, unsigned) -> uint64_t { return RejectPm4(); });

  // 计算分发
  r.Add("0BzLGljcwBo", "sceGnmDispatchDirect", [](const uint64_t* a, unsigned n) -> uint64_t {
    if (n < 6) return RejectPm4();
    DcbView dcb = MakeDcb(a[0], a[1]);
    const uint32_t x = AsU32(a[2]), y = AsU32(a[3]), z = AsU32(a[4]), flags = AsU32(a[5]);
    // 线程数按有符号检查：负数非法
    if (!dcb.ok || dcb.size < 9 || (static_cast<int32_t>(x | y | z) < 0)) return RejectPm4();
    Pm4Writer w(dcb.buf, dcb.size);
    if (!w.DispatchDirect(x, y, z, flags) || !w.Nop(3)) return RejectPm4();
    return AcceptPm4(w.used());
  });
  r.Add("Z43vKp5k7r0", "sceGnmDispatchIndirect", [](const uint64_t* a, unsigned n) -> uint64_t {
    if (n < 4) return RejectPm4();
    DcbView dcb = MakeDcb(a[0], a[1]);
    const uint32_t data_offset = AsU32(a[2]);
    const uint32_t flags = AsU32(a[3]);
    if (!dcb.ok || dcb.size < 7) return RejectPm4();
    Pm4Writer w(dcb.buf, dcb.size);
    if (!w.DispatchIndirect(data_offset, flags) || !w.Nop(3)) return RejectPm4();
    return AcceptPm4(w.used());
  });
  r.Add("wED4ZXCFJT0", "sceGnmDispatchIndirectOnMec",
        [](const uint64_t* a, unsigned n) -> uint64_t {
          if (n < 4) return RejectPm4();
          DcbView dcb = MakeDcb(a[0], a[1]);
          const uint64_t args = a[2];
          const uint32_t modifier = AsU32(a[3]);
          if (!dcb.ok || dcb.size < 8 || !args || (args & 3u)) return RejectPm4();
          Pm4Writer w(dcb.buf, dcb.size);
          if (!w.DispatchIndirectMec(args, modifier)) return RejectPm4();
          return AcceptPm4(w.used());
        });

  // 默认硬件状态 / 上下文状态：写实机抓包得到的固定寄存器序列
  r.Add("yb2cRhagD1I", "sceGnmDrawInitDefaultHardwareState350",
        [](const uint64_t* a, unsigned n) -> uint64_t {
          if (n < 2) return 0;
          DcbView dcb = MakeDcb(a[0], a[1]);
          if (!dcb.ok || dcb.size < kHwInitPacketSize) return 0;
          const size_t used = WriteHwInitState(dcb.buf, dcb.size);
          CountPm4(used);
          return kHwInitPacketSize;
        });
  r.Add("8lH54sfjfmU", "sceGnmDrawInitToDefaultContextState",
        [](const uint64_t* a, unsigned n) -> uint64_t {
          if (n < 2) return 0;
          DcbView dcb = MakeDcb(a[0], a[1]);
          if (!dcb.ok || dcb.size < kCtxInitPacketSize) return 0;
          const size_t used = WriteCtxInitState(dcb.buf, dcb.size);
          CountPm4(used);
          return kCtxInitPacketSize;
        });
  r.Add("nF6bFRUBRAU", "sceGnmDispatchInitDefaultHardwareState",
        [](const uint64_t* a, unsigned n) -> uint64_t {
          if (n < 2) return 0;
          DcbView dcb = MakeDcb(a[0], a[1]);
          if (!dcb.ok || dcb.size < kHwInitPacketSize) return 0;
          const size_t used = WriteComputeInitState(dcb.buf, dcb.size);
          CountPm4(used);
          return kHwInitPacketSize;
        });

  // 着色器寄存器块：把 shader 地址 + RSRC + 输出/输入格式写进 SH/CONTEXT 寄存器
  r.Add("gAhCn6UiU4Y", "sceGnmSetVsShader", [](const uint64_t* a, unsigned n) -> uint64_t {
    return WriteShaderRegs(a, n, ShaderStageKind::Vs, /*update=*/false);
  });
  r.Add("V31V01UiScY", "sceGnmUpdateVsShader", [](const uint64_t* a, unsigned n) -> uint64_t {
    return WriteShaderRegs(a, n, ShaderStageKind::Vs, /*update=*/true);
  });
  r.Add("5uFKckiJYRM", "sceGnmSetPsShader350", [](const uint64_t* a, unsigned n) -> uint64_t {
    return WriteShaderRegs(a, n, ShaderStageKind::Ps, /*update=*/false);
  });
  r.Add("mLVL7N7BVBg", "sceGnmUpdatePsShader350", [](const uint64_t* a, unsigned n) -> uint64_t {
    return WriteShaderRegs(a, n, ShaderStageKind::Ps, /*update=*/true);
  });
  r.Add("FUHG8sQ3R58", "sceGnmSetEsShader", [](const uint64_t* a, unsigned n) -> uint64_t {
    return WriteShaderRegs(a, n, ShaderStageKind::Es, /*update=*/false);
  });
  r.Add("UJwNuMBcUAk", "sceGnmSetGsShader", [](const uint64_t* a, unsigned n) -> uint64_t {
    return WriteShaderRegs(a, n, ShaderStageKind::Gs, /*update=*/false);
  });
  r.Add("nLM2i2+65hA", "sceGnmUpdateGsShader", [](const uint64_t* a, unsigned n) -> uint64_t {
    return WriteShaderRegs(a, n, ShaderStageKind::Gs, /*update=*/true);
  });
  r.Add("VJNjFtqiF5w", "sceGnmSetHsShader", [](const uint64_t* a, unsigned n) -> uint64_t {
    return WriteShaderRegs(a, n, ShaderStageKind::Hs, /*update=*/false);
  });
  r.Add("GNlx+y7xPdE", "sceGnmUpdateHsShader", [](const uint64_t* a, unsigned n) -> uint64_t {
    return WriteShaderRegs(a, n, ShaderStageKind::Hs, /*update=*/true);
  });
  r.Add("vckdzbQ46SI", "sceGnmSetLsShader", [](const uint64_t* a, unsigned n) -> uint64_t {
    return WriteShaderRegs(a, n, ShaderStageKind::Ls, /*update=*/false);
  });
  r.Add("Kx-h-nWQJ8A", "sceGnmSetCsShaderWithModifier",
        [](const uint64_t* a, unsigned n) -> uint64_t {
          return WriteShaderRegs(a, n, ShaderStageKind::Cs, /*update=*/false);
        });

  // 内嵌着色器：全屏三角形（VS）与"直通 + 常量色"（PS），实机由固件提供，包内只写地址 0
  r.Add("+AFvOEXrKJk", "sceGnmSetEmbeddedVsShader", [](const uint64_t* a, unsigned n) -> uint64_t {
    if (n < 4) return RejectPm4();
    DcbView dcb = MakeDcb(a[0], a[1]);
    if (!dcb.ok || dcb.size < 29) return RejectPm4();
    if (AsU32(a[2]) != 0) return Error(kGnmFailure);  // 只有 shader id 0 存在
    // 内嵌 VS 的代码在固件里：地址写 0，宿主后端识别为"内嵌全屏三角形"
    const uint32_t vs_regs[12] = {0u, 0u, 0x00000000u, 0u, 2u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
    const uint64_t args[4] = {a[0], a[1], PtrOf(vs_regs), a[3]};
    return WriteShaderRegs(args, 4, ShaderStageKind::Vs, /*update=*/false);
  });
  r.Add("X9Omw9dwv5M", "sceGnmSetEmbeddedPsShader", [](const uint64_t* a, unsigned n) -> uint64_t {
    if (n < 4) return RejectPm4();
    DcbView dcb = MakeDcb(a[0], a[1]);
    if (!dcb.ok || dcb.size < 40) return RejectPm4();
    if (AsU32(a[2]) != 0) return Error(kGnmFailure);
    const uint32_t ps_regs[12] = {0u, 0u, 0x00000000u, 0u, 0u, 0x00000000u,
                                  0u, 0u, 0u,          0u, 0u, 0x0000000fu};
    const uint64_t args[4] = {a[0], a[1], PtrOf(ps_regs), 0};
    return WriteShaderRegs(args, 4, ShaderStageKind::Ps, /*update=*/false);
  });

  // VGT 控制
  r.Add("MYRtYhojKdA", "sceGnmResetVgtControl", [](const uint64_t* a, unsigned n) -> uint64_t {
    if (n < 2) return RejectPm4();
    DcbView dcb = MakeDcb(a[0], a[1]);
    if (!dcb.ok || dcb.size < 3) return RejectPm4();
    Pm4Writer w(dcb.buf, dcb.size);
    bool ok;
    uint32_t v = NeoMode() ? 0x6D007Fu : 0xFFu;
    ok = NeoMode() ? w.SetUconfigReg(0x40000258u, One(v)) : w.SetContextReg(0x2AAu, One(v));
    if (!ok) return RejectPm4();
    return AcceptPm4(w.used());
  });
  r.Add("cFCp0NX8wf0", "sceGnmSetVgtControl", [](const uint64_t* a, unsigned n) -> uint64_t {
    if (n < 5) return RejectPm4();
    DcbView dcb = MakeDcb(a[0], a[1]);
    const uint32_t prim_group = AsU32(a[2]);
    const uint32_t partial_wave = AsU32(a[3]);
    const uint32_t wd_only_eop = AsU32(a[4]);
    if (!dcb.ok || dcb.size < 3 || prim_group >= 0x100 || ((wd_only_eop | partial_wave) >= 2))
      return RejectPm4();
    uint32_t reg_value;
    if (NeoMode()) {
      const uint32_t wd_switch_on_eop = uint32_t(wd_only_eop != 0) << 0x14;
      const uint32_t switch_on_eoi = uint32_t(wd_only_eop == 0) << 0x13;
      reg_value = wd_only_eop != 0
                      ? ((partial_wave & 1u) << 0x10) | prim_group | wd_switch_on_eop |
                            switch_on_eoi | 0x40000u
                      : (prim_group & 0x1cFFFFu) | wd_switch_on_eop | switch_on_eoi | 0x50000u;
      reg_value |= 0x600000u;
    } else {
      reg_value = ((partial_wave & 1u) << 0x10) | (prim_group & 0xFFFFu);
    }
    Pm4Writer w(dcb.buf, dcb.size);
    uint32_t v = reg_value;
    const bool ok = NeoMode() ? w.SetUconfigReg(0x40000258u, One(v))
                              : w.SetContextReg(0x2AAu, One(v));
    if (!ok) return RejectPm4();
    return AcceptPm4(w.used());
  });

  // 调试标记：NOP 包的 payload 携带标记类型与字符串（渲染文档层用）
  r.Add("7qZVNgEu+SY", "sceGnmInsertPopMarker", [](const uint64_t* a, unsigned n) -> uint64_t {
    if (n < 2) return RejectPm4();
    DcbView dcb = MakeDcb(a[0], a[1]);
    if (!dcb.ok || dcb.size < 6) return RejectPm4();
    Pm4Writer w(dcb.buf, dcb.size);
    if (!w.NopTagged(5, kMarkerPop)) return RejectPm4();
    return AcceptPm4(w.used());
  });
  r.Add("W1Etj-jlW7Y", "sceGnmInsertPushMarker", [](const uint64_t* a, unsigned n) -> uint64_t {
    if (n < 3) return RejectPm4();
    DcbView dcb = MakeDcb(a[0], a[1]);
    if (!dcb.ok) return RejectPm4();
    const std::string text = ReadStr(a[2]);
    const size_t used = WriteStringMarker(dcb, kMarkerPush, text, nullptr);
    return used ? AcceptPm4(used) : RejectPm4();
  });
  r.Add("jiItzS6+22g", "sceGnmInsertSetMarker", [](const uint64_t* a, unsigned n) -> uint64_t {
    if (n < 3) return RejectPm4();
    DcbView dcb = MakeDcb(a[0], a[1]);
    if (!dcb.ok) return RejectPm4();
    const std::string text = ReadStr(a[2]);
    const size_t used = WriteStringMarker(dcb, kMarkerSet, text, nullptr);
    return used ? AcceptPm4(used) : RejectPm4();
  });
  r.Add("aPIZJTXC+cU", "sceGnmInsertPushColorMarker",
        [](const uint64_t* a, unsigned n) -> uint64_t {
          if (n < 4) return RejectPm4();
          DcbView dcb = MakeDcb(a[0], a[1]);
          if (!dcb.ok) return RejectPm4();
          const std::string text = ReadStr(a[2]);
          const uint32_t color = AsU32(a[3]);
          const size_t used = WriteStringMarker(dcb, kMarkerColorPush, text, &color);
          return used ? AcceptPm4(used) : RejectPm4();
        });
  // 下面两个实机是纯 stub（无参数、不写包），保持一致
  r.Add("aj3L-iaFmyk", "sceGnmInsertSetColorMarker",
        [](const uint64_t*, unsigned) -> uint64_t { return Error(kGnmFailure); });
  r.Add("URDgJcXhQOs", "sceGnmInsertThreadTraceMarker",
        [](const uint64_t*, unsigned) -> uint64_t { return Error(kGnmFailure); });

  // 等待翻页完成：WaitRegMem 轮询 VideoOut 的 buffer label
  r.Add("1qXLHIpROPE", "sceGnmInsertWaitFlipDone", [](const uint64_t* a, unsigned n) -> uint64_t {
    if (n < 4) return RejectPm4();
    DcbView dcb = MakeDcb(a[0], a[1]);
    if (!dcb.ok || dcb.size < 7) return RejectPm4();
    const uint64_t label_addr = BufferLabelAddress(AsI32(a[2]), AsU32(a[3]));
    if (!label_addr) return RejectPm4();
    Pm4Writer w(dcb.buf, dcb.size);
    // WaitRegMem：poll_addr_lo/hi + ref + mask + poll_interval
    const uint32_t body[6] = {0x13u, static_cast<uint32_t>(label_addr & ~UINT64_C(3)),
                              static_cast<uint32_t>(label_addr >> 32), 0u, 0xFFFFFFFFu, 10u};
    if (!w.Packet(kPm4WaitRegMem, body)) return RejectPm4();
    return AcceptPm4(w.used());
  });

  // 其余保持"实机不可用/无操作"语义
  r.Add("stDSYW2SBVM", "sceGnmDrawOpaqueAuto",
        [](const uint64_t*, unsigned) -> uint64_t { return Error(kGnmFailure); });
  r.Add("jtkqXpAOY6w", "sceGnmSetGsRingSizes", [](const uint64_t* a, unsigned n) -> uint64_t {
    if (n < 2) return RejectPm4();
    const uint32_t esgs = AsU32(a[0]), gsvs = AsU32(a[1]);
    constexpr uint32_t kMin = 0x400000, kMax = 0x800000, kAlign = 0x100000;
    if (esgs < kMin || esgs > kMax || (esgs & (kAlign - 1)) || gsvs < kMin || gsvs > kMax ||
        (gsvs & (kAlign - 1)))
      return 0x08000000u;
    return 0;
  });
  r.Add("XiyzNZ9J4nQ", "sceGnmSetWaveLimitMultipliers",
        [](const uint64_t*, unsigned) -> uint64_t { return 0; });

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
  g_pm4_packets.store(0, std::memory_order_relaxed);
  g_pm4_dwords.store(0, std::memory_order_relaxed);
  g_pm4_rejects.store(0, std::memory_order_relaxed);
}

uint64_t DivaxGnmPm4PacketCount() { return g_pm4_packets.load(std::memory_order_relaxed); }
uint64_t DivaxGnmPm4DwordCount() { return g_pm4_dwords.load(std::memory_order_relaxed); }
uint64_t DivaxGnmPm4RejectCount() { return g_pm4_rejects.load(std::memory_order_relaxed); }

void DivaxGnmSetNeoMode(bool neo) { g_neo_mode.store(neo, std::memory_order_relaxed); }
bool DivaxGnmNeoMode() { return NeoMode(); }

// 翻页完成：把 VideoOut 的 buffer label 置成该帧序号。
// 真机上由 GPU 在翻页时写；本机由提交路径调用，供 guest 的轮询（含 WaitRegMem 包）观察到。
void DivaxGnmSignalFlipLabel(int32_t handle, uint32_t index, uint64_t value) {
  if (handle < 0 || handle >= kMaxVideoOutHandles || index >= 4) return;
  g_flip_labels[handle][index] = value;
}

uint64_t DivaxGnmFlipLabelValue(int32_t handle, uint32_t index) {
  if (handle < 0 || handle >= kMaxVideoOutHandles || index >= 4) return 0;
  return g_flip_labels[handle][index];
}

uint64_t DivaxGnmFlipLabelAddress(int32_t handle, uint32_t index) {
  return BufferLabelAddress(handle, index);
}

}  // namespace divaft
