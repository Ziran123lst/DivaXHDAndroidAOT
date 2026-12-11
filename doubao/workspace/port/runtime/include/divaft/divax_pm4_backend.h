// divax-port — 图形后端装饰器：在提交时解析 PM4，产出后端无关命令列表
// 真正后端仍只拿到原始 DivaxCommandPair；本装饰器只做只读观察，不改变提交语义。
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "divaft/divax_pm4.h"
#include "divaft/hle_videoout_system_divax.h"
#include "divaft/hle_wire.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <span>

namespace divaft {

// guest 地址 → 宿主地址映射。默认恒等映射（本机测试与 identity-mapped 运行时）。
// 接入真实 guest 内存管理时传入 mapper，例如 [](uint64_t a) { return mm->HostAddr(a); }。
class DivaxPm4RecordingBackend final : public DivaxVideoBackend {
 public:
  using Mapper = std::function<uint64_t(uint64_t)>;

  explicit DivaxPm4RecordingBackend(DivaxVideoBackend& inner, Mapper mapper = {})
      : inner_(inner), mapper_(std::move(mapper)) {}

  bool Open(uint32_t w, uint32_t h) override { return inner_.Open(w, h); }
  void Close() override { inner_.Close(); }
  void RegisterBuffers(uint32_t g, uint32_t s, std::span<const uint64_t> a,
                       const DivaxBufferAttr& attr) override {
    inner_.RegisterBuffers(g, s, a, attr);
  }
  void UnregisterBuffers(uint32_t g) override { inner_.UnregisterBuffers(g); }
  void Flip(int32_t i, int32_t m, int64_t a) override { inner_.Flip(i, m, a); }
  void SetGamma(float g) override { inner_.SetGamma(g); }
  void SubmitDone() override { inner_.SubmitDone(); }

  bool Submit(std::span<const DivaxCommandPair> commands,
              std::optional<uint32_t> workload) override {
    // 先让后端决定接受与否；未接受就不解析，避免把被丢弃的批次算进统计。
    if (!inner_.Submit(commands, workload)) return false;
    ++submissions_;
    last_ = {};
    for (const auto& c : commands) {
      if (!c.draw_address || c.draw_dwords == 0) continue;
      const uint64_t host = mapper_ ? mapper_(c.draw_address) : c.draw_address;
      if (!host) continue;
      const auto* words = reinterpret_cast<const uint32_t*>(host);
      const auto part = ParsePm4(words, c.draw_dwords);
      Append(part);
    }
    return true;
  }

  const Pm4CommandList& last() const { return last_; }
  const Pm4CommandList::Stats& total() const { return total_; }
  size_t submissions() const { return submissions_; }

 private:
  void Append(const Pm4CommandList& part) {
    last_.commands.insert(last_.commands.end(), part.commands.begin(), part.commands.end());
    last_.truncated = last_.truncated || part.truncated;
    last_.words_consumed += part.words_consumed;

    last_.stats.packets += part.stats.packets;
    last_.stats.type0 += part.stats.type0;
    last_.stats.type3 += part.stats.type3;
    last_.stats.skipped += part.stats.skipped;
    last_.stats.draws += part.stats.draws;
    last_.stats.dispatches += part.stats.dispatches;
    last_.stats.reg_writes += part.stats.reg_writes;
    last_.stats.events += part.stats.events;
    last_.stats.fences += part.stats.fences;
    last_.stats.waits += part.stats.waits;
    last_.stats.barriers += part.stats.barriers;
    last_.stats.indirect += part.stats.indirect;

    total_.packets += part.stats.packets;
    total_.type0 += part.stats.type0;
    total_.type3 += part.stats.type3;
    total_.skipped += part.stats.skipped;
    total_.draws += part.stats.draws;
    total_.dispatches += part.stats.dispatches;
    total_.reg_writes += part.stats.reg_writes;
    total_.events += part.stats.events;
    total_.fences += part.stats.fences;
    total_.waits += part.stats.waits;
    total_.barriers += part.stats.barriers;
    total_.indirect += part.stats.indirect;
  }

  DivaxVideoBackend& inner_;
  Mapper mapper_;
  Pm4CommandList last_;
  Pm4CommandList::Stats total_;
  size_t submissions_ = 0;
};

// 带 PM4 录制能力的图形注册入口：与 RegisterGraphicsDivaxHle 注册同一组 NID，
// 但在提交路径上用 DivaxPm4RecordingBackend 包住 backend，每次 Submit 后
// 都可通过 DivaxGraphicsPm4Last()/Total() 读到解析出的命令流与累计统计。
// 返回的 recorder 归图形 HLE 内部所有，生命周期与 HLE 一致。
const DivaxPm4RecordingBackend* RegisterGraphicsDivaxHleWithPm4(
    HleWire& wire, DivaxVideoBackend* backend,
    DivaxPm4RecordingBackend::Mapper mapper = {});

// 查询最近一次提交解析结果。返回 nullptr 表示未用 WithPm4 注册、或尚无提交。
// 图形 HLE 由互斥量保护，读取期间不得重入图形 HLE，否则可能死锁。
const Pm4CommandList* DivaxGraphicsPm4Last();
const Pm4CommandList::Stats* DivaxGraphicsPm4Total();

}  // namespace divaft
