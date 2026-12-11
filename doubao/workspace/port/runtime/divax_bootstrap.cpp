// divax-port — 运行时装配层实现
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/divax_bootstrap.h"

#include "divaft/hle_divax_all.h"
#include "divaft/hle_eboot_gap_divax.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <sstream>

namespace divaft {
namespace {

// 从契约 TSV 读全部 NID（跳过 # 注释与空行）。HleWire 不暴露契约枚举，故在此自取。
std::vector<std::string> ReadContractNids(const std::string& path) {
  std::vector<std::string> nids;
  std::ifstream in(path);
  std::string line;
  while (std::getline(in, line)) {
    if (line.empty() || line[0] == '#') continue;
    const auto tab = line.find('\t');
    if (tab == std::string::npos || tab == 0) continue;
    nids.push_back(line.substr(0, tab));
  }
  return nids;
}

}  // namespace

namespace {
// 从一组 NID 装配陷阱，返回去重后的唯一 NID 集合。
std::vector<std::string> UniqueNids(std::vector<std::string> nids) {
  std::sort(nids.begin(), nids.end());
  nids.erase(std::unique(nids.begin(), nids.end()), nids.end());
  return nids;
}
}  // namespace

DivaxBootstrap::DivaxBootstrap(DivaxVideoBackend* backend, const std::string& contract_path,
                               uint64_t trap_base, DivaxPm4RecordingBackend::Mapper pm4_mapper)
    : effective_backend_(backend ? backend : &null_backend_), trap_(wire_) {
  // 1) 契约元数据（NID → 名称/库），供未绑定项命名与桩表反查。
  wire_.LoadContract(contract_path);
  stats_.contract_entries = wire_.contract_size();

  // 2) 全部 HLE 绑定，图形路径用 PM4 录制后端包住。
  const auto reg = RegisterAllDivaxHleEx(wire_, nullptr, effective_backend_, true,
                                          std::move(pm4_mapper));
  stats_.hle_bindings = reg.bindings;
  recorder_ = reg.recorder;

  // 3) 为契约里所有已绑定 NID + 契约外 gap NID 分配宿主桩。
  //    gap NID 不在契约 TSV 里，但有 HLE 绑定，也必须有桩才可被 guest 调到。
  std::vector<std::string> raw = ReadContractNids(contract_path);
  const auto& gap = DivaxEbootGapNids();
  raw.insert(raw.end(), gap.begin(), gap.end());
  import_nids_ = UniqueNids(std::move(raw));
  trap_.SetBase(trap_base);
  trap_.AllocateAll(import_nids_);
  stats_.trap_stubs = trap_.size();
}

DivaxBootstrap::DivaxBootstrap(DivaxVideoBackend* backend, const std::string& contract_path,
                               const LoadResult& image, uint64_t trap_base,
                               DivaxPm4RecordingBackend::Mapper pm4_mapper)
    : effective_backend_(backend ? backend : &null_backend_), trap_(wire_) {
  wire_.LoadContract(contract_path);
  stats_.contract_entries = wire_.contract_size();

  const auto reg = RegisterAllDivaxHleEx(wire_, nullptr, effective_backend_, true,
                                          std::move(pm4_mapper));
  stats_.hle_bindings = reg.bindings;
  recorder_ = reg.recorder;

  // 桩只为「真实导入表 + 已绑定」的 NID 分配。
  std::vector<std::string> raw;
  raw.reserve(image.imports.size());
  for (const auto& im : image.imports) raw.push_back(im.nid);
  import_nids_ = UniqueNids(std::move(raw));
  stats_.import_total = import_nids_.size();
  trap_.SetBase(trap_base);
  for (const auto& nid : import_nids_) {
    if (trap_.Allocate(nid)) ++stats_.import_bound;
  }
  stats_.import_unbound = stats_.import_total - stats_.import_bound;
  stats_.trap_stubs = trap_.size();
}

ImportBindStats DivaxBootstrap::ApplyImportsToImage(LoadResult* image) const {
  ImportBindStats stats;
  if (!image) return stats;
  for (const auto& im : image->imports) {
    if (im.reloc_target > image->image.size() ||
        image->image.size() - im.reloc_target < sizeof(uint64_t)) {
      ++stats.out_of_bounds;
      continue;
    }
    const uint64_t stub = trap_.StubAddress(im.nid);
    if (stub == 0) {
      ++stats.unbound;
      continue;
    }
    const uint64_t value = stub + im.addend;
    std::memcpy(image->image.data() + im.reloc_target, &value, sizeof(value));
    ++stats.bound;
  }
  return stats;
}

}  // namespace divaft
