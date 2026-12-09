// divax-port — guest 映像运行时骨架
//
// 目标：把「已加载 + 已重定位 + 导入 GOT 已绑定到 HLE 桩」的 guest 映像真正跑起来。
// 分层（均可在主机本机闭环验证，不依赖 FEX/shadPS4/Vulkan）：
//   1. DivaxGuestMemory  : guest 地址空间 = 宿主地址（恒等映射），若干连续区域。
//   2. DivaxCpuState     : 最小 x86-64 上下文（16 GPR + XMM0..7 + RIP），与 DivaxRegs 互转。
//   3. DivaxMiniCpu      : 受控指令的最小取指/执行器，覆盖骨架验证所需的一小组 opcode；
//                          遇到宿主桩地址时经 DivaxHostTrap::Dispatch 落到 HLE。
//   4. DivaxGuestRuntime : 装配层，串起 loader → 重定位 → bootstrap → 陷阱 → 最小 CPU，
//                          并把 DivaxGuestInvoke 注入为 host→guest 回调。
//
// 恒等映射约束（来自 hle_common / host_trap / 参考工程 guest_memory.h）：
//   guest 指针 == 宿主指针。HLE 直接解引用 guest 指针；trap.Dispatch 直接读 [rsp]。
// 因此 MapImage 必须以映像宿主缓冲区地址为基址放置，guest_addr = base + vaddr。
//
// 重要边界：本骨架的取指/执行器是**受控最小集**，用于验证「加载后的映像入口确实可
// 取指、导入调用确实落到 HLE」这条链路；它不是通用 x86-64 解释器。真实 eboot 的
// 海量指令由 AOT 产物（libbbaot.so，已单独产出）负责，本骨架只验证运行时接线。
//
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "divaft/divax_bootstrap.h"
#include "divaft/divax_host_trap.h"
#include "divaft/divax_loader.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace divaft {

// ── 1. guest 地址空间（恒等映射） ────────────────────────────────────────────
// 每个 Region 把 [base, base+size) 的 guest 地址直接映射到一块宿主缓冲区。
// 越界访问返回 false，不 crash。
class DivaxGuestMemory {
 public:
  struct Region {
    uint64_t base = 0;
    std::vector<uint8_t>* bytes = nullptr;  // 非拥有；调用方保证活过本对象
  };

  // 注册一个 guest 区域；返回是否成功（base==0 或空 buffer 视为失败）。
  bool Map(uint64_t base, std::vector<uint8_t>* bytes);
  void Clear();

  // guest 地址是否可读 n 字节（完全落在某个区域内）。
  bool Contains(uint64_t addr, size_t n = 1) const;
  // 读/写 guest 内存；失败返回 false 且不改动目标。
  bool Read(uint64_t addr, void* dst, size_t n) const;
  bool Write(uint64_t addr, const void* src, size_t n);

  template <typename T>
  T Read(uint64_t addr) const {
    T v{};
    Read(addr, &v, sizeof(T));
    return v;
  }
  template <typename T>
  bool Write(uint64_t addr, T v) {
    return Write(addr, &v, sizeof(T));
  }

  size_t region_count() const { return regions_.size(); }

 private:
  const Region* Find(uint64_t addr, size_t n) const;
  std::vector<Region> regions_;
};

// ── 2. 最小 CPU 上下文 ───────────────────────────────────────────────────────
// gpr 下标与 DivaxReg 同序；便于与 host_trap 的 DivaxRegs 零拷贝互转。
struct DivaxCpuState {
  uint64_t gpr[kRegCount]{};
  uint64_t xmm[8]{};
  uint64_t rip = 0;

  DivaxRegs ToRegs() const;
  void FromRegs(const DivaxRegs& regs);
};

// ── 3. 最小取指/执行器 ───────────────────────────────────────────────────────
enum class DivaxStepStatus {
  kOk,           // 普通指令，RIP 已前进
  kTrapTaken,    // 命中宿主桩，已 Dispatch，寄存器已写回
  kHalted,       // HLT，执行停止
  kDecodeError,  // 不支持/非法 opcode
  kMemFault,     // 取指或访存越界
};

struct DivaxStepResult {
  DivaxStepStatus status = DivaxStepStatus::kDecodeError;
  uint64_t trap_addr = 0;  // kTrapTaken 时的桩地址
  uint8_t opcode = 0;      // 触发的 opcode（诊断用）
  const char* note = "";   // 诊断说明
};

struct DivaxCpuStats {
  uint64_t instructions = 0;
  uint64_t traps = 0;
  uint64_t decode_errors = 0;
  uint64_t mem_faults = 0;
};

struct DivaxTrapSink {
  virtual ~DivaxTrapSink() = default;
  // 返回该地址是否为宿主桩；命中时由实现完成 Dispatch 与寄存器写回。
  virtual bool IsTrap(uint64_t addr) const = 0;
  virtual uint64_t Dispatch(uint64_t addr, DivaxRegs* regs) = 0;
};

class DivaxMiniCpu {
 public:
  DivaxMiniCpu(DivaxGuestMemory& mem, DivaxTrapSink* sink)
      : mem_(mem), sink_(sink) {}

  DivaxStepResult Step();
  // 连续执行到 HLT / 错误 / 达到 max_steps；返回已执行的步数。
  uint64_t Run(uint64_t max_steps);

  DivaxCpuState& state() { return state_; }
  const DivaxCpuState& state() const { return state_; }
  const DivaxCpuStats& stats() const { return stats_; }

 private:
  // 取指：读 state_.rip 处 1 字节，越界返回 false。
  bool Fetch(uint8_t* op);
  DivaxStepResult DecodeAndExecute();

  DivaxGuestMemory& mem_;
  DivaxTrapSink* sink_;
  DivaxCpuState state_;
  DivaxCpuStats stats_;
};

// ── 4. 装配层 ────────────────────────────────────────────────────────────────
struct DivaxRuntimeStats {
  uint64_t steps = 0;
  uint64_t guest_calls = 0;  // host→guest 回调次数
};

// 一个已加载的 bundled PRX 模块（恒等映射）。
struct DivaxBundledModule {
  std::string path;
  LoadResult image;                                  // 拥有映像字节
  uint64_t base = 0;                                 // 映像宿主基址（= guest 基址）
  std::unordered_map<std::string, uint64_t> exports;  // nid → guest 地址
  size_t import_wired = 0;                           // 本模块导入已接到 HLE 桩的数量
};

// LinkImports 的结果统计。
struct DivaxLinkStats {
  size_t hle = 0;       // GOT 槽填了 HLE 桩地址
  size_t bundled = 0;   // GOT 槽填了 bundled PRX 导出地址
  size_t unresolved = 0;  // 既无 HLE 桩也无 PRX 导出，保持 0
  size_t out_of_bounds = 0;
};

// 一个运行时 = 一份映像 + 一个 bootstrap（HLE + 陷阱）。
// 生命周期：backend 须活过本对象；映像由本对象拥有。
class DivaxGuestRuntime final : public DivaxTrapSink {
 public:
  // trap_base 为虚拟桩区起点（不与映像宿主地址重叠即可）。
  DivaxGuestRuntime(const std::string& contract_path, DivaxVideoBackend* backend = nullptr,
                    uint64_t trap_base = 0x90000000);

  // 从文件加载并装配：校验 → 以宿主缓冲区地址为基址 MapImage → 应用 RELATIVE 重定位
  // → 为导入 NID 分配桩 → GOT 槽绑定 → 设置 CPU 入口/栈。
  // 返回 ok；失败写 err。
  bool Load(const std::string& eboot_path, std::string* err = nullptr);

  // 用已加载的 LoadResult 装配（合成测试用）。会移动进来并重定位。
  bool Adopt(LoadResult image, std::string* err = nullptr);

  // 复用当前映像重新装配（改变桩基址/重定位后调用）。
  bool Rebind(std::string* err = nullptr);

  // 加载一个 bundled PRX（SELF/ELF）：恒等映射 + RELATIVE 重定位 + 构建导出表。
  // 返回模块指针（存入 modules()，生命周期由本对象拥有）；失败返回 nullptr 并写 err。
  // 返回的指针稳定（模块以 unique_ptr 持有，vector 扩容不移动对象）。
  const DivaxBundledModule* LoadModule(const std::string& prx_path, std::string* err = nullptr);

  // 把 image 的所有导入 GOT 槽接线：优先 HLE 桩，其次已加载 PRX 的导出地址。
  // image 通常为主 eboot；返回统计。
  DivaxLinkStats LinkImports(LoadResult* image) const;

  // 解析 NID 的目标地址：HLE 桩 > bundled PRX 导出 > 0。
  uint64_t ResolveImport(const std::string& nid) const;

  // 统计主映像当前仍无法解析的导入 NID（目标地址为 0）数。
  size_t UnresolvedImportCount() const;

  const std::vector<std::unique_ptr<DivaxBundledModule>>& modules() const { return modules_; }

  // DivaxTrapSink 实现：桩地址判定与 Dispatch。
  bool IsTrap(uint64_t addr) const override;
  uint64_t Dispatch(uint64_t addr, DivaxRegs* regs) override;

  // 把 DivaxGuestInvoke 注入为「回调当前运行时的 guest 函数」。
  // 注入后 HLE 里的 DivaxInvokeGuest(fn,args,n) 会调用 CallGuest(fn,args,n)。
  void InstallGuestInvoke();
  static void UninstallGuestInvoke();

  // host→guest 调用：保存当前 CPU，跳到 fn 执行到 HLT/错误，恢复并返回 RAX。
  uint64_t CallGuest(uint64_t fn, const uint64_t* args, unsigned count);

  DivaxMiniCpu& cpu() { return cpu_; }
  const DivaxMiniCpu& cpu() const { return cpu_; }
  DivaxGuestMemory& memory() { return memory_; }
  LoadResult* image() { return &image_; }
  const LoadResult* image() const { return &image_; }
  DivaxBootstrap& bootstrap() { return *boot_; }
  const DivaxBootstrap& bootstrap() const { return *boot_; }

  uint64_t image_base() const { return image_base_; }
  uint64_t entry() const { return entry_; }
  const DivaxRuntimeStats& stats() const { return stats_; }
  bool loaded() const { return loaded_; }

  // 栈：从 stack heap 顶端向下增长；大小为映像的 1/16（至少 64KB）。
  static constexpr uint64_t kDefaultStackSize = 1u << 20;

 private:
  bool Rebuild(std::string* err);

  std::string contract_path_;
  DivaxVideoBackend* backend_;
  uint64_t trap_base_;
  // optional：DivaxBootstrap 含引用成员不可赋值，Load/Adopt 时用 emplace 原地重建。
  std::optional<DivaxBootstrap> boot_;

  LoadResult image_;
  // unique_ptr 稳定地址：DivaxGuestMemory 持有指向模块 image.image 的裸指针。
  std::vector<std::unique_ptr<DivaxBundledModule>> modules_;  // bundled PRX
  std::vector<uint8_t> stack_;
  // 回调哨兵：1 字节 HLT。host→guest 回调的伪返回地址指向它，guest RET 后即停机。
  std::vector<uint8_t> sentinel_;
  uint64_t sentinel_addr_ = 0;
  DivaxGuestMemory memory_;
  DivaxMiniCpu cpu_;
  uint64_t image_base_ = 0;
  uint64_t entry_ = 0;
  bool loaded_ = false;
  DivaxRuntimeStats stats_;
};

}  // namespace divaft
