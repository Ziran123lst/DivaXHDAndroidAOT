// divax-port — 运行时装配层（bootstrap）
//
// 把本项目散落的部件串成一个可调用的整体：
//   契约(TSV) → HleWire(606 绑定) → 宿主陷阱表 → PM4 录制图形后端
//
// 设计目标：
//   1. 给出 AOT 运行时接入的唯一入口：构造一次，之后只跟 bootstrap 打交道。
//   2. 默认用 PM4 录制后端包装图形提交，使每次 Gnm submit 都留下可断言的命令流。
//   3. 自包含、可本机跑：不依赖 FEX/shadPS4/Vulkan，guest 指针恒等映射。
//
// 真实 Android 运行时接入时：
//   - 把 wire() 里各绑定的实现替换为真实后端（本类只负责装配，不替换实现）；
//   - 把 trap().base() 起那段地址在 CPUState/guest 内存里保留给桩；
//   - guest call 到桩地址时，填 DivaxRegs 调 trap().Dispatch(addr, &regs)，再拷回寄存器。
//
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "divaft/divax_pm4_backend.h"
#include "divaft/divax_host_trap.h"
#include "divaft/divax_loader.h"
#include "divaft/hle_videoout_system_divax.h"
#include "divaft/hle_wire.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace divaft {

struct DivaxBootstrapStats {
  size_t contract_entries = 0;
  size_t hle_bindings = 0;
  size_t trap_stubs = 0;
  // 从真实 eboot 导入表装配时的覆盖统计（见从 LoadResult 构造的重载）。
  size_t import_total = 0;      // eboot 唯一导入 NID 数
  size_t import_bound = 0;      // 其中有 HLE 绑定、已分配桩
  size_t import_unbound = 0;    // 无绑定（走 unbound stub，返回 ORBIS_OK）
};

// ApplyImportsToImage 的结果统计。
struct ImportBindStats {
  size_t bound = 0;          // 已写入 HLE 桩地址的 GOT 槽数
  size_t unbound = 0;        // NID 无绑定、无桩地址而跳过
  size_t out_of_bounds = 0;  // GOT 槽越界而跳过
};

// 运行时装配：持有 HleWire、宿主陷阱、PM4 录制后端与用户后端。
// 生命周期：backend 须活过本对象（本对象只持有引用），其余部件由本对象拥有。
class DivaxBootstrap {
 public:
  // 从契约装配。backend 可为 nullptr（用内部记录型空后端）。
  //   trap_base  : 桩区起始 guest 地址
  //   pm4_mapper : guest→host 命令缓冲地址映射；默认恒等（本机/identity-mapped 运行时）
  DivaxBootstrap(DivaxVideoBackend* backend, const std::string& contract_path,
                 uint64_t trap_base = 0x90000000,
                 DivaxPm4RecordingBackend::Mapper pm4_mapper = {});

  // 从真实 eboot 的加载结果装配：桩只为「导入表里且已绑定」的 NID 分配，
  // 并记录覆盖率。契约仍从 contract_path 加载（供名称/HLE 绑定）。
  DivaxBootstrap(DivaxVideoBackend* backend, const std::string& contract_path,
                 const LoadResult& image, uint64_t trap_base = 0x90000000,
                 DivaxPm4RecordingBackend::Mapper pm4_mapper = {});

  HleWire& wire() { return wire_; }
  const HleWire& wire() const { return wire_; }

  // 宿主陷阱表：已为契约中全部已绑定 NID 分配桩。
  DivaxHostTrap& trap() { return trap_; }
  const DivaxHostTrap& trap() const { return trap_; }

  // 把 eboot 导入表的 GOT 槽绑定到本 bootstrap 的 HLE 桩地址：
  //   image[im.reloc_target] = trap().StubAddress(im.nid) + im.addend（addend 通常为 0）。
  // 这样 guest 代码经 GOT 间接调用导入函数时，会落到宿主桩而非未解析地址。
  // 需先用「从 LoadResult 构造」的重载（或手动 AllocateAll）为导入 NID 分配桩。
  ImportBindStats ApplyImportsToImage(LoadResult* image) const;

  // PM4 录制品（经 WithPm4 注册产生）：查询最近一次/累计命令流。
  const DivaxPm4RecordingBackend* recorder() const { return recorder_; }

  // 由契约构造的导入 NID 表（去重、只含已绑定项），供运行时批量分配桩。
  const std::vector<std::string>& import_nids() const { return import_nids_; }

  const DivaxBootstrapStats& stats() const { return stats_; }

 private:
  HleWire wire_;
  // owned_backend_ 在 recorder 之前声明：它持有用户后端引用，须先于 recorder 析构之外保持有效。
  // 这里用内部空后端兜底，避免 nullptr 分支散落；用户后端非空时 recorder 包的是用户后端。
  struct NullBackend final : DivaxVideoBackend {
    bool Open(uint32_t, uint32_t) override { return true; }
    void Close() override {}
    void RegisterBuffers(uint32_t, uint32_t, std::span<const uint64_t>,
                         const DivaxBufferAttr&) override {}
    void UnregisterBuffers(uint32_t) override {}
    void Flip(int32_t, int32_t, int64_t) override {}
    void SubmitDone() override {}
    bool Submit(std::span<const DivaxCommandPair>, std::optional<uint32_t>) override { return true; }
  };
  NullBackend null_backend_;
  DivaxVideoBackend* effective_backend_;

  const DivaxPm4RecordingBackend* recorder_ = nullptr;
  DivaxHostTrap trap_;
  std::vector<std::string> import_nids_;
  DivaxBootstrapStats stats_;
};

}  // namespace divaft
